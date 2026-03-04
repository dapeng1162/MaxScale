/*
 * Copyright (c) 2024 MariaDB plc
 *
 * Use of this software is governed by the Business Source License included
 * in the LICENSE.TXT file and at www.mariadb.com/bsl11.
 *
 * Change Date: 2027-04-10
 *
 * On the date above, in accordance with the Business Source License, use
 * of this software will be governed by version 2 or later of the General
 * Public License.
 */

#include "pgrwsplitsession.hh"
#include "pgreadwritesplit.hh"

#include <maxscale/log.hh>

using namespace pgrwsplit;

namespace
{

template<class Score>
PgBackend* best_score(const std::vector<PgBackend*>& candidates, Score server_score)
{
    if (candidates.empty())
    {
        return nullptr;
    }
    else if (candidates.size() == 1)
    {
        return candidates.front();
    }

    mxb_assert(candidates.size() > 1);
    auto it = candidates.begin();
    auto min = server_score(*it);
    PgBackend* best = *it;
    ++it;

    do
    {
        PgBackend* b = *it++;
        auto score = server_score(b);

        if (min > score)
        {
            min = score;
            best = b;
        }
    }
    while (it != candidates.end());

    return best;
}

}

/** Compare number of connections established by this router */
PgBackend* pgrwsplit::backend_cmp_router_conn(const std::vector<PgBackend*>& candidates)
{
    auto server_score = [](PgBackend* b) {
        return b->target()->stats().n_current_conns();
    };

    return best_score(candidates, server_score);
}

/** Compare number of current operations in backend servers */
PgBackend* pgrwsplit::backend_cmp_current_load(const std::vector<PgBackend*>& candidates)
{
    auto server_score = [](PgBackend* b) {
        return b->target()->stats().n_current_ops();
    };

    return best_score(candidates, server_score);
}

void PgRWSplitSession::open_connections()
{
    if (m_backends.empty())
    {
        throw PgRWSException("Service has no servers");
    }

    if (m_config->lazy_connect)
    {
        return;     // No need to create connections
    }

    // Find master
    for (auto* backend : m_raw_backends)
    {
        if (backend->is_master())
        {
            m_current_master = backend;
            break;
        }
    }

    if (!m_current_master)
    {
        throw PgRWSException("No master server found for pgreadwritesplit session");
    }

    // Connect to master (required)
    if (!prepare_backend(m_current_master))
    {
        throw PgRWSException("Failed to connect to master server '", m_current_master->name(), "'");
    }

    // Select and connect to initial slave
    m_current_slave = select_slave();
    if (m_current_slave && !m_current_slave->in_use() && !prepare_backend(m_current_slave))
    {
        MXB_WARNING("Failed to connect to slave server '%s'", m_current_slave->name());
        m_current_slave = nullptr;
    }

    MXB_INFO("pgreadwritesplit session initialized: master='%s', slave='%s'",
             m_current_master ? m_current_master->name() : "none",
             m_current_slave ? m_current_slave->name() : "none");
}

PgBackend* PgRWSplitSession::select_master()
{
    if (!m_current_master)
    {
        return nullptr;
    }

    // Ensure master is connected
    if (!m_current_master->in_use() && !prepare_backend(m_current_master))
    {
        MXB_ERROR("Failed to connect to master '%s'", m_current_master->name());
        return nullptr;
    }

    return m_current_master;
}

PgBackend* PgRWSplitSession::select_slave()
{
    // If master_accept_reads is enabled and there's no slave, use master
    if (m_config->master_accept_reads && !m_current_slave)
    {
        return select_master();
    }

    // Return current slave if available
    if (m_current_slave && m_current_slave->in_use())
    {
        return m_current_slave;
    }

    // Find a new slave
    m_current_slave = nullptr;

    std::vector<PgBackend*> candidates;
    int64_t max_lag = m_config->max_replication_lag.count();

    for (auto* backend : m_raw_backends)
    {
        if (backend->is_slave() && backend->can_connect())
        {
            if (max_lag > 0 && backend->target()->replication_lag() >= max_lag)
            {
                continue; // Skip lagging slaves
            }
            candidates.push_back(backend);
        }
    }

    if (candidates.empty())
    {
        if (m_config->master_accept_reads)
        {
            return select_master();
        }
        return nullptr;
    }

    // Select based on criteria using function pointer
    m_current_slave = m_config->backend_select_fct(candidates);

    if (m_current_slave && !m_current_slave->in_use())
    {
        if (!prepare_backend(m_current_slave))
        {
            MXB_WARNING("Failed to connect to slave '%s'", m_current_slave->name());
            m_current_slave = nullptr;
        }
    }

    return m_current_slave;
}

std::string PgRWSplitSession::get_master_routing_failure(bool found,
                                                         PgBackend* old_master,
                                                         PgBackend* curr_master) const
{
    std::string errmsg;

    if (!found)
    {
        errmsg = mxb::string_printf("Could not find a valid master connection from %zu candidates",
                                    m_raw_backends.size());
    }
    else if (old_master && curr_master && old_master != curr_master)
    {
        // Master server changed
        errmsg = mxb::string_printf("Master server changed from '%s' to '%s'",
                                    old_master->name(),
                                    curr_master->name());
    }
    else if (old_master && !curr_master)
    {
        // Master was lost
        errmsg = mxb::string_printf("Master server '%s' is no longer available",
                                    old_master->name());
    }

    return errmsg;
}
