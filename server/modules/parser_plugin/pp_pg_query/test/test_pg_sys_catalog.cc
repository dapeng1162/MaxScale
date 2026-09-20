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
#include <iostream>
#include <cstring>
#include <maxbase/log.hh>

using namespace std;

static int errors = 0;

#define TEST_ASSERT(expr) \
    do { \
        if (!(expr)) { \
            cerr << "FAILED: " << #expr << " at line " << __LINE__ << endl; \
            ++errors; \
        } \
    } while (0)

void test_system_tables()
{
    cout << "Testing system table detection..." << endl;

    // These should be detected as system tables (catalog tables)
    TEST_ASSERT(pg_sys_catalog::is_system_table("pg_class") == true);
    TEST_ASSERT(pg_sys_catalog::is_system_table("pg_attribute") == true);
    TEST_ASSERT(pg_sys_catalog::is_system_table("pg_index") == true);
    TEST_ASSERT(pg_sys_catalog::is_system_table("pg_database") == true);
    TEST_ASSERT(pg_sys_catalog::is_system_table("pg_namespace") == true);
    TEST_ASSERT(pg_sys_catalog::is_system_table("pg_proc") == true);
    TEST_ASSERT(pg_sys_catalog::is_system_table("pg_type") == true);
    TEST_ASSERT(pg_sys_catalog::is_system_table("pg_authid") == true);
    TEST_ASSERT(pg_sys_catalog::is_system_table("pg_constraint") == true);

    // Note: pg_tables, pg_stat_activity are system VIEWS, not catalog tables
    // They are intentionally NOT in the system tables list
    // Routing decisions for views should be handled at the rules layer
    TEST_ASSERT(pg_sys_catalog::is_system_table("pg_tables") == false);
    TEST_ASSERT(pg_sys_catalog::is_system_table("pg_stat_activity") == false);

    // Case insensitive
    TEST_ASSERT(pg_sys_catalog::is_system_table("PG_CLASS") == true);
    TEST_ASSERT(pg_sys_catalog::is_system_table("Pg_Class") == true);
    TEST_ASSERT(pg_sys_catalog::is_system_table("pG_aTtRiBuTe") == true);

    // These should NOT be detected as system tables
    TEST_ASSERT(pg_sys_catalog::is_system_table("my_table") == false);
    TEST_ASSERT(pg_sys_catalog::is_system_table("users") == false);
    TEST_ASSERT(pg_sys_catalog::is_system_table("pgx_something") == false);
    TEST_ASSERT(pg_sys_catalog::is_system_table("my_pg_table") == false);

    // Edge cases
    TEST_ASSERT(pg_sys_catalog::is_system_table(nullptr) == false);
    TEST_ASSERT(pg_sys_catalog::is_system_table("") == false);
    TEST_ASSERT(pg_sys_catalog::is_system_table("pg_") == false);
    TEST_ASSERT(pg_sys_catalog::is_system_table("pg") == false);

    cout << "System table tests completed." << endl;
}

