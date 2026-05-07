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

// Include pgreadwritesplit first to set MXB_MODULE_NAME
#include "../pgreadwritesplit.hh"
#include "../pgrwsplit_explain.hh"
#include "../pgrwsplit_utils.hh"
#include "../pgtrxtracker.hh"

#include <maxbase/log.hh>
#include <maxscale/buffer.hh>
#include <cstdio>
#include <cstring>

// Include postgres protocol definitions for pg:: namespace
#pragma push_macro("MXB_MODULE_NAME")
#undef MXB_MODULE_NAME
#include "postgresprotocol.hh"
#pragma pop_macro("MXB_MODULE_NAME")

using namespace pgrwsplit;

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

#define TEST(t, ...) test(t, ##__VA_ARGS__)

// Helper to find the ReadyForQuery status byte in a PostgreSQL response buffer.
// PostgreSQL message format: 1-byte type, 4-byte length (incl. self), payload.
// Returns true if found, and writes the status byte to *status_out.
bool find_ready_for_query_status(const GWBUF& buf, char* status_out)
{
    const uint8_t* data = buf.data();
    size_t len = buf.length();
    size_t offset = 0;

    while (offset + 5 <= len)
    {
        char msg_type = static_cast<char>(data[offset]);
        uint32_t msg_len = pg::get_uint32(data + offset + 1);

        if (msg_type == pg::READY_FOR_QUERY && msg_len == 5 && offset + 5 <= len)
        {
            *status_out = static_cast<char>(data[offset + 5]);
            return true;
        }

        size_t total_msg_size = 1 + msg_len;
        if (total_msg_size < 5 || offset + total_msg_size > len)
        {
            break; // malformed or overflow
        }
        offset += total_msg_size;
    }

    return false;
}

// ===== create_explain_last_route_response tests =====

void test_explain_response_idle()
{
    printf("Testing explain response ReadyForQuery (idle)...\n");

    PgTrxTracker tracker;
    GWBUF buf = create_explain_last_route_response(tracker, "{}");

    char status = 0;
    TEST(find_ready_for_query_status(buf, &status), "Should find ReadyForQuery in explain response");
    TEST(status == 'I', "ReadyForQuery status should be 'I' when idle");
}

void test_explain_response_in_transaction()
{
    printf("Testing explain response ReadyForQuery (in transaction)...\n");

    PgTrxTracker tracker;
    tracker.begin_transaction(false);
    GWBUF buf = create_explain_last_route_response(tracker, "{}");

    char status = 0;
    TEST(find_ready_for_query_status(buf, &status), "Should find ReadyForQuery in explain response");
    TEST(status == 'T', "ReadyForQuery status should be 'T' when in transaction");
}

void test_explain_response_failed()
{
    printf("Testing explain response ReadyForQuery (failed transaction)...\n");

    PgTrxTracker tracker;
    tracker.begin_transaction(false);
    tracker.update_from_ready_for_query('E');
    GWBUF buf = create_explain_last_route_response(tracker, "{}");

    char status = 0;
    TEST(find_ready_for_query_status(buf, &status), "Should find ReadyForQuery in explain response");
    TEST(status == 'E', "ReadyForQuery status should be 'E' when transaction failed");
}

// ===== create_set_command_response tests =====

void test_set_response_idle()
{
    printf("Testing SET command response ReadyForQuery (idle)...\n");

    GWBUF buf = create_set_command_response("SET", 'I');

    char status = 0;
    TEST(find_ready_for_query_status(buf, &status), "Should find ReadyForQuery in SET response");
    TEST(status == 'I', "ReadyForQuery status should be 'I' when idle");
}

void test_set_response_in_transaction()
{
    printf("Testing SET command response ReadyForQuery (in transaction)...\n");

    GWBUF buf = create_set_command_response("SET", 'T');

    char status = 0;
    TEST(find_ready_for_query_status(buf, &status), "Should find ReadyForQuery in SET response");
    TEST(status == 'T', "ReadyForQuery status should be 'T' when in transaction");
}

void test_set_response_failed()
{
    printf("Testing SET command response ReadyForQuery (failed transaction)...\n");

    GWBUF buf = create_set_command_response("SET", 'E');

    char status = 0;
    TEST(find_ready_for_query_status(buf, &status), "Should find ReadyForQuery in SET response");
    TEST(status == 'E', "ReadyForQuery status should be 'E' when transaction failed");
}

} // namespace

int main(int argc, char** argv)
{
    mxb::Log log;

    printf("=== Synthetic Response Unit Tests ===\n\n");

    test_explain_response_idle();
    test_explain_response_in_transaction();
    test_explain_response_failed();

    test_set_response_idle();
    test_set_response_in_transaction();
    test_set_response_failed();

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
