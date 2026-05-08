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
 * @file pg_rwsplit_extended_query.cc
 *
 * Extended Query Protocol read/write split test for PostgreSQL MaxScale router.
 *
 * This test verifies:
 * 1. PQexecParams SELECT is routed to slave
 * 2. PQexecParams INSERT is routed to master
 * 3. PQprepare / PQexecPrepared reuse the same backend
 * 4. Extended Query inside transaction stays on master
 */

#include <maxtest/pg_testconnections.hh>
#include <iostream>

int main(int argc, char* argv[])
{
    PGTestConnections test(argc, argv);
    test.initialize();
    test.reset_timeout();

    test.tprintf("Starting PostgreSQL Extended Query Protocol read/write split test");
    test.tprintf("MaxScale: %s:%d", getenv("PG_MXS_HOST") ? getenv("PG_MXS_HOST") : "127.0.0.1", 4008);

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
    // Test 2: PQexecParams SELECT routes to slave
    // ====================================================================================
    test.tprintf("\n=== Test 2: PQexecParams SELECT routes to slave ===");
    {
        test.connect_maxscale();

        // Use Extended Query Protocol (PQexecParams equivalent)
        auto result = test.query_params_maxscale("SELECT pg_is_in_recovery()", 0, nullptr);
        test.expect(result != nullptr, "PQexecParams SELECT should succeed");

        if (result && result->next_row())
        {
            std::string is_recovery = result->get_string(0);
            test.tprintf("pg_is_in_recovery() returned: %s", is_recovery.c_str());
            test.expect(is_recovery == "t",
                        "PQexecParams SELECT should be routed to slave (expected 't', got '%s')",
                        is_recovery.c_str());
        }

        test.disconnect_maxscale();
    }

    // ====================================================================================
    // Test 3: PQexecParams INSERT routes to master
    // ====================================================================================
    test.tprintf("\n=== Test 3: PQexecParams INSERT routes to master ===");
    {
        test.connect_maxscale();

        bool create_ok = test.cmd_maxscale(
            "CREATE TABLE IF NOT EXISTS pg_ext_test (id INT PRIMARY KEY, data TEXT)");
        test.expect(create_ok, "CREATE TABLE should succeed on master");

        if (create_ok)
        {
            bool insert_ok = test.cmd_params_maxscale(
                "INSERT INTO pg_ext_test (id, data) VALUES (1, 'ext_test') "
                "ON CONFLICT (id) DO UPDATE SET data = 'ext_test'",
                0, nullptr);
            test.expect(insert_ok, "PQexecParams INSERT should succeed on master");
        }

        test.disconnect_maxscale();
    }

    // ====================================================================================
    // Test 4: Verify data is replicated to slave
    // ====================================================================================
    test.tprintf("\n=== Test 4: Verify replication to slave ===");
    {
        test.tprintf("Waiting for slaves to sync...");
        bool synced = test.sync_slaves(10);
        test.expect(synced, "Slaves should sync with master within 10 seconds");

        test.connect_slave();
        auto result = test.query_slave("SELECT data FROM pg_ext_test WHERE id = 1");
        test.expect(result != nullptr, "Should be able to query slave");

        if (result && result->next_row())
        {
            std::string data = result->get_string(0);
            test.expect(data == "ext_test",
                        "Data should be replicated to slave (expected 'ext_test', got '%s')",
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
    // Test 5: PQexecParams with parameters routes to slave
    // ====================================================================================
    test.tprintf("\n=== Test 5: PQexecParams with parameters routes to slave ===");
    {
        test.connect_maxscale();

        const char* params[] = {"42"};
        auto result = test.query_params_maxscale("SELECT $1::int AS val, pg_is_in_recovery()", 1, params);
        test.expect(result != nullptr, "Parameterized SELECT should succeed");

        if (result && result->next_row())
        {
            int val = result->get_int(0);
            std::string is_recovery = result->get_string(1);
            test.expect(val == 42, "Parameter value should be 42 (got %d)", val);
            test.expect(is_recovery == "t",
                        "Parameterized SELECT should be routed to slave (expected 't', got '%s')",
                        is_recovery.c_str());
        }

        test.disconnect_maxscale();
    }

    // ====================================================================================
    // Test 6: PQprepare + PQexecPrepared for read query
    // ====================================================================================
    test.tprintf("\n=== Test 6: PQprepare + PQexecPrepared read query routing ===");
    {
        test.connect_maxscale();

        bool prepare_ok = test.prepare_maxscale("stmt_read", "SELECT pg_is_in_recovery()", 0);
        test.expect(prepare_ok, "PQprepare should succeed");

        if (prepare_ok)
        {
            auto result = test.query_prepared_maxscale("stmt_read", 0, nullptr);
            test.expect(result != nullptr, "PQexecPrepared should succeed");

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
    // Test 7: PQprepare + PQexecPrepared with write query
    // ====================================================================================
    test.tprintf("\n=== Test 7: PQprepare + PQexecPrepared write query routing ===");
    {
        test.connect_maxscale();

        bool prepare_ok = test.prepare_maxscale("stmt_write",
                                                  "INSERT INTO pg_ext_test (id, data) VALUES (2, $1) "
                                                  "ON CONFLICT (id) DO UPDATE SET data = $1",
                                                  1);
        test.expect(prepare_ok, "PQprepare for write should succeed");

        if (prepare_ok)
        {
            const char* params[] = {"prepared_write"};
            bool exec_ok = test.cmd_prepared_maxscale("stmt_write", 1, params);
            test.expect(exec_ok, "PQexecPrepared INSERT should succeed");
        }

        test.disconnect_maxscale();

        // Verify replication
        test.sync_slaves(5);
        test.connect_slave();
        auto result = test.query_slave("SELECT data FROM pg_ext_test WHERE id = 2");
        if (result && result->next_row())
        {
            std::string data = result->get_string(0);
            test.expect(data == "prepared_write",
                        "Prepared write should be replicated (expected 'prepared_write', got '%s')",
                        data.c_str());
        }
        test.disconnect_all();
    }

    // ====================================================================================
    // Test 8: Extended Query inside transaction stays on master
    // ====================================================================================
    test.tprintf("\n=== Test 8: Extended Query inside transaction stays on master ===");
    {
        test.connect_maxscale();

        test.expect(test.cmd_maxscale("BEGIN"), "BEGIN should succeed");

        auto result = test.query_params_maxscale("SELECT pg_is_in_recovery()", 0, nullptr);
        test.expect(result != nullptr, "SELECT in transaction should work");

        if (result && result->next_row())
        {
            std::string is_recovery = result->get_string(0);
            test.tprintf("Inside transaction - pg_is_in_recovery(): %s", is_recovery.c_str());
            test.expect(is_recovery == "f",
                        "SELECT in transaction should be on master (expected 'f', got '%s')",
                        is_recovery.c_str());
        }

        test.expect(test.cmd_maxscale("COMMIT"), "COMMIT should succeed");
        test.disconnect_maxscale();
    }

    // ====================================================================================
    // Test 9: Mixed Simple and Extended Query routing
    // ====================================================================================
    test.tprintf("\n=== Test 9: Mixed Simple and Extended Query routing ===");
    {
        test.connect_maxscale();

        // Simple Query read
        auto r1 = test.query_maxscale("SELECT pg_is_in_recovery()");
        test.expect(r1 != nullptr && r1->next_row() && r1->get_string(0) == "t",
                    "Simple Query SELECT should go to slave");

        // Extended Query read
        auto r2 = test.query_params_maxscale("SELECT pg_is_in_recovery()", 0, nullptr);
        test.expect(r2 != nullptr && r2->next_row() && r2->get_string(0) == "t",
                    "Extended Query SELECT should go to slave");

        // Simple Query write
        test.expect(test.cmd_maxscale("INSERT INTO pg_ext_test (id, data) VALUES (3, 'mixed') "
                                      "ON CONFLICT (id) DO NOTHING"),
                    "Simple Query INSERT should go to master");

        // Extended Query write
        test.expect(test.cmd_params_maxscale("INSERT INTO pg_ext_test (id, data) VALUES (4, 'mixed_ext') "
                                             "ON CONFLICT (id) DO NOTHING",
                                             0, nullptr),
                    "Extended Query INSERT should go to master");

        test.disconnect_maxscale();
    }

    // ====================================================================================
    // Test 10: Multiple EXECUTEs of same prepared statement (PS cache stability)
    // ====================================================================================
    test.tprintf("\n=== Test 10: Multiple EXECUTEs of same prepared statement ===");
    {
        test.connect_maxscale();

        bool prepare_ok = test.prepare_maxscale("stmt_multi", "SELECT $1::int + $2::int AS result", 2);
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
                    test.expect(actual == expected,
                                "Iteration %d: expected %d, got %d", i, expected, actual);
                }
            }
        }

        test.disconnect_maxscale();
    }

    // ====================================================================================
    // Test 11: Cleanup
    // ====================================================================================
    test.tprintf("\n=== Test 11: Cleanup ===");
    {
        test.connect_maxscale();
        test.cmd_maxscale("DROP TABLE IF EXISTS pg_ext_test");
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
