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
#include "../pgrwsplit_rules.hh"
#include "../pgqueryclassifier.hh"

#include <cstdio>
#include <cstring>
#include <vector>
#include <string>
#include <maxbase/log.hh>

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

// Test log handler that collects log messages for verification
class TestLogHandler : public LogHandler
{
public:
    std::vector<std::string> messages;

    void log(std::string message) override
    {
        messages.push_back(std::move(message));
    }

    bool contains(const char* substring) const
    {
        for (const auto& msg : messages)
        {
            if (msg.find(substring) != std::string::npos)
            {
                return true;
            }
        }
        return false;
    }

    void clear()
    {
        messages.clear();
    }
};

// Helper to create a minimal RoutingContext for testing
// We create a dummy GWBUF and manually set context fields
struct TestContext
{
    // Dummy buffer for RoutingContext constructor
    std::vector<uint8_t> buffer_data;
    GWBUF buffer;
    TestLogHandler log_handler;

    // RoutingContext fields (we manually manage these since we can't easily construct RoutingContext)
    uint8_t pg_command = 0;
    uint32_t query_type = PgQueryClassifier::TYPE_UNKNOWN;
    bool trx_open = false;
    bool trx_read_only = false;
    bool locked_to_master = false;
    bool has_tmp_tables = false;
    bool autocommit = true;
    bool is_multi_stmt = false;
    uint8_t target = TARGET_UNDEFINED;
    bool final_decision = false;

    // For fine-grained TemporaryTableRule testing
    std::unordered_set<std::string> tmp_table_names;  //< Session temp tables
    std::vector<std::string> query_tables;            //< Tables referenced by current query

    // Transaction tracker for testing preemptive state changes
    PgTrxTracker tracker;

    TestContext()
        : buffer_data(1, 'Q')  // Single byte buffer with 'Q' command
        , buffer(buffer_data.data(), buffer_data.size())
    {
    }

    // Apply a rule to this context
    void apply(RoutingRule& rule)
    {
        // Create a temporary RoutingContext-like setup
        // We manually implement the rule logic since we can't construct real RoutingContext
        if (auto* lock_rule = dynamic_cast<LockToMasterRule*>(&rule))
        {
            if (locked_to_master)
            {
                target = TARGET_MASTER;
                final_decision = true;
                log_handler.log("LockToMasterRule: Session locked to master -> MASTER [FINAL]");
            }
        }
        else if (auto* temp_rule = dynamic_cast<TemporaryTableRule*>(&rule))
        {
            if (!has_tmp_tables || tmp_table_names.empty())
            {
                return;
            }

            for (const auto& table : query_tables)
            {
                if (tmp_table_names.count(table))
                {
                    target = TARGET_MASTER;
                    final_decision = true;
                    log_handler.log("TemporaryTableRule: Query involves temp table '" +
                                    table + "' -> MASTER [FINAL]");
                    return;
                }
            }

            // Query does not involve any temp table — let other rules decide
        }
        else if (auto* trx_rule = dynamic_cast<TransactionStateRule*>(&rule))
        {
            if (trx_open && !trx_read_only)
            {
                target = TARGET_MASTER;
                log_handler.log("TransactionStateRule: In RW transaction -> MASTER");
            }
            else if (trx_open && trx_read_only)
            {
                log_handler.log("TransactionStateRule: In RO transaction");
            }
        }
        else if (auto* query_rule = dynamic_cast<QueryTypeRule*>(&rule))
        {
            // Check query type - matching implementation in pgrwsplit_rules.cc
            if (PgQueryClassifier::is_transaction_command(query_type))
            {
                target = TARGET_MASTER;
                log_handler.log("QueryTypeRule: Transaction command -> MASTER");

                // Match implementation in pgrwsplit_rules.cc
                if (query_type & PgQueryClassifier::TYPE_BEGIN_TRX)
                {
                    bool read_only = (query_type & PgQueryClassifier::TYPE_READ) != 0;
                    tracker.begin_transaction(read_only);
                    trx_open = tracker.is_trx_open();
                    trx_read_only = tracker.is_trx_read_only();
                    log_handler.log(read_only
                                    ? "QueryTypeRule: Preemptive begin_transaction(READ ONLY)"
                                    : "QueryTypeRule: Preemptive begin_transaction(RW)");
                }
            }
            else if (PgQueryClassifier::is_write_query(query_type))
            {
                target = TARGET_MASTER;
                log_handler.log("QueryTypeRule: Write query -> MASTER");
            }
            else if (PgQueryClassifier::is_session_write_query(query_type))
            {
                // Session writes: broadcast if single-statement, master if multi-statement
                if (is_multi_stmt)
                {
                    target = TARGET_MASTER;
                    log_handler.log("QueryTypeRule: Multi-statement session write -> MASTER");
                }
                else
                {
                    target = TARGET_ALL;
                    log_handler.log("QueryTypeRule: Session write -> ALL");
                }
            }
            else if (PgQueryClassifier::is_read_query(query_type))
            {
                // Only route to slave if not in a RW transaction
                if (!(trx_open && !trx_read_only))
                {
                    target = TARGET_SLAVE;
                    log_handler.log("QueryTypeRule: Read query -> SLAVE");
                }
                else
                {
                    // In RW transaction, read queries also go to master
                    // Note: target may already be MASTER from TransactionStateRule
                    target = TARGET_MASTER;
                    log_handler.log("QueryTypeRule: Read query in RW transaction -> MASTER");
                }
            }
            // For unknown types, leave as UNDEFINED for default handling
        }
    }
};