void test_write_functions()
{
    cout << "Testing write function detection..." << endl;

    // Replication management
    TEST_ASSERT(pg_sys_catalog::is_write_function("pg_create_physical_replication_slot") == true);
    TEST_ASSERT(pg_sys_catalog::is_write_function("pg_create_logical_replication_slot") == true);
    TEST_ASSERT(pg_sys_catalog::is_write_function("pg_drop_replication_slot") == true);

    // Advisory locks
    TEST_ASSERT(pg_sys_catalog::is_write_function("pg_advisory_lock") == true);
    TEST_ASSERT(pg_sys_catalog::is_write_function("pg_advisory_unlock") == true);
    TEST_ASSERT(pg_sys_catalog::is_write_function("pg_advisory_unlock_all") == true);
    TEST_ASSERT(pg_sys_catalog::is_write_function("pg_advisory_xact_lock") == true);

    // Statistics management
    TEST_ASSERT(pg_sys_catalog::is_write_function("pg_stat_reset") == true);
    TEST_ASSERT(pg_sys_catalog::is_write_function("pg_stat_reset_shared") == true);
    TEST_ASSERT(pg_sys_catalog::is_write_function("pg_stat_reset_single_table_counters") == true);

    // Configuration management
    TEST_ASSERT(pg_sys_catalog::is_write_function("set_config") == true);
    TEST_ASSERT(pg_sys_catalog::is_write_function("pg_reload_conf") == true);

    // Backup/recovery
    TEST_ASSERT(pg_sys_catalog::is_write_function("pg_backup_start") == true);
    TEST_ASSERT(pg_sys_catalog::is_write_function("pg_backup_stop") == true);
    TEST_ASSERT(pg_sys_catalog::is_write_function("pg_promote") == true);
    TEST_ASSERT(pg_sys_catalog::is_write_function("pg_wal_replay_pause") == true);

    // Sequence operations
    TEST_ASSERT(pg_sys_catalog::is_write_function("nextval") == true);
    TEST_ASSERT(pg_sys_catalog::is_write_function("setval") == true);

    // Session state
    TEST_ASSERT(pg_sys_catalog::is_write_function("setseed") == true);

    // Backend management
    TEST_ASSERT(pg_sys_catalog::is_write_function("pg_cancel_backend") == true);

    // Case insensitive
    TEST_ASSERT(pg_sys_catalog::is_write_function("NEXTVAL") == true);
    TEST_ASSERT(pg_sys_catalog::is_write_function("Set_Config") == true);
    TEST_ASSERT(pg_sys_catalog::is_write_function("Pg_Stat_Reset") == true);

    // These should NOT be detected as write functions
    TEST_ASSERT(pg_sys_catalog::is_write_function("version") == false);
    TEST_ASSERT(pg_sys_catalog::is_write_function("current_database") == false);
    TEST_ASSERT(pg_sys_catalog::is_write_function("now") == false);
    TEST_ASSERT(pg_sys_catalog::is_write_function("abs") == false);
    TEST_ASSERT(pg_sys_catalog::is_write_function("concat") == false);
    TEST_ASSERT(pg_sys_catalog::is_write_function("pg_is_in_recovery") == false);
    TEST_ASSERT(pg_sys_catalog::is_write_function("my_function") == false);

    // Edge cases
    TEST_ASSERT(pg_sys_catalog::is_write_function(nullptr) == false);
    TEST_ASSERT(pg_sys_catalog::is_write_function("") == false);

    cout << "Write function tests completed." << endl;
}

void test_system_functions()
{
    cout << "Testing system function detection..." << endl;

    // Write functions are also system functions
    TEST_ASSERT(pg_sys_catalog::is_system_function("nextval") == true);
    TEST_ASSERT(pg_sys_catalog::is_system_function("set_config") == true);
    TEST_ASSERT(pg_sys_catalog::is_system_function("pg_stat_reset") == true);

    // Readonly system functions
    TEST_ASSERT(pg_sys_catalog::is_system_function("version") == true);
    TEST_ASSERT(pg_sys_catalog::is_system_function("current_database") == true);
    TEST_ASSERT(pg_sys_catalog::is_system_function("current_user") == true);
    TEST_ASSERT(pg_sys_catalog::is_system_function("pg_backend_pid") == true);
    TEST_ASSERT(pg_sys_catalog::is_system_function("pg_is_in_recovery") == true);
    TEST_ASSERT(pg_sys_catalog::is_system_function("now") == true);
    TEST_ASSERT(pg_sys_catalog::is_system_function("abs") == true);
    TEST_ASSERT(pg_sys_catalog::is_system_function("concat") == true);

    // Case insensitive
    TEST_ASSERT(pg_sys_catalog::is_system_function("VERSION") == true);
    TEST_ASSERT(pg_sys_catalog::is_system_function("Now") == true);

    // Non-system functions
    TEST_ASSERT(pg_sys_catalog::is_system_function("my_function") == false);
    TEST_ASSERT(pg_sys_catalog::is_system_function("custom_func") == false);

    // Edge cases
    TEST_ASSERT(pg_sys_catalog::is_system_function(nullptr) == false);
    TEST_ASSERT(pg_sys_catalog::is_system_function("") == false);

    cout << "System function tests completed." << endl;
}

int main(int argc, char* argv[])
{
    mxb::Log log;

    cout << "=== PostgreSQL System Catalog Tests ===" << endl;

    pg_sys_catalog::init();

    test_system_tables();
    test_write_functions();
    test_system_functions();

    pg_sys_catalog::finish();

    cout << "=======================================" << endl;
    if (errors == 0)
    {
        cout << "All tests PASSED!" << endl;
        return 0;
    }
    else
    {
        cout << errors << " test(s) FAILED!" << endl;
        return 1;
    }
}
