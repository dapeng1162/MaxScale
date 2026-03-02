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

#include "pgtrxtracker.hh"

#include <maxscale/log.hh>

using namespace pgrwsplit;

void PgTrxTracker::update_from_ready_for_query(char status)
{
    switch (status)
    {
    case 'I':   // Idle - not in a transaction
        m_trx_open = false;
        m_trx_failed = false;
        m_trx_read_only = false;
        break;

    case 'T':   // In a transaction block
        m_trx_open = true;
        m_trx_failed = false;
        break;

    case 'E':   // In a failed transaction block
        m_trx_open = true;
        m_trx_failed = true;
        break;

    default:
        MXB_WARNING("Unknown transaction status from ReadyForQuery: %c", status);
        break;
    }
}

void PgTrxTracker::begin_transaction(bool read_only)
{
    m_trx_open = true;
    m_trx_read_only = read_only;
    m_trx_failed = false;
}

void PgTrxTracker::commit_transaction()
{
    m_trx_open = false;
    m_trx_failed = false;
    // Keep m_trx_read_only as is until next transaction starts
}

void PgTrxTracker::rollback_transaction()
{
    m_trx_open = false;
    m_trx_failed = false;
    // Keep m_trx_read_only as is until next transaction starts
}

void PgTrxTracker::reset()
{
    m_trx_open = false;
    m_trx_read_only = false;
    m_trx_failed = false;
    m_autocommit = true;
}