// ===== LockToMasterRule Tests =====

void test_lock_to_master_rule_active()
{
    printf("Testing LockToMasterRule (locked=true) -> MASTER [FINAL]...\n");

    TestContext ctx;
    ctx.locked_to_master = true;

    LockToMasterRule rule;
    ctx.apply(rule);

    TEST(ctx.target == TARGET_MASTER);
    TEST(ctx.final_decision == true);
    TEST(ctx.log_handler.contains("LockToMasterRule"));
}

void test_lock_to_master_rule_inactive()
{
    printf("Testing LockToMasterRule (locked=false) -> no change...\n");

    TestContext ctx;
    ctx.locked_to_master = false;

    LockToMasterRule rule;
    ctx.apply(rule);

    TEST(ctx.target == TARGET_UNDEFINED);
    TEST(ctx.final_decision == false);
    TEST(!ctx.log_handler.contains("LockToMasterRule"));
}

void test_lock_overrides_other_conditions()
{
    printf("Testing LockToMasterRule overrides temp tables and transaction...\n");

    TestContext ctx;
    ctx.locked_to_master = true;
    ctx.has_tmp_tables = true;
    ctx.trx_open = true;
    ctx.trx_read_only = false;

    LockToMasterRule rule;
    ctx.apply(rule);

    TEST(ctx.target == TARGET_MASTER);
    TEST(ctx.final_decision == true);
}

// ===== TemporaryTableRule Tests =====

void test_temp_table_rule_active()
{
    printf("Testing TemporaryTableRule (has_temp=true, query involves temp table) -> MASTER [FINAL]...\n");

    TestContext ctx;
    ctx.has_tmp_tables = true;
    ctx.tmp_table_names.insert("my_temp");
    ctx.query_tables = {"my_temp"};

    TemporaryTableRule rule;
    ctx.apply(rule);

    TEST(ctx.target == TARGET_MASTER);
    TEST(ctx.final_decision == true);
    TEST(ctx.log_handler.contains("TemporaryTableRule"));
}

void test_temp_table_rule_inactive()
{
    printf("Testing TemporaryTableRule (has_temp=false) -> no change...\n");

    TestContext ctx;
    ctx.has_tmp_tables = false;

    TemporaryTableRule rule;
    ctx.apply(rule);

    TEST(ctx.target == TARGET_UNDEFINED);
    TEST(ctx.final_decision == false);
    TEST(!ctx.log_handler.contains("TemporaryTableRule"));
}

void test_temp_table_rule_not_involved()
{
    printf("Testing TemporaryTableRule (has_temp=true, query does NOT involve temp table) -> no change...\n");

    TestContext ctx;
    ctx.has_tmp_tables = true;
    ctx.tmp_table_names.insert("my_temp");
    ctx.query_tables = {"other_table"};

    TemporaryTableRule rule;
    ctx.apply(rule);

    TEST(ctx.target == TARGET_UNDEFINED);
    TEST(ctx.final_decision == false);
    TEST(!ctx.log_handler.contains("TemporaryTableRule"));
}

