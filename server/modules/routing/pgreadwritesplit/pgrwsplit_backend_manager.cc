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

#include "pgrwsplit_backend_manager.hh"
#include "pgrwsplitsession.hh"
#include "pgreadwritesplit.hh"

#include <maxscale/log.hh>

using namespace pgrwsplit;

void BackendManager::initialize(const mxs::Endpoints& endpoints)
{
    for (auto* ep : endpoints)
    {
        auto backend = std::make_unique<PgBackend>(ep);
        m_raw_backends.push_back(backend.get());
        m_backends.push_back(std::move(backend));
    }
}

PgBackend* BackendManager::select_master() const
{
    return m_current_master;
}

PgBackend* BackendManager::select_slave(const PgRWSConfig::Values& config) const
{
    std::vector<PgBackend*> candidates;

    for (auto* backend : m_raw_backends)
    {
        backend->recover();
        if (backend->is_slave() && backend->can_connect())
        {
            candidates.push_back(backend);
        }
    }

    if (candidates.empty())
    {
        if (config.master_accept_reads)
        {
            return select_master();
        }
        return nullptr;
    }

    return config.backend_select_fct(candidates);
}

PgBackend* BackendManager::select_backend(uint8_t target,
                                          const PgRWSConfig::Values& config,
                                          ExplainCtx& ctx)
{
    PgBackend* backend = nullptr;

    if (target_is_master(target) || target_is_all(target))
    {
        backend = select_master();
    }
    else if (target_is_slave(target))
    {
        backend = select_slave(config);
    }

    ctx.log_backend(backend);
    return backend;
}

PgBackend* BackendManager::get_by_endpoint(mxs::Endpoint* ep) const
{
    for (auto* backend : m_raw_backends)
    {
        if (backend->backend() == ep)
        {
            return backend;
        }
    }
    return nullptr;
}

PgBackend* BackendManager::find_new_master(PgBackend* failed) const
{
    for (auto* b : m_raw_backends)
    {
        if (b->is_master() && b != failed)
        {
            return b;
        }
    }
    return nullptr;
}
