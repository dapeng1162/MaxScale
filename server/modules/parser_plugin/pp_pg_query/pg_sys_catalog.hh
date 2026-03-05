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

/**
 * PostgreSQL System Catalog definitions for read/write splitting
 *
 * This module provides classification for:
 * - System tables (pg_*): All queries involving system tables should be routed to master
 * - System functions: Only specific write functions are routed to master (blacklist approach)
 */

namespace pg_sys_catalog
{

/**
 * Initialize the system catalog lookup tables
 * Must be called before using any lookup functions
 */
void init();

/**
 * Cleanup the system catalog lookup tables
 */
void finish();

/**
 * Check if a table name is a PostgreSQL system table
 *
 * System tables are those in pg_catalog schema with 'pg_' prefix.
 * All queries involving system tables should be routed to master
 * for consistency and safety.
 *
 * @param table_name The table name to check (case-insensitive)
 * @return true if the table is a system table
 */
bool is_system_table(const char* table_name);

/**
 * Check if a function is a write operation function
 *
 * This uses a blacklist approach - only functions known to perform
 * write operations or have side effects return true.
 *
 * Categories of write functions:
 * - Replication management (pg_create_*_slot, pg_drop_*_slot, etc.)
 * - Statistics management (pg_stat_reset*)
 * - Configuration management (set_config, pg_reload_conf)
 * - Backup/recovery (pg_backup_start, pg_promote, etc.)
 * - Sequence operations (nextval, setval)
 * - Advisory locks (pg_advisory_lock*, pg_advisory_unlock*)
 * - Session state (setseed)
 * - Backend management (pg_cancel_backend)
 *
 * @param func_name The function name to check (case-insensitive)
 * @return true if the function performs write operations or has side effects
 */
bool is_write_function(const char* func_name);

/**
 * Check if a function is a PostgreSQL system function
 *
 * This includes all functions in pg_catalog namespace.
 * Used for informational purposes, routing decisions should use is_write_function().
 *
 * @param func_name The function name to check (case-insensitive)
 * @return true if the function is a system function
 */
bool is_system_function(const char* func_name);

} // namespace pg_sys_catalog