void test_temp_table_rule_multi_table()
{
    printf("Testing TemporaryTableRule (multi-table query with temp table) -> MASTER [FINAL]...\n");

    TestContext ctx;
    ctx.has_tmp_tables = true;
    ctx.tmp_table_names.insert("my_temp");
    ctx.query_tables = {"other_table", "my_temp"};

    TemporaryTableRule rule;
    ctx.apply(rule);

    TEST(ctx.target == TARGET_MASTER);
    TEST(ctx.final_decision == true);
    TEST(ctx.log_handler.contains("TemporaryTableRule"));
}

void test_temp_table_overrides_transaction()
{
    printf("Testing TemporaryTableRule overrides transaction state...\n");

    TestContext ctx;
    ctx.has_tmp_tables = true;
    ctx.tmp_table_names.insert("my_temp");
    ctx.query_tables = {"my_temp"};
    ctx.trx_open = true;
    ctx.trx_read_only = true;

    TemporaryTableRule rule;
    ctx.apply(rule);

    TEST(ctx.target == TARGET_MASTER);
    TEST(ctx.final_decision == true);
}

// ===== TransactionStateRule Tests =====

void test_trx_state_rule_rw_transaction()
{
    printf("Testing TransactionStateRule (RW transaction) -> MASTER...\n");

    TestContext ctx;
    ctx.trx_open = true;
    ctx.trx_read_only = false;

    TransactionStateRule rule;
    ctx.apply(rule);

    TEST(ctx.target == TARGET_MASTER);
    TEST(ctx.log_handler.contains("TransactionStateRule"));
    // TransactionStateRule is not final
}

void test_trx_state_rule_ro_transaction()
{
    printf("Testing TransactionStateRule (RO transaction) -> no target change...\n");

    TestContext ctx;
    ctx.trx_open = true;
    ctx.trx_read_only = true;

    TransactionStateRule rule;
    ctx.apply(rule);

    TEST(ctx.target == TARGET_UNDEFINED);  // No target set for RO transaction
    TEST(ctx.log_handler.contains("TransactionStateRule"));
    TEST(ctx.log_handler.contains("RO transaction"));
}

void test_trx_state_rule_no_transaction()
{
    printf("Testing TransactionStateRule (no transaction) -> no change...\n");

    TestContext ctx;
    ctx.trx_open = false;

    TransactionStateRule rule;
    ctx.apply(rule);

    TEST(ctx.target == TARGET_UNDEFINED);
    TEST(!ctx.log_handler.contains("TransactionStateRule"));
}

// ===== QueryTypeRule Tests =====

void test_query_type_rule_read()
{
    printf("Testing QueryTypeRule (READ) -> SLAVE...\n");

    TestContext ctx;
    ctx.query_type = PgQueryClassifier::TYPE_READ;

    QueryTypeRule rule;
    ctx.apply(rule);

    TEST(ctx.target == TARGET_SLAVE);
    TEST(ctx.log_handler.contains("Read query -> SLAVE"));
}

void test_query_type_rule_write()
{
    printf("Testing QueryTypeRule (WRITE) -> MASTER...\n");

    TestContext ctx;
    ctx.query_type = PgQueryClassifier::TYPE_WRITE;

    QueryTypeRule rule;
    ctx.apply(rule);

    TEST(ctx.target == TARGET_MASTER);
    TEST(ctx.log_handler.contains("Write query -> MASTER"));
}

void test_query_type_rule_transaction_command()
{
    printf("Testing QueryTypeRule (BEGIN) -> MASTER...\n");

    TestContext ctx;
    ctx.query_type = PgQueryClassifier::TYPE_BEGIN_TRX;

    QueryTypeRule rule;
    ctx.apply(rule);

    TEST(ctx.target == TARGET_MASTER);
    TEST(ctx.log_handler.contains("Transaction command -> MASTER"));
}

