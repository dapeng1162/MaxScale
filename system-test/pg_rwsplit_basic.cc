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
 * @file pg_rwsplit_basic.cc
 *
 * Basic read/write split test for PostgreSQL MaxScale router.
 *
 * This test verifies:
 * 1. Read queries are routed to slave when master_accept_read=false
 * 2. Write queries are routed to master
 * 3. Data is replicated from master to slave
 */

#include <maxtest/pg_testconnections.hh>
#include <iostream>

int main(int argc, char* argv[])
{
    PGTestConnections test(argc, argv);
    test.initialize();
    test.reset_timeout();

    test.tprintf("Starting PostgreSQL read/write split basic test");
    test.tprintf("MaxScale: %s:%d", getenv("PG_MXS_HOST") ? getenv("PG_MXS_HOST") : "127.0.0.1", 4008);
    test.tprintf("Backend Master: %s:%d", getenv("PG_MASTER_HOST") ? getenv("PG_MASTER_HOST") : "127.0.0.1", 5432);

    // ====================================================================================
    // Test 1: Check MaxScale is alive
    // ====================================================================================
    test.tprintf("\n=== Test 1: Check MaxScale is alive ===");
    test.add_result(test.check_maxscale_alive() != 0, "MaxScale is not alive");
    if (test.failed())
    {
        test.tprintf("MaxScale is not responding, aborting test");
        return test.global_result;
    }
    test.tprintf("MaxScale is alive");

    // ====================================================================================
    // Test 2: Read query should be routed to slave when master_accept_read=false
    // ====================================================================================
    test.tprintf("\n=== Test 2: Verify read query routing (should go to slave) ===");
    {
        test.connect_maxscale();

        // Execute a read query
        auto result = test.query_maxscale("SELECT pg_is_in_recovery()");
        test.expect(result != nullptr, "Read query should succeed");

        if (result && result->next_row())
        {
            std::string is_recovery = result->get_string(0);
            test.tprintf("pg_is_in_recovery() returned: %s", is_recovery.c_str());

            // When master_accept_read=false, reads should go to slave (in recovery)
            // When master_accept_read=true, reads may go to master
            // For this test, we expect master_accept_read=false (default)
            test.expect(is_recovery == "t",
                        "Read should be routed to slave (pg_is_in_recovery() should be 't', got '%s')",
                        is_recovery.c_str());
        }

        test.disconnect_maxscale();
    }

    // ====================================================================================
    // Test 3: Write query should be routed to master
    // ====================================================================================
    test.tprintf("\n=== Test 3: Verify write query routing (should go to master) ===");
    {
        test.connect_maxscale();

        // Create a test table (DDL should go to master)
        bool create_ok = test.cmd_maxscale(
            "CREATE TABLE IF NOT EXISTS pg_rwsplit_test (id INT PRIMARY KEY, data TEXT)");
        test.expect(create_ok, "CREATE TABLE should succeed on master");

        // Insert data (DML should go to master)
        if (create_ok)
        {
            bool insert_ok = test.cmd_maxscale(
                "INSERT INTO pg_rwsplit_test (id, data) VALUES (1, 'test_data') "
                "ON CONFLICT (id) DO UPDATE SET data = 'test_data'");
            test.expect(insert_ok, "INSERT should succeed on master");
        }

        test.disconnect_maxscale();
    }

    // ====================================================================================
    // Test 4: Verify data is replicated to slave
    // ====================================================================================
    test.tprintf("\n=== Test 4: Verify replication to slave ===");
    {
        // Wait for replication
        test.tprintf("Waiting for slaves to sync...");
        bool synced = test.sync_slaves(10);
        test.expect(synced, "Slaves should sync with master within 10 seconds");

        // Connect directly to slave and verify data
        test.connect_slave();
        auto result = test.query_slave("SELECT data FROM pg_rwsplit_test WHERE id = 1");
        test.expect(result != nullptr, "Should be able to query slave");

        if (result && result->next_row())
        {
            std::string data = result->get_string(0);
            test.expect(data == "test_data",
                        "Data should be replicated to slave (expected 'test_data', got '%s')",
                        data.c_str());
            test.tprintf("Data on slave: %s", data.c_str());
        }
        else
        {
            test.add_failure("Data not found on slave");
        }

        test.disconnect_all();
    }

    // ====================================================================================
    // Test 5: Read multiple rows from slave
    // ====================================================================================
    test.tprintf("\n=== Test 5: Read multiple rows via MaxScale ===");
    {
        // Insert more data via MaxScale (should go to master)
        test.connect_maxscale();

        for (int i = 2; i <= 5; i++)
        {
            std::string sql = "INSERT INTO pg_rwsplit_test (id, data) VALUES (" +
                              std::to_string(i) + ", 'data" + std::to_string(i) + "') " +
                              "ON CONFLICT (id) DO UPDATE SET data = 'data" + std::to_string(i) + "'";
            test.expect(test.cmd_maxscale(sql), "Insert %d should succeed", i);
        }

        test.disconnect_maxscale();

        // Sync and verify
        test.sync_slaves(5);

        // Read via MaxScale (should go to slave)
        test.connect_maxscale();
        auto result = test.query_maxscale("SELECT COUNT(*) FROM pg_rwsplit_test");
        test.expect(result != nullptr, "SELECT COUNT should work");

        if (result && result->next_row())
        {
            int count = result->get_int(0);
            test.expect(count >= 5, "Should have at least 5 rows (got %d)", count);
            test.tprintf("Row count: %d", count);
        }

        // Verify we're on slave
        auto recovery_result = test.query_maxscale("SELECT pg_is_in_recovery()");
        if (recovery_result && recovery_result->next_row())
        {
            std::string is_recovery = recovery_result->get_string(0);
            test.expect(is_recovery == "t",
                        "Read query should be on slave (pg_is_in_recovery=%s)",
                        is_recovery.c_str());
        }

        test.disconnect_maxscale();
    }

    // ====================================================================================
    // Test 6: Transaction handling - BEGIN should route to master
    // ====================================================================================
    test.tprintf("\n=== Test 6: Transaction handling ===");
    {
        test.connect_maxscale();

        // BEGIN should route to master
        test.expect(test.cmd_maxscale("BEGIN"), "BEGIN should succeed");

        // Inside transaction, all queries should stay on same backend
        auto result = test.query_maxscale("SELECT pg_is_in_recovery()");
        test.expect(result != nullptr, "SELECT in transaction should work");

        if (result && result->next_row())
        {
            std::string is_recovery = result->get_string(0);
            test.tprintf("Inside transaction - pg_is_in_recovery(): %s", is_recovery.c_str());
            // In transaction, we should stay on the same backend
        }

        // Insert inside transaction
        test.expect(test.cmd_maxscale(
            "INSERT INTO pg_rwsplit_test (id, data) VALUES (100, 'transaction_test') "
            "ON CONFLICT (id) DO UPDATE SET data = 'transaction_test'"),
            "INSERT in transaction should succeed");

        // Commit
        test.expect(test.cmd_maxscale("COMMIT"), "COMMIT should succeed");

        test.disconnect_maxscale();

        // Verify data was committed
        test.sync_slaves(5);
        test.connect_slave();
        auto result2 = test.query_slave("SELECT data FROM pg_rwsplit_test WHERE id = 100");
        if (result2 && result2->next_row())
        {
            std::string data = result2->get_string(0);
            test.expect(data == "transaction_test",
                        "Transaction data should be committed (got '%s')", data.c_str());
        }
        test.disconnect_all();
    }

    // ====================================================================================
    // Test 7: Cleanup
    // ====================================================================================
    test.tprintf("\n=== Test 7: Cleanup ===");
    {
        test.connect_maxscale();
        test.cmd_maxscale("DROP TABLE IF EXISTS pg_rwsplit_test");
        test.disconnect_maxscale();
        test.tprintf("Test table dropped");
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
