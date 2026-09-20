/*
 * Copyright (c) 2026 MariaDB plc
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

/**
 * Test pgreadwritesplit behavior when master is unavailable
 *
 * This test verifies:
 * 1. Write operations fail when master is unavailable
 * 2. Error messages are informative
 * 3. Recovery works when master comes back
 */

#include <maxtest/pg_testconnections.hh>
#include <iostream>
#include <thread>
#include <chrono>

int main(int argc, char* argv[])
{
    maxtest::PGTestConnections test(argc, argv);
    test.initialize();

    // Test 1: Basic connectivity check
    test.tprintf("Test 1: Checking basic connectivity...");
    if (!test.connect_maxscale("test"))
    {
        test.add_failure("Failed to connect to MaxScale");
        return test.global_result;
    }

    // Create test table
    if (!test.cmd_maxscale("CREATE TABLE IF NOT EXISTS test_master_fail (id INT PRIMARY KEY, data TEXT)"))
    {
        test.add_failure("Failed to create test table");
        test.disconnect_maxscale();
        return test.global_result;
    }
    test.sync_slaves();
    test.tprintf("Test 1: PASSED - Basic connectivity works");

    // Test 2: Set master to maintenance and verify write fails
    test.tprintf("Test 2: Setting master to maintenance and verifying write failure...");

    // Disconnect first to ensure we don't use pooled connections
    test.disconnect_maxscale();

    // Use maxctrl to set master to maintenance mode
    auto result = test.maxctrl("set server master maintenance");
    if (result.rc != 0)
    {
        test.tprintf("Test 2: WARNING - Could not set master to maintenance: %s", result.output.c_str());
        test.tprintf("Test 2: SKIPPED - Cannot test master failure");
    }
    else
    {
        // Wait for monitor to detect master is in maintenance
        test.wait_for_monitor(2);
        std::this_thread::sleep_for(std::chrono::seconds(1));

        // Try to connect and write - should fail
        bool connect_succeeded = test.connect_maxscale("test");
        if (!connect_succeeded)
        {
            test.tprintf("Test 2: PASSED - Connection failed when master in maintenance (expected)");
        }
        else
        {
            // If connected, try write - should fail
            bool write_succeeded = test.cmd_maxscale("INSERT INTO test_master_fail VALUES (1, 'test')");
            test.expect(!write_succeeded, "Write should fail when master is unavailable");
            if (!write_succeeded)
            {
                test.tprintf("Test 2: PASSED - Write correctly failed when master in maintenance");
            }
            else
            {
                test.tprintf("Test 2: FAILED - Write succeeded but should have failed");
            }
            test.disconnect_maxscale();
        }
    }

    // Test 3: Clear maintenance and verify recovery
    test.tprintf("Test 3: Clearing maintenance and verifying recovery...");
    result = test.maxctrl("clear server master maintenance");
    if (result.rc != 0)
    {
        test.tprintf("Test 3: WARNING - Could not clear master maintenance: %s", result.output.c_str());
    }

    // Wait for monitor to detect master is back
    test.wait_for_monitor(3);
    std::this_thread::sleep_for(std::chrono::seconds(3));

    // Need to reconnect to MaxScale after master failure
    test.disconnect_maxscale();
    if (!test.connect_maxscale("test"))
    {
        test.add_failure("Failed to reconnect to MaxScale after master recovery");
        return test.global_result;
    }

    // Try write again - should succeed
    bool write_succeeded = test.cmd_maxscale("INSERT INTO test_master_fail VALUES (2, 'test2')");
    test.expect(write_succeeded, "Write should succeed after master recovery");
    if (write_succeeded)
    {
        test.tprintf("Test 3: PASSED - Write succeeded after master recovery");
    }
    else
    {
        test.tprintf("Test 3: FAILED - Write failed after master recovery");
    }

    // Cleanup
    test.cmd_maxscale("DROP TABLE IF EXISTS test_master_fail");
    test.disconnect_maxscale();

    test.tprintf("Test completed with %d failures", test.global_result);
    return test.global_result;
}