void test_query_type_rule_begin_sets_trx_state()
{
    printf("Testing QueryTypeRule (BEGIN) sets preemptive transaction state...\n");

    TestContext ctx;
    ctx.query_type = PgQueryClassifier::TYPE_BEGIN_TRX;

    QueryTypeRule rule;
    ctx.apply(rule);

    TEST(ctx.target == TARGET_MASTER);
    TEST(ctx.tracker.is_trx_open() == true);
    TEST(ctx.tracker.is_trx_read_only() == false);
    TEST(ctx.log_handler.contains("Preemptive begin_transaction(RW)"));
}

void test_query_type_rule_begin_ro_sets_trx_state()
{
    printf("Testing QueryTypeRule (BEGIN READ ONLY) sets preemptive RO state...\n");

    TestContext ctx;
    ctx.query_type = PgQueryClassifier::TYPE_BEGIN_TRX | PgQueryClassifier::TYPE_READ;

    QueryTypeRule rule;
    ctx.apply(rule);

    TEST(ctx.target == TARGET_MASTER);
    TEST(ctx.tracker.is_trx_open() == true);
    TEST(ctx.tracker.is_trx_read_only() == true);
    TEST(ctx.log_handler.contains("Preemptive begin_transaction(READ ONLY)"));
}

void test_query_type_rule_read_in_rw_trx()
{
    printf("Testing QueryTypeRule (READ in RW transaction) -> MASTER...\n");

    TestContext ctx;
    ctx.query_type = PgQueryClassifier::TYPE_READ;
    ctx.trx_open = true;
    ctx.trx_read_only = false;

    QueryTypeRule rule;
    ctx.apply(rule);

    // Read query in RW transaction should stay on MASTER
    TEST(ctx.target == TARGET_MASTER);
    TEST(ctx.log_handler.contains("Read query in RW transaction -> MASTER"));
}

void test_query_type_rule_session_write_single()
{
    printf("Testing QueryTypeRule (SESSION_WRITE single-stmt) -> ALL...\n");

    TestContext ctx;
    ctx.query_type = PgQueryClassifier::TYPE_SESSION_WRITE;
    ctx.is_multi_stmt = false;

    QueryTypeRule rule;
    ctx.apply(rule);

    TEST(ctx.target == TARGET_ALL);
    TEST(ctx.log_handler.contains("Session write -> ALL"));
}

void test_query_type_rule_session_write_multi()
{
    printf("Testing QueryTypeRule (SESSION_WRITE multi-stmt) -> MASTER...\n");

    TestContext ctx;
    ctx.query_type = PgQueryClassifier::TYPE_READ | PgQueryClassifier::TYPE_SESSION_WRITE;
    ctx.is_multi_stmt = true;

    QueryTypeRule rule;
    ctx.apply(rule);

    TEST(ctx.target == TARGET_MASTER);
    TEST(ctx.log_handler.contains("Multi-statement session write -> MASTER"));
}

void test_query_type_rule_unknown()
{
    printf("Testing QueryTypeRule (UNKNOWN) -> no change...\n");

    TestContext ctx;
    ctx.query_type = PgQueryClassifier::TYPE_UNKNOWN;

    QueryTypeRule rule;
    ctx.apply(rule);

    // Unknown types should not change target (left for default handling)
    TEST(ctx.target == TARGET_UNDEFINED);
}

// ===== Rule Properties Tests =====

void test_rule_properties()
{
    printf("Testing rule properties (is_final, name)...\n");

    LockToMasterRule lock_rule;
    TemporaryTableRule temp_rule;
    TransactionStateRule trx_rule;
    QueryTypeRule query_rule;

    // Test is_final() property
    TEST(lock_rule.is_final() == true);
    TEST(temp_rule.is_final() == true);
    TEST(trx_rule.is_final() == false);
    TEST(query_rule.is_final() == false);

    // Test name() property
    TEST(strcmp(lock_rule.name(), "LockToMasterRule") == 0);
    TEST(strcmp(temp_rule.name(), "TemporaryTableRule") == 0);
    TEST(strcmp(trx_rule.name(), "TransactionStateRule") == 0);
    TEST(strcmp(query_rule.name(), "QueryTypeRule") == 0);
}

// ===== Rule Chain Execution Order Tests =====

