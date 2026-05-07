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

#include <maxscale/ccdefs.hh>
#include <cstdint>
#include <string>

namespace pgrwsplit
{

/**
 * PostgreSQL transaction state tracker
 *
 * Tracks transaction state based on ReadyForQuery messages from PostgreSQL.
 * PostgreSQL uses a different model than MariaDB for transaction tracking.
 */
class PgTrxTracker
{
public:
    PgTrxTracker() = default;
    ~PgTrxTracker() = default;

    /**
     * Update transaction state from ReadyForQuery message
     *
     * PostgreSQL ReadyForQuery status byte:
     * - 'I' = Idle (not in a transaction block)
     * - 'T' = In a transaction block
     * - 'E' = In a failed transaction block (error occurred)
     */
    void update_from_ready_for_query(char status);

    /**
     * Check if we're currently in a transaction
     */
    bool is_trx_open() const
    {
        return m_trx_open;
    }

    /**
     * Check if current transaction is read-only
     */
    bool is_trx_read_only() const
    {
        return m_trx_read_only;
    }

    /**
     * Check if transaction has failed
     */
    bool is_trx_failed() const
    {
        return m_trx_failed;
    }

    /**
     * Check if autocommit is enabled
     */
    bool is_autocommit() const
    {
        return m_autocommit;
    }

    /**
     * Set autocommit mode
     */
    void set_autocommit(bool enabled)
    {
        m_autocommit = enabled;
    }

    /**
     * Mark that we're starting a transaction
     */
    void begin_transaction(bool read_only = false);

    /**
     * Mark transaction as committed
     */
    void commit_transaction();

    /**
     * Mark transaction as rolled back
     */
    void rollback_transaction();

    /**
     * Get the PostgreSQL ReadyForQuery status byte for current state
     *
     * @return 'I' if idle, 'T' if in transaction, 'E' if failed transaction
     */
    char ready_for_query_status() const
    {
        if (m_trx_failed)
        {
            return 'E';
        }
        if (m_trx_open)
        {
            return 'T';
        }
        return 'I';
    }

    /**
     * Reset all state
     */
    void reset();

private:
    bool m_trx_open = false;
    bool m_trx_read_only = false;
    bool m_trx_failed = false;
    bool m_autocommit = true;
};

} // namespace pgrwsplit
