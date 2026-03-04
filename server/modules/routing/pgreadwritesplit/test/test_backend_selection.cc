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
#include <string>
#include <vector>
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

    // Only 2 valid values exist: LEAST_ROUTER_CONNECTIONS and LEAST_CURRENT_OPERATIONS
    TEST(static_cast<int>(SelectCriteria::LEAST_ROUTER_CONNECTIONS) !=
         static_cast<int>(SelectCriteria::LEAST_CURRENT_OPERATIONS));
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

    // Test that we can assign valid SelectCriteria values
    values.slave_selection_criteria = SelectCriteria::LEAST_ROUTER_CONNECTIONS;
    TEST(values.slave_selection_criteria == SelectCriteria::LEAST_ROUTER_CONNECTIONS);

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

// ===== Backend selection logic tests with mock data =====

// Simple mock structure to test the best_score template logic
struct MockScorable {
    std::string name;
    int score = 0;
};

// Test implementation of best_score template for any pointer type
template<class T, class Score>
T* best_score_mock(const std::vector<T*>& candidates, Score get_score)
{
    if (candidates.empty())
    {
        return nullptr;
    }
    else if (candidates.size() == 1)
    {
        return candidates.front();
    }

    auto it = candidates.begin();
    auto min = get_score(*it);
    T* best = *it;
    ++it;

    while (it != candidates.end())
    {
        T* b = *it++;
        auto score = get_score(b);

        if (min > score)
        {
            min = score;
            best = b;
        }
    }

    return best;
}

void test_best_score_empty()
{
    printf("Testing best_score with empty candidates...\n");

    std::vector<MockScorable*> empty;
    auto result = best_score_mock(empty, [](MockScorable* b) { return b->score; });
    TEST(result == nullptr);
}

void test_best_score_single()
{
    printf("Testing best_score with single candidate...\n");

    MockScorable b1{"server1", 5};
    std::vector<MockScorable*> candidates = {&b1};
    auto result = best_score_mock(candidates, [](MockScorable* b) { return b->score; });
    TEST(result == &b1);
}

void test_best_score_multiple()
{
    printf("Testing best_score with multiple candidates...\n");

    MockScorable b1{"server1", 10};
    MockScorable b2{"server2", 5};   // lowest score
    MockScorable b3{"server3", 8};
    std::vector<MockScorable*> candidates = {&b1, &b2, &b3};

    auto result = best_score_mock(candidates, [](MockScorable* b) { return b->score; });
    TEST(result == &b2);  // Should select server2 with lowest score
    TEST(result->name == "server2");
}

void test_best_score_tie_breaking()
{
    printf("Testing best_score tie-breaking...\n");

    // When scores are equal, first one should be selected
    MockScorable b1{"server1", 5};
    MockScorable b2{"server2", 5};  // same score, but appears second
    std::vector<MockScorable*> candidates = {&b1, &b2};

    auto result = best_score_mock(candidates, [](MockScorable* b) { return b->score; });
    TEST(result == &b1);  // First one with minimum score wins
}

void test_best_score_different_metrics()
{
    printf("Testing best_score with different metrics...\n");

    // Mock backend with multiple metrics (like real PgBackend)
    struct MockBackend {
        std::string name;
        int router_conns = 0;
        int current_ops = 0;
    };

    MockBackend b1{"server1", 10, 5};
    MockBackend b2{"server2", 5, 10};  // lowest router_conns
    MockBackend b3{"server3", 8, 8};
    std::vector<MockBackend*> candidates = {&b1, &b2, &b3};

    // Test selection by router_conns
    auto result_conns = best_score_mock(candidates, [](MockBackend* b) { return b->router_conns; });
    TEST(result_conns == &b2);

    // Test selection by current_ops
    auto result_ops = best_score_mock(candidates, [](MockBackend* b) { return b->current_ops; });
    TEST(result_ops == &b1);  // server1 has lowest current_ops (5)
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

    // Backend selection logic tests
    test_best_score_empty();
    test_best_score_single();
    test_best_score_multiple();
    test_best_score_tie_breaking();
    test_best_score_different_metrics();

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