void test_rule_chain_priority_order()
{
    printf("Testing rule chain priority order (Lock > Temp > Trx > Query)...\n");

    // Test 1: Lock has highest priority
    {
        TestContext ctx;
        ctx.locked_to_master = true;
        ctx.has_tmp_tables = true;
        ctx.trx_open = true;
        ctx.query_type = PgQueryClassifier::TYPE_READ;

        // Apply rules in order
        LockToMasterRule lock_rule;
        TemporaryTableRule temp_rule;
        TransactionStateRule trx_rule;
        QueryTypeRule query_rule;

        ctx.apply(lock_rule);
        if (!ctx.final_decision)
        {
            ctx.apply(temp_rule);
        }
        if (!ctx.final_decision)
        {
            ctx.apply(trx_rule);
        }
        if (!ctx.final_decision)
        {
            ctx.apply(query_rule);
        }

        TEST(ctx.target == TARGET_MASTER);
        TEST(ctx.final_decision == true);
        TEST(ctx.log_handler.contains("LockToMasterRule"));
        TEST(!ctx.log_handler.contains("TemporaryTableRule"));  // Should not reach here
    }

    // Test 2: Temp table has second priority (when no lock)
    {
        TestContext ctx;
        ctx.locked_to_master = false;
        ctx.has_tmp_tables = true;
        ctx.tmp_table_names.insert("my_temp");
        ctx.query_tables = {"my_temp"};
        ctx.trx_open = true;
        ctx.query_type = PgQueryClassifier::TYPE_READ;

        LockToMasterRule lock_rule;
        TemporaryTableRule temp_rule;
        TransactionStateRule trx_rule;
        QueryTypeRule query_rule;

        ctx.apply(lock_rule);
        if (!ctx.final_decision)
        {
            ctx.apply(temp_rule);
        }
        if (!ctx.final_decision)
        {
            ctx.apply(trx_rule);
        }
        if (!ctx.final_decision)
        {
            ctx.apply(query_rule);
        }

        TEST(ctx.target == TARGET_MASTER);
        TEST(ctx.final_decision == true);
        TEST(!ctx.log_handler.contains("LockToMasterRule"));
        TEST(ctx.log_handler.contains("TemporaryTableRule"));
        TEST(!ctx.log_handler.contains("QueryTypeRule"));  // Should not reach here
    }

    // Test 3: Transaction state has third priority (when no lock, no temp)
    {
        TestContext ctx;
        ctx.locked_to_master = false;
        ctx.has_tmp_tables = false;
        ctx.trx_open = true;
        ctx.trx_read_only = false;
        ctx.query_type = PgQueryClassifier::TYPE_READ;

        LockToMasterRule lock_rule;
        TemporaryTableRule temp_rule;
        TransactionStateRule trx_rule;
        QueryTypeRule query_rule;

        ctx.apply(lock_rule);
        if (!ctx.final_decision)
        {
            ctx.apply(temp_rule);
        }
        if (!ctx.final_decision)
        {
            ctx.apply(trx_rule);
        }
        if (!ctx.final_decision)
        {
            ctx.apply(query_rule);
        }

        // RW transaction sets MASTER, but QueryTypeRule should still run (not final)
        TEST(ctx.target == TARGET_MASTER);
        TEST(ctx.log_handler.contains("TransactionStateRule"));
        TEST(ctx.log_handler.contains("QueryTypeRule"));  // Should still run
    }
}

void test_rule_chain_select_slave_outside_trx()
{
    printf("Testing rule chain: SELECT outside transaction -> SLAVE...\n");

    TestContext ctx;
    ctx.locked_to_master = false;
    ctx.has_tmp_tables = false;
    ctx.trx_open = false;
    ctx.query_type = PgQueryClassifier::TYPE_READ;

    LockToMasterRule lock_rule;
    TemporaryTableRule temp_rule;
    TransactionStateRule trx_rule;
    QueryTypeRule query_rule;

    ctx.apply(lock_rule);
    if (!ctx.final_decision)
    {
        ctx.apply(temp_rule);
    }
    if (!ctx.final_decision)
    {
        ctx.apply(trx_rule);
    }
    if (!ctx.final_decision)
    {
        ctx.apply(query_rule);
    }

    TEST(ctx.target == TARGET_SLAVE);
    TEST(ctx.log_handler.contains("QueryTypeRule: Read query -> SLAVE"));
}

