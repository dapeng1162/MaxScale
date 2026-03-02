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

// This file contains backend selection algorithms that are implemented inline
// in pgrwsplitsession.cc for simplicity. The logic can be extracted here
// for more complex selection scenarios.

// Placeholder for future backend selection enhancements
void pg_rwsplit_select_backends_placeholder()
{
    // This function exists to ensure the file compiles
    // Real selection logic is in PgRWSplitSession::select_slave()
}
