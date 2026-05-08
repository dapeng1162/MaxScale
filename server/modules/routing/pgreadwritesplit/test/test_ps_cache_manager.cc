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
#include "../pgrwsplit_ps_cache_manager.hh"

#undef MXB_MODULE_NAME
#include "postgresprotocol.hh"
#undef MXB_MODULE_NAME
#define MXB_MODULE_NAME "pgreadwritesplit"

#include <maxbase/log.hh>
#include <cstdio>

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

#define TEST(t) test(t, #t)

// Fake backend pointers for testing (never dereferenced)
PgBackend* backend_a = reinterpret_cast<PgBackend*>(0x1);
PgBackend* backend_b = reinterpret_cast<PgBackend*>(0x2);

// ===== Cache CRUD tests =====

void test_cache_parse_and_find()
{
    printf("Testing cache_parse and find_ps...\n");

    PsCacheManager mgr;

    // Initially empty
    TEST(mgr.find_ps("stmt1") == nullptr);

    // Cache a PARSE packet
    const uint8_t data[] = {'P', 0, 0, 0, 5, 't', 'e', 's', 't'};
    GWBUF packet(data, sizeof(data));
    mgr.cache_parse("stmt1", packet, 0x1234, TARGET_SLAVE);

    auto* entry = mgr.find_ps("stmt1");
    TEST(entry != nullptr);
    TEST(entry->query_type == 0x1234);
    TEST(entry->target == TARGET_SLAVE);
    TEST(entry->parse_packet.length() == sizeof(data));

    // Empty name should not be cached
    mgr.cache_parse("", packet, 0, TARGET_MASTER);
    TEST(mgr.find_ps("") == nullptr);
}

void test_cache_bind_and_find_portal()
{
    printf("Testing cache_bind and find_portal...\n");

    PsCacheManager mgr;

    TEST(mgr.find_portal("portal1") == nullptr);

    const uint8_t data[] = {'B', 0, 0, 0, 4, 'b', 'i', 'n', 'd'};
    GWBUF packet(data, sizeof(data));
    mgr.cache_bind("portal1", "stmt1", packet);

    auto* entry = mgr.find_portal("portal1");
    TEST(entry != nullptr);
    TEST(entry->stmt_name == "stmt1");
    TEST(entry->bind_packet.length() == sizeof(data));

    // Empty portal name should not be cached
    mgr.cache_bind("", "stmt1", packet);
    TEST(mgr.find_portal("") == nullptr);
}

void test_remove_stmt_cascades_portals()
{
    printf("Testing remove_stmt cascades to portals...\n");

    PsCacheManager mgr;

    const uint8_t data[] = {'X'};
    GWBUF packet(data, sizeof(data));

    mgr.cache_parse("stmt1", packet, 0, TARGET_MASTER);
    mgr.cache_bind("portal1", "stmt1", packet);
    mgr.cache_bind("portal2", "stmt1", packet);
    mgr.cache_bind("portal3", "stmt2", packet);

    TEST(mgr.find_ps("stmt1") != nullptr);
    TEST(mgr.find_portal("portal1") != nullptr);
    TEST(mgr.find_portal("portal2") != nullptr);
    TEST(mgr.find_portal("portal3") != nullptr);

    mgr.remove_stmt("stmt1");

    TEST(mgr.find_ps("stmt1") == nullptr);
    TEST(mgr.find_portal("portal1") == nullptr);
    TEST(mgr.find_portal("portal2") == nullptr);
    TEST(mgr.find_portal("portal3") != nullptr);  // belongs to stmt2
}

void test_remove_portal()
{
    printf("Testing remove_portal...\n");

    PsCacheManager mgr;

    const uint8_t data[] = {'X'};
    GWBUF packet(data, sizeof(data));
    mgr.cache_bind("portal1", "stmt1", packet);

    TEST(mgr.find_portal("portal1") != nullptr);
    mgr.remove_portal("portal1");
    TEST(mgr.find_portal("portal1") == nullptr);
}

