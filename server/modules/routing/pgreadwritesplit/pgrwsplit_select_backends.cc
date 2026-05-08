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
    if (m_backend_mgr.empty())
    {
        throw PgRWSException("Service has no servers");
    }

    if (m_config->lazy_connect)
    {
        return;     // No need to create connections
    }

    // Find master
    for (auto* backend : m_backend_mgr.all())
    {
        if (backend->is_master())
        {
            m_backend_mgr.set_current_master(backend);
            break;
        }
    }

    if (!m_backend_mgr.current_master())
    {
        throw PgRWSException("No master server found for pgreadwritesplit session");
    }

    // Connect to master (required)
    if (!prepare_backend(m_backend_mgr.current_master()))
    {
        throw PgRWSException("Failed to connect to master server '",
                             m_backend_mgr.current_master()->name(), "'");
    }

    MXB_INFO("pgreadwritesplit session initialized: master='%s'", m_backend_mgr.current_master()->name());
}

std::string PgRWSplitSession::get_master_routing_failure(size_t backend_count,
                                                         PgBackend* old_master,
                                                         PgBackend* curr_master)
{
    std::string errmsg;

    if (backend_count == 0)
    {
        errmsg = mxb::string_printf("Could not find a valid master connection from %zu candidates",
                                    backend_count);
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
