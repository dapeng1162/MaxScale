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
 * @file pg_rwsplit_ps_cache_replay.cc
 *
 * PS Cache auto-replay regression test for PostgreSQL MaxScale router.
 *
 * This test verifies prepared statement behavior across backend changes:
 * 1. Normal prepare + execute routing (read/write)
 * 2. Multiple executes of same prepared statement
 * 3. Slave failure (block_node) + prepared read re-execution
 * 4. Master failure (block_node) + prepared write re-execution
 */

#include <maxtest/pg_testconnections.hh>
#include <chrono>
#include <iostream>
#include <thread>

int main(int argc, char* argv[])
{
    PGTestConnections test(argc, argv);
    test.initialize();
    test.reset_timeout();

    test.tprintf("Starting PostgreSQL PS Cache Replay test");
    test.tprintf("MaxScale: %s:%d",
                 getenv("PG_MXS_HOST") ? getenv("PG_MXS_HOST") : "127.0.0.1", 4008);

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
    // Test 2: PQprepare + PQexecPrepared read query routes to slave
    // ====================================================================================
    test.tprintf("\n=== Test 2: PQprepare + PQexecPrepared read query ===");
    {
        test.connect_maxscale();

        bool prepare_ok = test.prepare_maxscale("stmt_read", "SELECT pg_is_in_recovery()", 0);
        test.expect(prepare_ok, "PQprepare for read should succeed");

        if (prepare_ok)
        {
            auto result = test.query_prepared_maxscale("stmt_read", 0, nullptr);
            test.expect(result != nullptr, "PQexecPrepared SELECT should succeed");

            if (result && result->next_row())
            {
                std::string is_recovery = result->get_string(0);
                test.tprintf("PQexecPrepared returned: %s", is_recovery.c_str());
                test.expect(is_recovery == "t",
                            "Prepared SELECT should be routed to slave (expected 't', got '%s')",
                            is_recovery.c_str());
            }
        }

        test.disconnect_maxscale();
    }

    // ====================================================================================
    // Test 3: Multiple executes of same prepared statement
    // ====================================================================================
    test.tprintf("\n=== Test 3: Multiple executes of same prepared statement ===");
    {
        test.connect_maxscale();

        bool prepare_ok = test.prepare_maxscale("stmt_multi",
                                                  "SELECT $1::int + $2::int AS result, pg_is_in_recovery()",
                                                  2);
        test.expect(prepare_ok, "PQprepare for multi-execute should succeed");

        if (prepare_ok)
        {
            for (int i = 1; i <= 3; ++i)
            {
                std::string p1 = std::to_string(i);
                std::string p2 = std::to_string(i * 10);
                const char* params[] = {p1.c_str(), p2.c_str()};

                auto result = test.query_prepared_maxscale("stmt_multi", 2, params);
                test.expect(result != nullptr,
                            "PQexecPrepared iteration %d should succeed", i);

                if (result && result->next_row())
                {
                    int expected = i + i * 10;
                    int actual = result->get_int(0);
                    std::string is_recovery = result->get_string(1);
                    test.expect(actual == expected,
                                "Iteration %d: expected %d, got %d", i, expected, actual);
                    test.expect(is_recovery == "t",
                                "Iteration %d: should route to slave", i);
                }
            }
        }

        test.disconnect_maxscale();
    }

    // ====================================================================================
    // Test 4: Prepared write query routes to master
    // ====================================================================================
    test.tprintf("\n=== Test 4: PQprepare + PQexecPrepared write query ===");
    {
        test.connect_maxscale();

        bool prepare_ok = test.prepare_maxscale("stmt_write",
                                                  "CREATE TABLE IF NOT EXISTS pg_ps_test (id INT PRIMARY KEY, data TEXT)",
                                                  0);
        test.expect(prepare_ok, "PQprepare for write should succeed");

        if (prepare_ok)
        {
            bool exec_ok = test.cmd_prepared_maxscale("stmt_write", 0, nullptr);
            test.expect(exec_ok, "PQexecPrepared CREATE TABLE should succeed on master");
        }

        // Prepare INSERT
        bool insert_prepare_ok = test.prepare_maxscale("stmt_insert",
                                                         "INSERT INTO pg_ps_test (id, data) VALUES ($1, $2) "
                                                         "ON CONFLICT (id) DO UPDATE SET data = $2",
                                                         2);
        test.expect(insert_prepare_ok, "PQprepare for INSERT should succeed");

        if (insert_prepare_ok)
        {
            const char* params[] = {"1", "ps_test"};
            bool exec_ok = test.cmd_prepared_maxscale("stmt_insert", 2, params);
            test.expect(exec_ok, "PQexecPrepared INSERT should succeed on master");
        }

        test.disconnect_maxscale();

        // Verify replication
        test.sync_slaves(5);
        test.connect_slave();
        auto result = test.query_slave("SELECT data FROM pg_ps_test WHERE id = 1");
        if (result && result->next_row())
        {
            std::string data = result->get_string(0);
            test.expect(data == "ps_test",
                        "Prepared write should be replicated (expected 'ps_test', got '%s')",
                        data.c_str());
        }
        test.disconnect_all();
    }

    // ====================================================================================
    // Test 5: Slave failure (block_node) + prepared read re-execution
    // ====================================================================================
    test.tprintf("\n=== Test 5: Slave failure + prepared read re-execution ===");
    {
        test.connect_maxscale();

        // Prepare read statement in this session
        bool prepare_ok = test.prepare_maxscale("stmt_failover_read",
                                                  "SELECT pg_is_in_recovery()", 0);
        test.expect(prepare_ok, "PQprepare should succeed before block");

        if (prepare_ok)
        {
            auto result = test.query_prepared_maxscale("stmt_failover_read", 0, nullptr);
            test.expect(result != nullptr, "First EXECUTE should succeed");
            if (result && result->next_row())
            {
                test.expect(result->get_string(0) == "t",
                            "First EXECUTE should route to slave");
            }
        }

        // Debug hangup slave (server2) to trigger PS auto-replay
        test.tprintf("Hangup slave node (server2) via monitor debug command...");
        auto hangup_res = test.maxctrl("call command pgmon debug-hangup-server server2", false);
        test.expect(hangup_res.rc == 0, "debug-hangup-server command should succeed");

        // Give MaxScale a moment to process DCB hangup and state change
        std::this_thread::sleep_for(std::chrono::milliseconds(500));

        // Execute the same prepared statement again in the SAME session.
        // The old slave connection should be gone; if auto-replay works,
        // PARSE+BIND will be replayed on the new backend (master).
        auto result = test.query_prepared_maxscale("stmt_failover_read", 0, nullptr);
        if (result && result->next_row())
        {
            std::string is_recovery = result->get_string(0);
            test.tprintf("After slave hangup: pg_is_in_recovery() = %s", is_recovery.c_str());
            // After auto-replay, query should route to master (not in recovery)
            test.expect(is_recovery == "f",
                        "Auto-replay should route read to master when slave is down");
        }
        else
        {
            test.tprintf("First EXECUTE after slave hangup failed");
            test.expect(false, "EXECUTE after slave hangup should succeed via auto-replay");
        }

        // Clear maintenance so monitor can recover server2
        test.tprintf("Clearing maintenance on server2...");
        auto clear_maint = test.maxctrl("clear server server2 maintenance", false);
        test.expect(clear_maint.rc == 0, "clear server server2 maintenance should succeed");

        // Wait for monitor to recover server2
        test.tprintf("Waiting for monitor to recover server2...");
        test.wait_for_monitor(3);
        std::this_thread::sleep_for(std::chrono::milliseconds(500));

        // After recovery, the prepared statement should work again on slave
        auto result2 = test.query_prepared_maxscale("stmt_failover_read", 0, nullptr);
        test.expect(result2 != nullptr,
                    "EXECUTE after slave recovery should succeed");
        if (result2 && result2->next_row())
        {
            std::string is_recovery = result2->get_string(0);
            test.tprintf("After recovery: pg_is_in_recovery() = %s", is_recovery.c_str());
            test.expect(is_recovery == "t",
                        "After recovery, read should route to slave again");
        }

        test.disconnect_maxscale();
    }

    // ====================================================================================
    // Test 6: Master failure (block_node) + prepared write re-execution
    // ====================================================================================
    test.tprintf("\n=== Test 6: Master failure + prepared write re-execution ===");
    {
        test.connect_maxscale();

        // Prepare a write statement
        bool prepare_ok = test.prepare_maxscale("stmt_failover_write",
                                                  "INSERT INTO pg_ps_test (id, data) VALUES ($1, $2) "
                                                  "ON CONFLICT (id) DO UPDATE SET data = $2",
                                                  2);
        test.expect(prepare_ok, "PQprepare for write should succeed before block");

        if (prepare_ok)
        {
            const char* params[] = {"2", "master_test"};
            bool exec_ok = test.cmd_prepared_maxscale("stmt_failover_write", 2, params);
            test.expect(exec_ok, "First EXECUTE should succeed");
        }

        // Debug hangup master (server1) to trigger PS auto-replay
        test.tprintf("Hangup master node (server1) via monitor debug command...");
        auto hangup_res = test.maxctrl("call command pgmon debug-hangup-server server1", false);
        test.expect(hangup_res.rc == 0, "debug-hangup-server command should succeed");

        // Give MaxScale a moment to process DCB hangup and state change
        std::this_thread::sleep_for(std::chrono::milliseconds(500));

        // Try to execute prepared write after master hangup in SAME session.
        // With no master available, this should fail.
        const char* params[] = {"3", "should_fail"};
        bool exec_ok = test.cmd_prepared_maxscale("stmt_failover_write", 2, params);
        if (exec_ok)
        {
            test.tprintf("Write after master hangup succeeded (unexpected)");
            test.expect(false, "Write should fail when master is down");
        }
        else
        {
            test.tprintf("Write after master hangup failed (expected)");
        }

        // Clear maintenance so monitor can recover server1
        test.tprintf("Clearing maintenance on server1...");
        auto clear_maint1 = test.maxctrl("clear server server1 maintenance", false);
        test.expect(clear_maint1.rc == 0, "clear server server1 maintenance should succeed");

        // Wait for monitor to recover server1
        test.tprintf("Waiting for monitor to recover server1...");
        test.wait_for_monitor(3);
        std::this_thread::sleep_for(std::chrono::milliseconds(500));

        // Reconnect after session was closed due to master failure
        test.disconnect_maxscale();
        test.connect_maxscale();

        // Re-prepare the statement in the new session
        bool prepare_ok2 = test.prepare_maxscale("stmt_failover_write",
                                                   "INSERT INTO pg_ps_test (id, data) VALUES ($1, $2) "
                                                   "ON CONFLICT (id) DO UPDATE SET data = $2",
                                                   2);
        test.expect(prepare_ok2, "PQprepare after recovery should succeed");

        // Execute again after recovery
        const char* params2[] = {"4", "recovered"};
        bool exec_ok2 = test.cmd_prepared_maxscale("stmt_failover_write", 2, params2);
        test.expect(exec_ok2, "Write should succeed after master recovery");

        test.disconnect_maxscale();
    }

    // ====================================================================================
    // Test 7: Cleanup
    // ====================================================================================
    test.tprintf("\n=== Test 7: Cleanup ===");
    {
        test.connect_maxscale();
        test.cmd_maxscale("DROP TABLE IF EXISTS pg_ps_test");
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
