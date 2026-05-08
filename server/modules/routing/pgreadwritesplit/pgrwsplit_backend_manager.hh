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
#pragma once

#include "pgreadwritesplit.hh"
#include "pgrwsplit_utils.hh"

namespace pgrwsplit
{

class BackendManager
{
public:
    BackendManager() = default;

    // Initialize from endpoints
    void initialize(const mxs::Endpoints& endpoints);

    // Backend access
    PgBackend* current_master() const
    {
        return m_current_master;
    }

    void set_current_master(PgBackend* backend)
    {
        m_current_master = backend;
    }

    // Selection
    PgBackend* select_master() const;
    PgBackend* select_slave(const PgRWSConfig::Values& config) const;
    PgBackend* select_backend(uint8_t target,
                              const PgRWSConfig::Values& config,
                              ExplainCtx& ctx);

    // Lookup
    PgBackend* get_by_endpoint(mxs::Endpoint* ep) const;

    // Master failover: find new master among remaining backends.
    // Returns new master or nullptr if none found.
    PgBackend* find_new_master(PgBackend* failed) const;

    // Iteration
    const PPgBackends& all() const
    {
        return m_raw_backends;
    }

    bool empty() const
    {
        return m_raw_backends.empty();
    }

    size_t count() const
    {
        return m_raw_backends.size();
    }

private:
    PgBackends  m_backends;
    PPgBackends m_raw_backends;
    PgBackend*  m_current_master = nullptr;
};

} // namespace pgrwsplit