void test_clear()
{
    printf("Testing clear...\n");

    PsCacheManager mgr;

    const uint8_t data[] = {'X'};
    GWBUF packet(data, sizeof(data));
    mgr.cache_parse("stmt1", packet, 0, TARGET_MASTER);
    mgr.cache_bind("portal1", "stmt1", packet);

    TEST(mgr.find_ps("stmt1") != nullptr);
    TEST(mgr.find_portal("portal1") != nullptr);

    mgr.clear();

    TEST(mgr.find_ps("stmt1") == nullptr);
    TEST(mgr.find_portal("portal1") == nullptr);
}

// ===== Replay state tests =====

void test_replay_state_with_fake_backend()
{
    printf("Testing replay state tracking with fake backend keys...\n");

    PsCacheManager mgr;

    // Track replay for backend_a
    mgr.track_replay(backend_a, 2, 1);
    // Track replay for backend_b
    mgr.track_replay(backend_b, 1, 3);

    // Suppress ParseComplete for backend_a (2 pending)
    TEST(mgr.suppress_response(backend_a, pg::PARSE_COMPLETE) == true);
    TEST(mgr.suppress_response(backend_a, pg::PARSE_COMPLETE) == true);
    // No more pending parse completes
    TEST(mgr.suppress_response(backend_a, pg::PARSE_COMPLETE) == false);

    // Suppress BindComplete for backend_a (1 pending)
    TEST(mgr.suppress_response(backend_a, pg::BIND_COMPLETE) == true);
    // After all suppressed, state should be cleared
    TEST(mgr.suppress_response(backend_a, pg::BIND_COMPLETE) == false);

    // Backend_b should still have pending state
    TEST(mgr.suppress_response(backend_b, pg::PARSE_COMPLETE) == true);
    TEST(mgr.suppress_response(backend_b, pg::BIND_COMPLETE) == true);
    TEST(mgr.suppress_response(backend_b, pg::BIND_COMPLETE) == true);
    TEST(mgr.suppress_response(backend_b, pg::BIND_COMPLETE) == true);
    // All cleared
    TEST(mgr.suppress_response(backend_b, pg::BIND_COMPLETE) == false);
}

void test_replay_state_error_response()
{
    printf("Testing replay state on ERROR_RESPONSE...\n");

    PsCacheManager mgr;

    mgr.track_replay(backend_a, 2, 1);

    // ERROR_RESPONSE should clear state without suppressing
    TEST(mgr.suppress_response(backend_a, pg::ERROR_RESPONSE) == false);
    // State cleared, subsequent suppressions fail
    TEST(mgr.suppress_response(backend_a, pg::PARSE_COMPLETE) == false);
}

void test_replay_state_nullptr_safety()
{
    printf("Testing replay state nullptr safety...\n");

    PsCacheManager mgr;

    // Should not crash
    mgr.track_replay(nullptr, 1, 1);
    TEST(mgr.suppress_response(nullptr, pg::PARSE_COMPLETE) == false);
    mgr.clear_replay_state(nullptr);
}

void test_clear_replay_state()
{
    printf("Testing clear_replay_state...\n");

    PsCacheManager mgr;

    mgr.track_replay(backend_a, 1, 1);
    mgr.track_replay(backend_b, 2, 2);

    mgr.clear_replay_state(backend_a);

    TEST(mgr.suppress_response(backend_a, pg::PARSE_COMPLETE) == false);
    TEST(mgr.suppress_response(backend_b, pg::PARSE_COMPLETE) == true);
}

void test_clear_clears_replay_state()
{
    printf("Testing clear() clears replay state...\n");

    PsCacheManager mgr;

    mgr.track_replay(backend_a, 1, 1);
    mgr.clear();

    TEST(mgr.suppress_response(backend_a, pg::PARSE_COMPLETE) == false);
}

} // namespace

int main(int argc, char* argv[])
{
    test_cache_parse_and_find();
    test_cache_bind_and_find_portal();
    test_remove_stmt_cascades_portals();
    test_remove_portal();
    test_clear();
    test_replay_state_with_fake_backend();
    test_replay_state_error_response();
    test_replay_state_nullptr_safety();
    test_clear_replay_state();
    test_clear_clears_replay_state();

    if (fails > 0)
    {
        printf("\n%d test(s) FAILED\n", fails);
        return 1;
    }

    printf("\nAll tests PASSED\n");
    return 0;
}
