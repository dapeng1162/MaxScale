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
 * @file pg_rwsplit_copy.cc
 *
 * PostgreSQL COPY sub-protocol test for pgreadwritesplit router.
 *
 * This test verifies:
 * 1. Copy-In (COPY FROM STDIN) works through MaxScale
 * 2. Copy-Out (COPY TO STDOUT) works through MaxScale
 * 3. After COPY completes, normal read/write splitting resumes
 */

#include <maxtest/pg_testconnections.hh>
#include <iostream>

int main(int argc, char* argv[])
{
    PGTestConnections test(argc, argv);
    test.initialize();
    test.reset_timeout();

    test.tprintf("Starting PostgreSQL COPY sub-protocol test");
    test.tprintf("MaxScale: %s:%d",
                 getenv("PG_MXS_HOST") ? getenv("PG_MXS_HOST") : "127.0.0.1", 4008);

    // ====================================================================================
    // Setup: Create test table
    // ====================================================================================
    test.tprintf("\n=== Setup: Creating test table ===");
    {
        test.connect_maxscale();
        bool ok = test.cmd_maxscale(
            "CREATE TABLE IF NOT EXISTS pg_rwsplit_copy_test ("
            "id INT PRIMARY KEY, data TEXT)");
        test.expect(ok, "CREATE TABLE should succeed");
        if (!ok)
        {
            test.tprintf("CREATE TABLE failed, aborting test");
            test.disconnect_maxscale();
            return test.global_result;
        }

        // Clean up any existing data
        test.cmd_maxscale("TRUNCATE TABLE pg_rwsplit_copy_test");
        test.disconnect_maxscale();
    }

    // ====================================================================================
    // Test 1: Copy-In (COPY FROM STDIN)
    // ====================================================================================
    test.tprintf("\n=== Test 1: Copy-In (COPY FROM STDIN) ===");
    {
        test.connect_maxscale();

        bool ok = test.start_copy_maxscale("COPY pg_rwsplit_copy_test FROM STDIN");
        test.expect(ok, "COPY FROM STDIN should initiate successfully");

        if (ok)
        {
            ok = test.put_copy_data_maxscale("1\thello\n");
            test.expect(ok, "put_copy_data 1 should succeed");
        }

        if (ok)
        {
            ok = test.put_copy_data_maxscale("2\tworld\n");
            test.expect(ok, "put_copy_data 2 should succeed");
        }

        if (ok)
        {
            ok = test.put_copy_data_maxscale("3\ttest\n");
            test.expect(ok, "put_copy_data 3 should succeed");
        }

        if (ok)
        {
            ok = test.put_copy_end_maxscale();
            test.expect(ok, "put_copy_end should succeed");
        }

        if (ok)
        {
            ok = test.finish_copy_maxscale();
            test.expect(ok, "finish_copy should succeed after COPY FROM");
        }

        // Verify data was inserted
        if (ok)
        {
            auto result = test.query_maxscale("SELECT COUNT(*) FROM pg_rwsplit_copy_test");
            test.expect(result != nullptr, "SELECT COUNT(*) should succeed");
            if (result && result->next_row())
            {
                int64_t count = result->get_int(0);
                test.expect(count == 3,
                            "Expected 3 rows after COPY FROM, got %ld", count);
                test.tprintf("COPY FROM inserted %ld rows", count);
            }
        }

        test.disconnect_maxscale();
    }

    // ====================================================================================
    // Test 2: Copy-Out (COPY TO STDOUT)
    // ====================================================================================
    test.tprintf("\n=== Test 2: Copy-Out (COPY TO STDOUT) ===");
    {
        test.connect_maxscale();

        bool ok = test.start_copy_maxscale("COPY pg_rwsplit_copy_test TO STDOUT");
        test.expect(ok, "COPY TO STDOUT should initiate successfully");

        std::vector<std::string> rows;
        if (ok)
        {
            bool is_error = false;
            while (true)
            {
                std::string data = test.get_copy_data_maxscale(is_error);
                if (is_error)
                {
                    test.expect(false, "get_copy_data failed: %s",
                                test.pg_cluster->master()->error());
                    ok = false;
                    break;
                }
                if (data.empty())
                {
                    break;  // End of copy
                }
                rows.push_back(data);
            }
        }

        if (ok)
        {
            ok = test.finish_copy_maxscale();
            test.expect(ok, "finish_copy should succeed after COPY TO");
        }

        if (ok)
        {
            test.expect(rows.size() == 3,
                        "Expected 3 rows from COPY TO, got %zu", rows.size());
            test.tprintf("COPY TO returned %zu row(s)", rows.size());
            for (const auto& row : rows)
            {
                test.tprintf("  row: %s", row.c_str());
            }
        }

        test.disconnect_maxscale();
    }

    // ====================================================================================
    // Test 3: Read routing after COPY still works
    // ====================================================================================
    test.tprintf("\n=== Test 3: Read routing after COPY ===");
    {
        test.connect_maxscale();

        auto result = test.query_maxscale("SELECT pg_is_in_recovery()");
        test.expect(result != nullptr, "Read query after COPY should succeed");

        if (result && result->next_row())
        {
            std::string is_recovery = result->get_string(0);
            test.tprintf("pg_is_in_recovery() returned: %s", is_recovery.c_str());

            // With master_accept_read=false, reads should go to slave
            test.expect(is_recovery == "t",
                        "Read after COPY should be routed to slave (got '%s')",
                        is_recovery.c_str());
        }

        test.disconnect_maxscale();
    }

    // ====================================================================================
    // Cleanup
    // ====================================================================================
    test.tprintf("\n=== Cleanup ===");
    {
        test.connect_maxscale();
        test.cmd_maxscale("DROP TABLE IF EXISTS pg_rwsplit_copy_test");
        test.disconnect_maxscale();
    }

    test.tprintf("\n=== Test complete ===");
    return test.global_result;
}
