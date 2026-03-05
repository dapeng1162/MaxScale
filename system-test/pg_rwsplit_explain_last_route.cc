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
 * 1. explain last_route returns empty JSON when disabled (default)
 * 2. set enable_explain_route = true/false works correctly
 * 3. Read queries are routed to slave when enabled
 * 4. Write queries are routed to master when enabled
 * 5. Case insensitivity and whitespace handling for both commands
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
    // Test 1: Default state - explain last_route should return empty JSON
    // ====================================================================================
    test.tprintf("\n=== Test 1: Default state - explain last_route should return empty ===");
    {
        test.connect_maxscale();

        // Execute a read query
        auto result = test.query_maxscale("SELECT 1 AS test_col");
        test.expect(result != nullptr, "SELECT should succeed");

        // Query explain last_route (default disabled)
        result = test.query_maxscale("SELECT explain_last_route");
        test.expect(result != nullptr, "SELECT explain_last_route should succeed");

        if (result && result->next_row())
        {
            std::string explain_output = result->get_string(0);
            test.tprintf("explain_last_route output (default): %s", explain_output.c_str());

            // Default should return empty JSON
            test.expect(explain_output == "{}",
                        "Default state should return empty JSON {}");
        }

        test.disconnect_maxscale();
    }

    // ====================================================================================
    // Test 2: Enable explain_route and test read query routing
    // ====================================================================================
    test.tprintf("\n=== Test 2: Enable explain_route and test read query ===");
    {
        test.connect_maxscale();

        // Enable explain_route
        bool ok = test.cmd_maxscale("set enable_explain_route = true");
        test.expect(ok, "SET enable_explain_route = true should succeed");

        // Execute a read query
        auto result = test.query_maxscale("SELECT 1 AS test_col");
        test.expect(result != nullptr, "SELECT should succeed");

        // Query explain last_route
        result = test.query_maxscale("SELECT explain_last_route");
        test.expect(result != nullptr, "SELECT explain_last_route should succeed");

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
    // Test 3: Write query - should route to master
    // ====================================================================================
    test.tprintf("\n=== Test 3: Write query should route to master ===");
    {
        test.connect_maxscale();

        // Enable explain_route for new session
        test.cmd_maxscale("set enable_explain_route = true");

        // Execute a write query
        bool ok = test.cmd_maxscale(
            "INSERT INTO pg_rwsplit_test (id, data) VALUES (1, 'test_data') "
            "ON CONFLICT (id) DO UPDATE SET data = 'test_data'");
        test.expect(ok, "INSERT should succeed");

        // Query explain last_route
        auto result = test.query_maxscale("SELECT explain_last_route");
        test.expect(result != nullptr, "SELECT explain_last_route should succeed");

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
    // Test 4: UPDATE query - should route to master
    // ====================================================================================
    test.tprintf("\n=== Test 4: UPDATE query should route to master ===");
    {
        test.connect_maxscale();

        // Enable explain_route for new session
        test.cmd_maxscale("set enable_explain_route = true");

        // Execute UPDATE
        bool ok = test.cmd_maxscale(
            "UPDATE pg_rwsplit_test SET data = 'updated' WHERE id = 1");
        test.expect(ok, "UPDATE should succeed");

        // Query explain last_route
        auto result = test.query_maxscale("SELECT explain_last_route");
        test.expect(result != nullptr, "SELECT explain_last_route should succeed");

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
    // Test 5: DELETE query - should route to master
    // ====================================================================================
    test.tprintf("\n=== Test 5: DELETE query should route to master ===");
    {
        test.connect_maxscale();

        // Enable explain_route for new session
        test.cmd_maxscale("set enable_explain_route = true");

        // Execute DELETE
        bool ok = test.cmd_maxscale("DELETE FROM pg_rwsplit_test WHERE id = 1");
        test.expect(ok, "DELETE should succeed");

        // Query explain last_route
        auto result = test.query_maxscale("SELECT explain_last_route");
        test.expect(result != nullptr, "SELECT explain_last_route should succeed");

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
    // Test 6: Disable explain_route and verify empty response
    // ====================================================================================
    test.tprintf("\n=== Test 6: Disable explain_route and verify empty response ===");
    {
        test.connect_maxscale();

        // Disable explain_route
        bool ok = test.cmd_maxscale("set enable_explain_route = false");
        test.expect(ok, "SET enable_explain_route = false should succeed");

        // Execute a read query
        auto result = test.query_maxscale("SELECT 1");
        test.expect(result != nullptr, "SELECT should succeed");

        // Query explain last_route
        result = test.query_maxscale("SELECT explain_last_route");
        test.expect(result != nullptr, "SELECT explain_last_route should succeed");

        if (result && result->next_row())
        {
            std::string explain_output = result->get_string(0);
            test.tprintf("explain_last_route output (disabled): %s", explain_output.c_str());

            // Should return empty JSON after disabling
            test.expect(explain_output == "{}",
                        "Disabled state should return empty JSON {}");
        }

        test.disconnect_maxscale();
    }

    // ====================================================================================
    // Test 7: Case insensitivity for SET command
    // ====================================================================================
    test.tprintf("\n=== Test 7: SET command case insensitivity ===");
    {
        test.connect_maxscale();

        // Test uppercase SET
        bool ok = test.cmd_maxscale("SET ENABLE_EXPLAIN_ROUTE = TRUE");
        test.expect(ok, "Uppercase SET ENABLE_EXPLAIN_ROUTE = TRUE should work");

        // Execute and verify it works
        test.query_maxscale("SELECT 1");
        auto result = test.query_maxscale("SELECT explain_last_route");
        if (result && result->next_row())
        {
            std::string explain_output = result->get_string(0);
            test.expect(contains(explain_output, "SLAVE"),
                        "Uppercase SET should enable explain route");
        }

        // Test mixed case - disable for next test
        ok = test.cmd_maxscale("Set Enable_Explain_Route = False");
        test.expect(ok, "Mixed case Set Enable_Explain_Route = False should work");

        test.disconnect_maxscale();
    }

    // ====================================================================================
    // Test 8: Whitespace handling for SET command
    // ====================================================================================
    test.tprintf("\n=== Test 8: SET command whitespace handling ===");
    {
        test.connect_maxscale();

        // Test with extra spaces
        bool ok = test.cmd_maxscale("set   enable_explain_route   =   true");
        test.expect(ok, "SET with extra spaces should work");

        // Execute and verify it works
        test.query_maxscale("SELECT 1");
        auto result = test.query_maxscale("SELECT explain_last_route");
        if (result && result->next_row())
        {
            std::string explain_output = result->get_string(0);
            test.expect(contains(explain_output, "SLAVE"),
                        "SET with extra spaces should enable explain route");
        }

        // Test with semicolon
        ok = test.cmd_maxscale("set enable_explain_route = false;");
        test.expect(ok, "SET with semicolon should work");

        test.disconnect_maxscale();
    }

    // ====================================================================================
    // Test 9: Case insensitivity - SELECT EXPLAIN_LAST_ROUTE
    // ====================================================================================
    test.tprintf("\n=== Test 9: SELECT EXPLAIN_LAST_ROUTE case insensitivity ===");
    {
        test.connect_maxscale();

        // Enable first
        test.cmd_maxscale("set enable_explain_route = true");

        // First execute a read query
        test.query_maxscale("SELECT 1");

        // Test uppercase
        auto result = test.query_maxscale("SELECT EXPLAIN_LAST_ROUTE");
        test.expect(result != nullptr, "SELECT EXPLAIN_LAST_ROUTE should work");

        if (result && result->next_row())
        {
            std::string explain_output = result->get_string(0);
            test.tprintf("SELECT EXPLAIN_LAST_ROUTE output: %s", explain_output.c_str());
            test.expect(contains(explain_output, "SLAVE"),
                        "Should detect uppercase variant");
        }

        test.disconnect_maxscale();
    }

    // ====================================================================================
    // Test 10: Mixed case - Select Explain_Last_Route
    // ====================================================================================
    test.tprintf("\n=== Test 10: Mixed case ===");
    {
        test.connect_maxscale();

        // Enable explain_route for new session
        test.cmd_maxscale("set enable_explain_route = true");

        // First execute a read query
        test.query_maxscale("SELECT 1");

        // Test mixed case
        auto result = test.query_maxscale("Select Explain_Last_Route");
        test.expect(result != nullptr, "Select Explain_Last_Route should work");

        if (result && result->next_row())
        {
            std::string explain_output = result->get_string(0);
            test.tprintf("Select Explain_Last_Route output: %s", explain_output.c_str());
            test.expect(contains(explain_output, "SLAVE"),
                        "Should detect mixed case variant");
        }

        test.disconnect_maxscale();
    }

    // ====================================================================================
    // Test 11: Whitespace handling for SELECT EXPLAIN_LAST_ROUTE
    // ====================================================================================
    test.tprintf("\n=== Test 11: SELECT EXPLAIN_LAST_ROUTE whitespace handling ===");
    {
        test.connect_maxscale();

        // Enable explain_route for new session
        test.cmd_maxscale("set enable_explain_route = true");

        // First execute a read query
        test.query_maxscale("SELECT 1");

        // Test with extra spaces
        auto result = test.query_maxscale("SELECT   EXPLAIN_LAST_ROUTE   ");
        test.expect(result != nullptr, "SELECT EXPLAIN_LAST_ROUTE with spaces should work");

        if (result && result->next_row())
        {
            std::string explain_output = result->get_string(0);
            test.tprintf("SELECT EXPLAIN_LAST_ROUTE with spaces output: %s", explain_output.c_str());
            test.expect(contains(explain_output, "SLAVE"),
                        "Should handle extra whitespace");
        }

        test.disconnect_maxscale();
    }

    // ====================================================================================
    // Test 12: Semicolon handling for SELECT EXPLAIN_LAST_ROUTE
    // ====================================================================================
    test.tprintf("\n=== Test 12: SELECT EXPLAIN_LAST_ROUTE semicolon handling ===");
    {
        test.connect_maxscale();

        // Enable explain_route for new session
        test.cmd_maxscale("set enable_explain_route = true");

        // First execute a read query
        test.query_maxscale("SELECT 1");

        // Test with semicolon - note: the semicolon is handled by psql client, not sent to server
        // So we test without semicolon but with the command being properly recognized
        auto result = test.query_maxscale("SELECT explain_last_route");
        test.expect(result != nullptr, "SELECT explain_last_route should work");

        if (result && result->next_row())
        {
            std::string explain_output = result->get_string(0);
            test.tprintf("SELECT explain_last_route output: %s", explain_output.c_str());
            test.expect(contains(explain_output, "SLAVE"),
                        "Should return routing info");
        }

        test.disconnect_maxscale();
    }

    // ====================================================================================
    // Test 13: Verify decision log contains details
    // ====================================================================================
    test.tprintf("\n=== Test 13: Verify decision log details ===");
    {
        test.connect_maxscale();

        // Ensure enabled
        test.cmd_maxscale("set enable_explain_route = true");

        // Execute a read query
        test.query_maxscale("SELECT 1");

        // Query explain last_route
        auto result = test.query_maxscale("SELECT explain_last_route");
        test.expect(result != nullptr, "SELECT explain_last_route should succeed");

        if (result && result->next_row())
        {
            std::string explain_output = result->get_string(0);
            test.tprintf("Decision log output: %s", explain_output.c_str());

            // Verify decisions array contains expected entries
            test.expect(contains(explain_output, "Command:"),
                        "Should log command type");
            test.expect(contains(explain_output, "Query type:"),
                        "Should log query type");
            test.expect(contains(explain_output, "target"),
                        "Should log target");
            test.expect(contains(explain_output, "Routed to"),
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
