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
 * @file pg_rwsplit_explain_last_route.cc
 *
 * Integration test for explain_last_route functionality in pgreadwritesplit.
 *
 * This test verifies:
 * 1. explain last_route returns routing decision from previous query
 * 2. Read queries are routed to slave
 * 3. Write queries are routed to master
 * 4. Case insensitivity and whitespace handling
 */

#include <maxtest/pg_testconnections.hh>
#include <iostream>
#include <string>

// Helper to check if string contains substring
bool contains(const std::string& str, const std::string& substr)
{
    return str.find(substr) != std::string::npos;
}

int main(int argc, char* argv[])
{
    PGTestConnections test(argc, argv);
    test.initialize();
    test.reset_timeout();

    test.tprintf("Starting PostgreSQL explain_last_route integration test");

    // ====================================================================================
    // Test setup: Create test table
    // ====================================================================================
    test.tprintf("\n=== Setup: Create test table ===");
    {
        test.connect_maxscale();
        test.cmd_maxscale("DROP TABLE IF EXISTS pg_rwsplit_test");
        test.cmd_maxscale("CREATE TABLE pg_rwsplit_test (id INT PRIMARY KEY, data TEXT)");
        test.disconnect_maxscale();
    }

    // ====================================================================================
    // Test 1: Read query - should route to slave
    // ====================================================================================
    test.tprintf("\n=== Test 1: Read query should route to slave ===");
    {
        test.connect_maxscale();

        // Execute a read query
        auto result = test.query_maxscale("SELECT 1 AS test_col");
        test.expect(result != nullptr, "SELECT should succeed");

        // Query explain last_route
        result = test.query_maxscale("explain last_route");
        test.expect(result != nullptr, "explain last_route should succeed");

        if (result && result->next_row())
        {
            std::string explain_output = result->get_string(0);
            test.tprintf("explain_last_route output: %s", explain_output.c_str());

            // Verify the output contains expected fields
            test.expect(contains(explain_output, "SLAVE"),
                        "Read query should be routed to SLAVE");
            test.expect(contains(explain_output, "server2"),
                        "Should show server2 as backend");
            test.expect(contains(explain_output, "READ"),
                        "Should show query type as READ");
        }

        test.disconnect_maxscale();
    }

    // ====================================================================================
    // Test 2: Write query - should route to master
    // ====================================================================================
    test.tprintf("\n=== Test 2: Write query should route to master ===");
    {
        test.connect_maxscale();

        // Execute a write query
        bool ok = test.cmd_maxscale(
            "INSERT INTO pg_rwsplit_test (id, data) VALUES (1, 'test_data') "
            "ON CONFLICT (id) DO UPDATE SET data = 'test_data'");
        test.expect(ok, "INSERT should succeed");

        // Query explain last_route
        auto result = test.query_maxscale("explain last_route");
        test.expect(result != nullptr, "explain last_route should succeed");

        if (result && result->next_row())
        {
            std::string explain_output = result->get_string(0);
            test.tprintf("explain_last_route output: %s", explain_output.c_str());

            // Verify the output contains expected fields
            test.expect(contains(explain_output, "MASTER"),
                        "Write query should be routed to MASTER");
            test.expect(contains(explain_output, "server1"),
                        "Should show server1 as backend");
            test.expect(contains(explain_output, "WRITE"),
                        "Should show query type as WRITE");
        }

        test.disconnect_maxscale();
    }

    // ====================================================================================
    // Test 3: UPDATE query - should route to master
    // ====================================================================================
    test.tprintf("\n=== Test 3: UPDATE query should route to master ===");
    {
        test.connect_maxscale();

        // Execute UPDATE
        bool ok = test.cmd_maxscale(
            "UPDATE pg_rwsplit_test SET data = 'updated' WHERE id = 1");
        test.expect(ok, "UPDATE should succeed");

        // Query explain last_route
        auto result = test.query_maxscale("explain last_route");
        test.expect(result != nullptr, "explain last_route should succeed");

        if (result && result->next_row())
        {
            std::string explain_output = result->get_string(0);
            test.tprintf("explain_last_route output: %s", explain_output.c_str());

            test.expect(contains(explain_output, "MASTER"),
                        "UPDATE should be routed to MASTER");
            test.expect(contains(explain_output, "WRITE"),
                        "Should show query type as WRITE");
        }

        test.disconnect_maxscale();
    }

    // ====================================================================================
    // Test 4: DELETE query - should route to master
    // ====================================================================================
    test.tprintf("\n=== Test 4: DELETE query should route to master ===");
    {
        test.connect_maxscale();

        // Execute DELETE
        bool ok = test.cmd_maxscale("DELETE FROM pg_rwsplit_test WHERE id = 1");
        test.expect(ok, "DELETE should succeed");

        // Query explain last_route
        auto result = test.query_maxscale("explain last_route");
        test.expect(result != nullptr, "explain last_route should succeed");

        if (result && result->next_row())
        {
            std::string explain_output = result->get_string(0);
            test.tprintf("explain_last_route output: %s", explain_output.c_str());

            test.expect(contains(explain_output, "MASTER"),
                        "DELETE should be routed to MASTER");
            test.expect(contains(explain_output, "WRITE"),
                        "Should show query type as WRITE");
        }

        test.disconnect_maxscale();
    }

    // ====================================================================================
    // Test 5: Case insensitivity - EXPLAIN LAST_ROUTE
    // ====================================================================================
    test.tprintf("\n=== Test 5: Case insensitivity ===");
    {
        test.connect_maxscale();

        // First execute a read query
        test.query_maxscale("SELECT 1");

        // Test uppercase
        auto result = test.query_maxscale("EXPLAIN LAST_ROUTE");
        test.expect(result != nullptr, "EXPLAIN LAST_ROUTE should work");

        if (result && result->next_row())
        {
            std::string explain_output = result->get_string(0);
            test.tprintf("EXPLAIN LAST_ROUTE output: %s", explain_output.c_str());
            test.expect(contains(explain_output, "SLAVE"),
                        "Should detect uppercase variant");
        }

        test.disconnect_maxscale();
    }

    // ====================================================================================
    // Test 6: Case insensitivity - Explain Last_Route
    // ====================================================================================
    test.tprintf("\n=== Test 6: Mixed case ===");
    {
        test.connect_maxscale();

        // First execute a read query
        test.query_maxscale("SELECT 1");

        // Test mixed case
        auto result = test.query_maxscale("Explain Last_Route");
        test.expect(result != nullptr, "Explain Last_Route should work");

        if (result && result->next_row())
        {
            std::string explain_output = result->get_string(0);
            test.tprintf("Explain Last_Route output: %s", explain_output.c_str());
            test.expect(contains(explain_output, "SLAVE"),
                        "Should detect mixed case variant");
        }

        test.disconnect_maxscale();
    }

    // ====================================================================================
    // Test 7: Whitespace handling
    // ====================================================================================
    test.tprintf("\n=== Test 7: Whitespace handling ===");
    {
        test.connect_maxscale();

        // First execute a read query
        test.query_maxscale("SELECT 1");

        // Test with extra spaces
        auto result = test.query_maxscale("explain   last_route   ");
        test.expect(result != nullptr, "explain with spaces should work");

        if (result && result->next_row())
        {
            std::string explain_output = result->get_string(0);
            test.tprintf("explain with spaces output: %s", explain_output.c_str());
            test.expect(contains(explain_output, "SLAVE"),
                        "Should handle extra whitespace");
        }

        test.disconnect_maxscale();
    }

    // ====================================================================================
    // Test 8: Semicolon handling
    // ====================================================================================
    test.tprintf("\n=== Test 8: Semicolon handling ===");
    {
        test.connect_maxscale();

        // First execute a read query
        test.query_maxscale("SELECT 1");

        // Test with semicolon
        auto result = test.query_maxscale("explain last_route;");
        test.expect(result != nullptr, "explain with semicolon should work");

        if (result && result->next_row())
        {
            std::string explain_output = result->get_string(0);
            test.tprintf("explain with semicolon output: %s", explain_output.c_str());
            test.expect(contains(explain_output, "SLAVE"),
                        "Should handle semicolon");
        }

        test.disconnect_maxscale();
    }

    // ====================================================================================
    // Test 9: Verify decision log contains details
    // ====================================================================================
    test.tprintf("\n=== Test 9: Verify decision log details ===");
    {
        test.connect_maxscale();

        // Execute a read query
        test.query_maxscale("SELECT 1");

        // Query explain last_route
        auto result = test.query_maxscale("explain last_route");
        test.expect(result != nullptr, "explain last_route should succeed");

        if (result && result->next_row())
        {
            std::string explain_output = result->get_string(0);
            test.tprintf("Decision log output: %s", explain_output.c_str());

            // Verify decisions array contains expected entries
            test.expect(contains(explain_output, "Command:"),
                        "Should log command type");
            test.expect(contains(explain_output, "Query type:"),
                        "Should log query type");
            test.expect(contains(explain_output, "Target:"),
                        "Should log target");
            test.expect(contains(explain_output, "Selected"),
                        "Should log backend selection");
        }

        test.disconnect_maxscale();
    }

    // ====================================================================================
    // Cleanup
    // ====================================================================================
    test.tprintf("\n=== Cleanup ===");
    {
        test.connect_maxscale();
        test.cmd_maxscale("DROP TABLE IF EXISTS pg_rwsplit_test");
        test.disconnect_maxscale();
    }

    // ====================================================================================
    // Summary
    // ====================================================================================
    test.tprintf("\n=== Test Summary ===");
    if (test.ok())
    {
        test.tprintf("All tests PASSED");
    }
    else
    {
        test.tprintf("Tests FAILED with %d errors", test.global_result);
    }

    return test.global_result;
}
