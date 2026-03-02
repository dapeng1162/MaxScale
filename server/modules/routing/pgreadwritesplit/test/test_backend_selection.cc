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

// Include pgreadwritesplit first to set MXB_MODULE_NAME
#include "../pgreadwritesplit.hh"

#include <cstdio>
#include <cstring>
#include <cstdint>
#include <chrono>
#include <maxbase/log.hh>

using namespace pgrwsplit;
using namespace std::chrono;

namespace
{

int fails = 0;

void test(bool result, const char* msg)
{
    if (!result)
    {
        fails++;
        printf("FAIL: %s\n", msg);
    }
}

#define TEST(t) test(t, #t)

// ===== Helper tests for target_is_* functions =====

void test_target_is_master()
{
    printf("Testing target_is_master()...\n");

    TEST(target_is_master(TARGET_MASTER) == true);
    TEST(target_is_master(TARGET_SLAVE) == false);
    TEST(target_is_master(TARGET_ALL) == false);
    TEST(target_is_master(TARGET_UNDEFINED) == false);
    TEST(target_is_master(TARGET_MASTER | TARGET_SLAVE) == true);
}

void test_target_is_slave()
{
    printf("Testing target_is_slave()...\n");

    TEST(target_is_slave(TARGET_MASTER) == false);
    TEST(target_is_slave(TARGET_SLAVE) == true);
    TEST(target_is_slave(TARGET_ALL) == false);
    TEST(target_is_slave(TARGET_UNDEFINED) == false);
    TEST(target_is_slave(TARGET_MASTER | TARGET_SLAVE) == true);
}

void test_target_is_all()
{
    printf("Testing target_is_all()...\n");

    TEST(target_is_all(TARGET_MASTER) == false);
    TEST(target_is_all(TARGET_SLAVE) == false);
    TEST(target_is_all(TARGET_ALL) == true);
    TEST(target_is_all(TARGET_UNDEFINED) == false);
}

// ===== SelectCriteria enum tests =====

void test_select_criteria_values()
{
    printf("Testing SelectCriteria enum values...\n");

    // Ensure enum values are distinct
    TEST(static_cast<int>(SelectCriteria::LEAST_GLOBAL_CONNECTIONS) !=
         static_cast<int>(SelectCriteria::LEAST_ROUTER_CONNECTIONS));
    TEST(static_cast<int>(SelectCriteria::LEAST_GLOBAL_CONNECTIONS) !=
         static_cast<int>(SelectCriteria::LEAST_BEHIND_MASTER));
    TEST(static_cast<int>(SelectCriteria::LEAST_GLOBAL_CONNECTIONS) !=
         static_cast<int>(SelectCriteria::LEAST_CURRENT_OPERATIONS));
    TEST(static_cast<int>(SelectCriteria::LEAST_GLOBAL_CONNECTIONS) !=
         static_cast<int>(SelectCriteria::ADAPTIVE_ROUTING));
}

// ===== PgRWSConfig::Values tests =====

void test_config_values_defaults()
{
    printf("Testing PgRWSConfig::Values defaults...\n");

    // Create a Values struct and check defaults
    PgRWSConfig::Values values{};  // Use value-initialization

    // Note: These are the default values from the configuration
    // We can verify the struct is properly constructible
    TEST(values.max_slave_connections >= 0);
    TEST(values.max_slave_connections <= 255);
}

void test_config_values_types()
{
    printf("Testing PgRWSConfig::Values types...\n");

    PgRWSConfig::Values values{};

    // Test that we can assign values
    values.slave_selection_criteria = SelectCriteria::LEAST_GLOBAL_CONNECTIONS;
    TEST(values.slave_selection_criteria == SelectCriteria::LEAST_GLOBAL_CONNECTIONS);

    values.slave_selection_criteria = SelectCriteria::LEAST_CURRENT_OPERATIONS;
    TEST(values.slave_selection_criteria == SelectCriteria::LEAST_CURRENT_OPERATIONS);

    values.master_accept_reads = true;
    TEST(values.master_accept_reads == true);

    values.master_accept_reads = false;
    TEST(values.master_accept_reads == false);

    values.master_reconnection = true;
    TEST(values.master_reconnection == true);

    values.lazy_connect = false;
    TEST(values.lazy_connect == false);

    values.strict_tmp_tables = true;
    TEST(values.strict_tmp_tables == true);

    values.max_slave_connections = 10;
    TEST(values.max_slave_connections == 10);

    values.max_replication_lag = std::chrono::seconds(5);
    TEST(values.max_replication_lag == std::chrono::seconds(5));
}

// ===== RouteTarget enum tests =====

void test_route_target_values()
{
    printf("Testing RouteTarget enum values...\n");

    TEST(TARGET_UNDEFINED == 0x00);
    TEST(TARGET_MASTER == 0x01);
    TEST(TARGET_SLAVE == 0x02);
    TEST(TARGET_ALL == 0x08);
}

void test_route_target_combinations()
{
    printf("Testing RouteTarget combinations...\n");

    // Test bitwise combinations
    uint8_t combined = TARGET_MASTER | TARGET_SLAVE;
    TEST(target_is_master(combined) == true);
    TEST(target_is_slave(combined) == true);

    combined = TARGET_MASTER | TARGET_ALL;
    TEST(target_is_master(combined) == true);
    TEST(target_is_all(combined) == true);
    TEST(target_is_slave(combined) == false);
}

} // namespace

int main(int argc, char** argv)
{
    mxb::Log log;

    printf("=== Backend Selection Unit Tests ===\n\n");

    // Target helper tests
    test_target_is_master();
    test_target_is_slave();
    test_target_is_all();

    // SelectCriteria tests
    test_select_criteria_values();

    // Config values tests
    test_config_values_defaults();
    test_config_values_types();

    // RouteTarget tests
    test_route_target_values();
    test_route_target_combinations();

    printf("\n=== Test Summary ===\n");
    if (fails == 0)
    {
        printf("All tests PASSED!\n");
        return 0;
    }
    else
    {
        printf("%d test(s) FAILED!\n", fails);
        return 1;
    }
}