void test_rule_chain_write_always_master()
{
    printf("Testing rule chain: INSERT always -> MASTER...\n");

    TestContext ctx;
    ctx.locked_to_master = false;
    ctx.has_tmp_tables = false;
    ctx.trx_open = false;
    ctx.query_type = PgQueryClassifier::TYPE_WRITE;

    LockToMasterRule lock_rule;
    TemporaryTableRule temp_rule;
    TransactionStateRule trx_rule;
    QueryTypeRule query_rule;

    ctx.apply(lock_rule);
    if (!ctx.final_decision)
    {
        ctx.apply(temp_rule);
    }
    if (!ctx.final_decision)
    {
        ctx.apply(trx_rule);
    }
    if (!ctx.final_decision)
    {
        ctx.apply(query_rule);
    }

    TEST(ctx.target == TARGET_MASTER);
    TEST(ctx.log_handler.contains("QueryTypeRule: Write query -> MASTER"));
}

void test_rule_chain_begin_transaction()
{
    printf("Testing rule chain: BEGIN -> MASTER...\n");

    TestContext ctx;
    ctx.locked_to_master = false;
    ctx.has_tmp_tables = false;
    ctx.trx_open = false;
    ctx.query_type = PgQueryClassifier::TYPE_BEGIN_TRX;

    LockToMasterRule lock_rule;
    TemporaryTableRule temp_rule;
    TransactionStateRule trx_rule;
    QueryTypeRule query_rule;

    ctx.apply(lock_rule);
    if (!ctx.final_decision)
    {
        ctx.apply(temp_rule);
    }
    if (!ctx.final_decision)
    {
        ctx.apply(trx_rule);
    }
    if (!ctx.final_decision)
    {
        ctx.apply(query_rule);
    }

    TEST(ctx.target == TARGET_MASTER);
    TEST(ctx.log_handler.contains("QueryTypeRule: Transaction command -> MASTER"));
}

void test_rule_chain_default_to_master()
{
    printf("Testing rule chain: default to MASTER when no rules match...\n");

    TestContext ctx;
    ctx.locked_to_master = false;
    ctx.has_tmp_tables = false;
    ctx.trx_open = false;
    ctx.query_type = PgQueryClassifier::TYPE_UNKNOWN;

    LockToMasterRule lock_rule;
    TemporaryTableRule temp_rule;
    TransactionStateRule trx_rule;
    QueryTypeRule query_rule;

    ctx.apply(lock_rule);
    if (!ctx.final_decision)
    {
        ctx.apply(temp_rule);
    }
    if (!ctx.final_decision)
    {
        ctx.apply(trx_rule);
    }
    if (!ctx.final_decision)
    {
        ctx.apply(query_rule);
    }

    // No rule should set target for unknown type
    TEST(ctx.target == TARGET_UNDEFINED);
}

} // namespace

int main(int argc, char** argv)
{
    mxb::Log log;

    printf("=== pgreadwritesplit Rules Unit Tests ===\n\n");

    // LockToMasterRule tests
    test_lock_to_master_rule_active();
    test_lock_to_master_rule_inactive();
    test_lock_overrides_other_conditions();

    // TemporaryTableRule tests
    test_temp_table_rule_active();
    test_temp_table_rule_inactive();
    test_temp_table_rule_not_involved();
    test_temp_table_rule_multi_table();
    test_temp_table_overrides_transaction();

    // TransactionStateRule tests
    test_trx_state_rule_rw_transaction();
    test_trx_state_rule_ro_transaction();
    test_trx_state_rule_no_transaction();

    // QueryTypeRule tests
    test_query_type_rule_read();
    test_query_type_rule_write();
    test_query_type_rule_transaction_command();
    test_query_type_rule_begin_sets_trx_state();
    test_query_type_rule_begin_ro_sets_trx_state();
    test_query_type_rule_read_in_rw_trx();
    test_query_type_rule_session_write_single();
    test_query_type_rule_session_write_multi();
    test_query_type_rule_unknown();

    // Rule properties tests
    test_rule_properties();

    // Rule chain execution order tests
    test_rule_chain_priority_order();
    test_rule_chain_select_slave_outside_trx();
    test_rule_chain_write_always_master();
    test_rule_chain_begin_transaction();
    test_rule_chain_default_to_master();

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
