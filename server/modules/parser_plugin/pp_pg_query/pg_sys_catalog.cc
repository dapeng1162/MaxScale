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

#include "pg_sys_catalog.hh"
#include <stdlib.h>
#include <string.h>
#include <maxbase/assert.hh>

namespace pg_sys_catalog
{

//
// PostgreSQL System Tables (pg_catalog schema)
// All queries involving these tables should be routed to master
//
// Based on PostgreSQL 17 system catalog
// See docs/postgres/pg_system_catalog_analysis.md for full details
//
static const char* SYSTEM_TABLES[] = {
    // Core system catalog tables
    "pg_aggregate",
    "pg_am",
    "pg_amop",
    "pg_amproc",
    "pg_attrdef",
    "pg_attribute",
    "pg_auth_members",
    "pg_authid",
    "pg_cast",
    "pg_class",
    "pg_collation",
    "pg_constraint",
    "pg_conversion",
    "pg_database",
    "pg_db_role_setting",
    "pg_default_acl",
    "pg_depend",
    "pg_description",
    "pg_enum",
    "pg_event_trigger",
    "pg_extension",
    "pg_foreign_data_wrapper",
    "pg_foreign_server",
    "pg_foreign_table",
    "pg_index",
    "pg_inherits",
    "pg_init_privs",
    "pg_language",
    "pg_largeobject",
    "pg_largeobject_metadata",
    "pg_namespace",
    "pg_opclass",
    "pg_operator",
    "pg_opfamily",
    "pg_parameter_acl",
    "pg_partitioned_table",
    "pg_policy",
    "pg_proc",
    "pg_publication",
    "pg_publication_namespace",
    "pg_publication_rel",
    "pg_range",
    "pg_replication_origin",
    "pg_rewrite",
    "pg_seclabel",
    "pg_sequence",
    "pg_shdepend",
    "pg_shdescription",
    "pg_shseclabel",
    "pg_statistic",
    "pg_statistic_ext",
    "pg_statistic_ext_data",
    "pg_subscription",
    "pg_subscription_rel",
    "pg_tablespace",
    "pg_transform",
    "pg_trigger",
    "pg_ts_config",
    "pg_ts_config_map",
    "pg_ts_dict",
    "pg_ts_parser",
    "pg_ts_template",
    "pg_type",
    "pg_user_mapping",
};

const size_t N_SYSTEM_TABLES = sizeof(SYSTEM_TABLES) / sizeof(SYSTEM_TABLES[0]);

//
// Write Operation Functions (Blacklist)
// These functions perform write operations or have side effects
// and should cause queries to be routed to master
//
// Based on docs/postgres/pg_routing_decision_reference.md
//
static const char* WRITE_FUNCTIONS[] = {
    //
    // Replication management functions
    //
    "pg_create_physical_replication_slot",
    "pg_create_logical_replication_slot",
    "pg_drop_replication_slot",
    "pg_copy_physical_replication_slot",
    "pg_copy_logical_replication_slot",
    "pg_replication_origin_create",
    "pg_replication_origin_drop",
    "pg_replication_origin_advance",
    "pg_logical_emit_message",

    //
    // Advisory locks (session-level)
    //
    "pg_advisory_lock",
    "pg_advisory_lock_shared",
    "pg_advisory_unlock",
    "pg_advisory_unlock_shared",
    "pg_advisory_unlock_all",
    "pg_advisory_xact_lock",
    "pg_advisory_xact_lock_shared",

    //
    // Statistics management functions
    //
    "pg_stat_reset",
    "pg_stat_reset_shared",
    "pg_stat_reset_single_table_counters",
    "pg_stat_reset_single_function_counters",
    "pg_stat_reset_replication_slot",
    "pg_stat_reset_slru",

    //
    // Configuration management functions
    //
    "set_config",
    "pg_reload_conf",
    "pg_rotate_logfile",
    "pg_log_backend_memory_contexts",

    //
    // Backup/recovery functions
    //
    "pg_backup_start",
    "pg_backup_stop",
    "pg_create_restore_point",
    "pg_promote",
    "pg_wal_replay_pause",
    "pg_wal_replay_resume",

    //
    // Sequence operations (have side effects)
    //
    "nextval",
    "setval",

    //
    // Session state modification
    //
    "setseed",

    //
    // Backend management
    //
    "pg_cancel_backend",
};

const size_t N_WRITE_FUNCTIONS = sizeof(WRITE_FUNCTIONS) / sizeof(WRITE_FUNCTIONS[0]);

//
// Read-only System Functions (Whitelist)
// These are common system functions that are safe to route to slaves
// Used for informational purposes
//
static const char* READONLY_SYSTEM_FUNCTIONS[] = {
    // System information
    "version",
    "current_database",
    "current_user",
    "session_user",
    "user",
    "pg_backend_pid",
    "pg_is_in_recovery",
    "pg_postmaster_start_time",
    "pg_conf_load_time",

    // Date/time functions
    "now",
    "current_timestamp",
    "current_date",
    "current_time",
    "clock_timestamp",
    "statement_timestamp",
    "transaction_timestamp",
    "timeofday",

    // Math functions (subset of common ones)
    "abs",
    "round",
    "ceil",
    "floor",
    "sqrt",
    "power",
    "random",

    // String functions (subset of common ones)
    "concat",
    "length",
    "lower",
    "upper",
    "substring",
    "replace",
    "trim",
};

const size_t N_READONLY_SYSTEM_FUNCTIONS = sizeof(READONLY_SYSTEM_FUNCTIONS) / sizeof(READONLY_SYSTEM_FUNCTIONS[0]);

//
// Module state
//
static struct
{
    bool initialized;
} unit = {false};

//
// Comparison functions for qsort/bsearch
//
// NOTE: sort_compare and search_compare are not identical, so don't
// optimize either of them away.

static int sort_compare(const void* key, const void* value)
{
    return strcasecmp(*(const char**) key, *(const char**) value);
}

static int search_compare(const void* key, const void* value)
{
    return strcasecmp((const char*) key, *(const char**) value);
}

//
// API Implementation
//

void init()
{
    mxb_assert(!unit.initialized);

    // Sort all lookup tables for binary search
    qsort(SYSTEM_TABLES, N_SYSTEM_TABLES, sizeof(char*), sort_compare);
    qsort(WRITE_FUNCTIONS, N_WRITE_FUNCTIONS, sizeof(char*), sort_compare);
    qsort(READONLY_SYSTEM_FUNCTIONS, N_READONLY_SYSTEM_FUNCTIONS, sizeof(char*), sort_compare);

    unit.initialized = true;
}

void finish()
{
    mxb_assert(unit.initialized);
    unit.initialized = false;
}

bool is_system_table(const char* table_name)
{
    mxb_assert(unit.initialized);

    if (!table_name)
    {
        return false;
    }

    // Quick check: system tables start with "pg_"
    // This avoids the binary search for most user tables
    if (strncasecmp(table_name, "pg_", 3) != 0)
    {
        return false;
    }

    void* result = bsearch(table_name,
                           SYSTEM_TABLES,
                           N_SYSTEM_TABLES,
                           sizeof(char*),
                           search_compare);

    return result != nullptr;
}

bool is_write_function(const char* func_name)
{
    mxb_assert(unit.initialized);

    if (!func_name)
    {
        return false;
    }

    void* result = bsearch(func_name,
                           WRITE_FUNCTIONS,
                           N_WRITE_FUNCTIONS,
                           sizeof(char*),
                           search_compare);

    return result != nullptr;
}

bool is_system_function(const char* func_name)
{
    mxb_assert(unit.initialized);

    if (!func_name)
    {
        return false;
    }

    // Check if it's in the write functions list
    if (is_write_function(func_name))
    {
        return true;
    }

    // Check if it's in the readonly system functions list
    void* result = bsearch(func_name,
                           READONLY_SYSTEM_FUNCTIONS,
                           N_READONLY_SYSTEM_FUNCTIONS,
                           sizeof(char*),
                           search_compare);

    return result != nullptr;
}

} // namespace pg_sys_catalog
