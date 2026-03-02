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
#include "../pgtrxtracker.hh"

#include <cstdio>
#include <cstring>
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

#define TEST(t, ...) test(t, ##__VA_ARGS__)

// Helper to create a GWBUF with QUERY command and SQL
GWBUF create_query_buffer(const char* sql)
{
    // PostgreSQL Query message format: 'Q' (1 byte) + length (4 bytes) + sql + '\0'
    size_t sql_len = strlen(sql) + 1;  // Include null terminator
    size_t msg_len = 4 + sql_len;      // 4 bytes for length field
    size_t total_len = 1 + 4 + sql_len;

    std::vector<uint8_t> data(total_len);
    data[0] = 'Q';  // Query command

    // Write length (network byte order - big endian)
    data[1] = (msg_len >> 24) & 0xFF;
    data[2] = (msg_len >> 16) & 0xFF;
    data[3] = (msg_len >> 8) & 0xFF;
    data[4] = msg_len & 0xFF;

    // Write SQL
    memcpy(&data[5], sql, sql_len);

    return GWBUF(data.data(), data.size());
}

// Helper to check if decision log contains a specific message
bool log_contains(const RoutingContext& ctx, const char* substring)
{
    for (const auto& entry : ctx.decision_log)
    {
        if (entry.find(substring) != std::string::npos)
        {
            return true;
        }
    }
    return false;
}

// Helper to create context from SQL
RoutingContext create_context_from_sql(const char* sql)
{
    GWBUF buf = create_query_buffer(sql);
    RoutingContext ctx(buf);

    // Classify the query
    PgQueryClassifier classifier;
    ctx.query_type = classifier.classify(buf);

    return ctx;
}

// ===== SQL-based Rule Tests =====

void test_sql_select_no_trx()
{
    printf("Testing SELECT (no transaction) -> SLAVE...\n");

    RoutingContext ctx = create_context_from_sql("SELECT * FROM users");
    // No transaction, not locked, no temp tables

    RuleChain chain;
    chain.apply(ctx);

    TEST(ctx.target == TARGET_SLAVE, "SELECT should route to SLAVE outside transaction");
    TEST(log_contains(ctx, "QueryTypeRule: Read query"), "Should log read query decision");
}

void test_sql_insert_no_trx()
{
    printf("Testing INSERT (no transaction) -> MASTER...\n");

    RoutingContext ctx = create_context_from_sql("INSERT INTO users (name) VALUES ('test')");

    RuleChain chain;
    chain.apply(ctx);

    TEST(ctx.target == TARGET_MASTER, "INSERT should route to MASTER");
    TEST(log_contains(ctx, "QueryTypeRule: Write query"), "Should log write query decision");
}

void test_sql_update_no_trx()
{
    printf("Testing UPDATE (no transaction) -> MASTER...\n");

    RoutingContext ctx = create_context_from_sql("UPDATE users SET name = 'new' WHERE id = 1");

    RuleChain chain;
    chain.apply(ctx);

    TEST(ctx.target == TARGET_MASTER, "UPDATE should route to MASTER");
}

void test_sql_delete_no_trx()
{
    printf("Testing DELETE (no transaction) -> MASTER...\n");

    RoutingContext ctx = create_context_from_sql("DELETE FROM users WHERE id = 1");

    RuleChain chain;
    chain.apply(ctx);

    TEST(ctx.target == TARGET_MASTER, "DELETE should route to MASTER");
}

// ===== Transaction Context Tests =====

void test_sql_select_in_rw_trx()
{
    printf("Testing SELECT (in RW transaction) -> MASTER...\n");

    RoutingContext ctx = create_context_from_sql("SELECT * FROM users");
    ctx.trx_open = true;
    ctx.trx_read_only = false;

    RuleChain chain;
    chain.apply(ctx);

    TEST(ctx.target == TARGET_MASTER, "SELECT in RW transaction should route to MASTER");
    TEST(log_contains(ctx, "TransactionStateRule"), "Should evaluate TransactionStateRule");
}

void test_sql_select_in_ro_trx()
{
    printf("Testing SELECT (in RO transaction) -> SLAVE...\n");

    RoutingContext ctx = create_context_from_sql("SELECT * FROM users");
    ctx.trx_open = true;
    ctx.trx_read_only = true;

    RuleChain chain;
    chain.apply(ctx);

    TEST(ctx.target == TARGET_SLAVE, "SELECT in RO transaction should route to SLAVE");
}

void test_sql_write_in_ro_trx()
{
    printf("Testing INSERT (in RO transaction) -> MASTER...\n");

    RoutingContext ctx = create_context_from_sql("INSERT INTO users (name) VALUES ('test')");
    ctx.trx_open = true;
    ctx.trx_read_only = true;

    RuleChain chain;
    chain.apply(ctx);

    TEST(ctx.target == TARGET_MASTER, "Write in any transaction should route to MASTER");
}

// ===== Transaction Command Tests =====

void test_sql_begin()
{
    printf("Testing BEGIN -> MASTER...\n");

    RoutingContext ctx = create_context_from_sql("BEGIN");

    RuleChain chain;
    chain.apply(ctx);

    TEST(ctx.target == TARGET_MASTER, "BEGIN should route to MASTER");
    TEST(log_contains(ctx, "Transaction command"), "Should log transaction command");
}

void test_sql_commit()
{
    printf("Testing COMMIT -> MASTER...\n");

    RoutingContext ctx = create_context_from_sql("COMMIT");

    RuleChain chain;
    chain.apply(ctx);

    TEST(ctx.target == TARGET_MASTER, "COMMIT should route to MASTER");
}

void test_sql_rollback()
{
    printf("Testing ROLLBACK -> MASTER...\n");

    RoutingContext ctx = create_context_from_sql("ROLLBACK");

    RuleChain chain;
    chain.apply(ctx);

    TEST(ctx.target == TARGET_MASTER, "ROLLBACK should route to MASTER");
}

void test_sql_begin_read_only()
{
    printf("Testing BEGIN READ ONLY -> MASTER...\n");

    RoutingContext ctx = create_context_from_sql("BEGIN READ ONLY");

    RuleChain chain;
    chain.apply(ctx);

    TEST(ctx.target == TARGET_MASTER, "BEGIN READ ONLY should route to MASTER");
}

// ===== Lock to Master Tests =====

void test_sql_select_with_lock()
{
    printf("Testing SELECT (locked to master) -> MASTER [FINAL]...\n");

    RoutingContext ctx = create_context_from_sql("SELECT * FROM users");
    ctx.locked_to_master = true;

    RuleChain chain;
    chain.apply(ctx);

    TEST(ctx.target == TARGET_MASTER, "Locked session should route to MASTER");
    TEST(ctx.final_decision == true, "Should be final decision");
    TEST(log_contains(ctx, "LockToMasterRule"), "Should log LockToMasterRule");
    TEST(!log_contains(ctx, "QueryTypeRule"), "Should NOT evaluate QueryTypeRule after final");
}

void test_sql_insert_with_lock()
{
    printf("Testing INSERT (locked to master) -> MASTER [FINAL]...\n");

    RoutingContext ctx = create_context_from_sql("INSERT INTO users (name) VALUES ('test')");
    ctx.locked_to_master = true;

    RuleChain chain;
    chain.apply(ctx);

    TEST(ctx.target == TARGET_MASTER, "Locked session should route to MASTER");
    TEST(ctx.final_decision == true, "Should be final decision");
}

void test_sql_with_lock_overrides_trx()
{
    printf("Testing lock overrides transaction context...\n");

    RoutingContext ctx = create_context_from_sql("SELECT * FROM users");
    ctx.locked_to_master = true;
    ctx.trx_open = true;
    ctx.trx_read_only = true;

    RuleChain chain;
    chain.apply(ctx);

    TEST(ctx.target == TARGET_MASTER, "Lock should override RO transaction");
    TEST(ctx.final_decision == true, "Should be final decision from LockToMasterRule");
    TEST(log_contains(ctx, "LockToMasterRule"), "Should stop at LockToMasterRule");
}

// ===== Temporary Table Tests =====

void test_sql_select_with_temp_table()
{
    printf("Testing SELECT (has temp table) -> MASTER [FINAL]...\n");

    RoutingContext ctx = create_context_from_sql("SELECT * FROM temp_data");
    ctx.has_tmp_tables = true;

    RuleChain chain;
    chain.apply(ctx);

    TEST(ctx.target == TARGET_MASTER, "Session with temp tables should route to MASTER");
    TEST(ctx.final_decision == true, "Should be final decision");
    TEST(log_contains(ctx, "TemporaryTableRule"), "Should log TemporaryTableRule");
}

void test_sql_create_temp_table()
{
    printf("Testing CREATE TEMP TABLE -> MASTER...\n");

    RoutingContext ctx = create_context_from_sql("CREATE TEMP TABLE temp_data (id INT)");

    RuleChain chain;
    chain.apply(ctx);

    TEST(ctx.target == TARGET_MASTER, "CREATE TEMP TABLE should route to MASTER");
}

void test_temp_table_overrides_select()
{
    printf("Testing temp table overrides read query routing...\n");

    RoutingContext ctx = create_context_from_sql("SELECT * FROM users");
    ctx.has_tmp_tables = true;

    RuleChain chain;
    chain.apply(ctx);

    TEST(ctx.target == TARGET_MASTER, "Temp table should force MASTER routing");
    TEST(ctx.final_decision == true, "Should be final decision");
}

// ===== DDL Tests =====

void test_sql_create_table()
{
    printf("Testing CREATE TABLE -> MASTER...\n");

    RoutingContext ctx = create_context_from_sql("CREATE TABLE test (id INT)");

    RuleChain chain;
    chain.apply(ctx);

    TEST(ctx.target == TARGET_MASTER, "CREATE TABLE should route to MASTER");
}

void test_sql_alter_table()
{
    printf("Testing ALTER TABLE -> MASTER...\n");

    RoutingContext ctx = create_context_from_sql("ALTER TABLE users ADD COLUMN age INT");

    RuleChain chain;
    chain.apply(ctx);

    TEST(ctx.target == TARGET_MASTER, "ALTER TABLE should route to MASTER");
}

void test_sql_drop_table()
{
    printf("Testing DROP TABLE -> MASTER...\n");

    RoutingContext ctx = create_context_from_sql("DROP TABLE old_table");

    RuleChain chain;
    chain.apply(ctx);

    TEST(ctx.target == TARGET_MASTER, "DROP TABLE should route to MASTER");
}

void test_sql_truncate()
{
    printf("Testing TRUNCATE -> MASTER...\n");

    RoutingContext ctx = create_context_from_sql("TRUNCATE TABLE logs");

    RuleChain chain;
    chain.apply(ctx);

    TEST(ctx.target == TARGET_MASTER, "TRUNCATE should route to MASTER");
}

// ===== Complex Scenario Tests =====

void test_complex_transaction_sequence()
{
    printf("Testing complex transaction sequence...\n");

    // 1. BEGIN -> MASTER
    {
        RoutingContext ctx = create_context_from_sql("BEGIN");
        RuleChain chain;
        chain.apply(ctx);
        TEST(ctx.target == TARGET_MASTER, "BEGIN should route to MASTER");
    }

    // 2. SELECT in transaction -> MASTER (due to transaction state)
    {
        RoutingContext ctx = create_context_from_sql("SELECT * FROM users");
        ctx.trx_open = true;
        ctx.trx_read_only = false;
        RuleChain chain;
        chain.apply(ctx);
        TEST(ctx.target == TARGET_MASTER, "SELECT in RW transaction -> MASTER");
    }

    // 3. INSERT in transaction -> MASTER
    {
        RoutingContext ctx = create_context_from_sql("INSERT INTO users (name) VALUES ('test')");
        ctx.trx_open = true;
        ctx.trx_read_only = false;
        RuleChain chain;
        chain.apply(ctx);
        TEST(ctx.target == TARGET_MASTER, "INSERT in transaction -> MASTER");
    }

    // 4. COMMIT -> MASTER
    {
        RoutingContext ctx = create_context_from_sql("COMMIT");
        RuleChain chain;
        chain.apply(ctx);
        TEST(ctx.target == TARGET_MASTER, "COMMIT should route to MASTER");
    }
}

void test_priority_order_enforcement()
{
    printf("Testing rule priority order enforcement...\n");

    // Priority 1: LockToMasterRule
    {
        RoutingContext ctx = create_context_from_sql("SELECT * FROM users");
        ctx.locked_to_master = true;
        ctx.has_tmp_tables = true;
        ctx.trx_open = true;
        ctx.trx_read_only = false;

        RuleChain chain;
        chain.apply(ctx);

        TEST(ctx.target == TARGET_MASTER, "Priority 1: Lock should win");
        TEST(ctx.final_decision == true, "Should be final decision");
        TEST(log_contains(ctx, "LockToMasterRule"), "Should log LockToMasterRule");
    }

    // Priority 2: TemporaryTableRule (no lock)
    {
        RoutingContext ctx = create_context_from_sql("SELECT * FROM users");
        ctx.locked_to_master = false;
        ctx.has_tmp_tables = true;
        ctx.trx_open = true;
        ctx.trx_read_only = false;

        RuleChain chain;
        chain.apply(ctx);

        TEST(ctx.target == TARGET_MASTER, "Priority 2: Temp table should win");
        TEST(ctx.final_decision == true, "Should be final decision");
        TEST(!log_contains(ctx, "LockToMasterRule"), "Should NOT log LockToMasterRule");
        TEST(log_contains(ctx, "TemporaryTableRule"), "Should log TemporaryTableRule");
    }

    // Priority 3: TransactionStateRule (no lock, no temp table)
    {
        RoutingContext ctx = create_context_from_sql("SELECT * FROM users");
        ctx.locked_to_master = false;
        ctx.has_tmp_tables = false;
        ctx.trx_open = true;
        ctx.trx_read_only = false;

        RuleChain chain;
        chain.apply(ctx);

        TEST(ctx.target == TARGET_MASTER, "Priority 3: RW transaction should route to MASTER");
        TEST(log_contains(ctx, "TransactionStateRule"), "Should log TransactionStateRule");
        TEST(log_contains(ctx, "QueryTypeRule"), "Should also log QueryTypeRule");
    }
}

void test_various_select_types()
{
    printf("Testing various SELECT types...\n");

    // Simple SELECT
    {
        RoutingContext ctx = create_context_from_sql("SELECT id, name FROM users");
        RuleChain chain;
        chain.apply(ctx);
        TEST(ctx.target == TARGET_SLAVE, "Simple SELECT -> SLAVE");
    }

    // SELECT with WHERE
    {
        RoutingContext ctx = create_context_from_sql("SELECT * FROM users WHERE age > 18");
        RuleChain chain;
        chain.apply(ctx);
        TEST(ctx.target == TARGET_SLAVE, "SELECT with WHERE -> SLAVE");
    }

    // SELECT with JOIN
    {
        RoutingContext ctx = create_context_from_sql("SELECT u.*, o.* FROM users u JOIN orders o ON u.id = o.user_id");
        RuleChain chain;
        chain.apply(ctx);
        TEST(ctx.target == TARGET_SLAVE, "SELECT with JOIN -> SLAVE");
    }

    // SELECT with GROUP BY
    {
        RoutingContext ctx = create_context_from_sql("SELECT region, COUNT(*) FROM users GROUP BY region");
        RuleChain chain;
        chain.apply(ctx);
        TEST(ctx.target == TARGET_SLAVE, "SELECT with GROUP BY -> SLAVE");
    }

    // SELECT with subquery
    {
        RoutingContext ctx = create_context_from_sql("SELECT * FROM users WHERE id IN (SELECT user_id FROM orders)");
        RuleChain chain;
        chain.apply(ctx);
        TEST(ctx.target == TARGET_SLAVE, "SELECT with subquery -> SLAVE");
    }
}

void test_session_write_commands()
{
    printf("Testing session write commands...\n");

    // SET command
    {
        RoutingContext ctx = create_context_from_sql("SET search_path TO public");
        RuleChain chain;
        chain.apply(ctx);
        TEST(ctx.target == TARGET_MASTER, "SET command should route to MASTER");
    }

    // SET SESSION
    {
        RoutingContext ctx = create_context_from_sql("SET SESSION timezone = 'UTC'");
        RuleChain chain;
        chain.apply(ctx);
        TEST(ctx.target == TARGET_MASTER, "SET SESSION should route to MASTER");
    }
}

// ===== Rule Properties Tests =====

void test_rule_properties()
{
    printf("Testing rule properties...\n");

    LockToMasterRule lock_rule;
    TemporaryTableRule temp_rule;
    TransactionStateRule trx_rule;
    QueryTypeRule query_rule;

    // Test is_final() property
    TEST(lock_rule.is_final() == true, "LockToMasterRule should be final");
    TEST(temp_rule.is_final() == true, "TemporaryTableRule should be final");
    TEST(trx_rule.is_final() == false, "TransactionStateRule should NOT be final");
    TEST(query_rule.is_final() == false, "QueryTypeRule should NOT be final");

    // Test name() property
    TEST(strcmp(lock_rule.name(), "LockToMasterRule") == 0, "LockToMasterRule name check");
    TEST(strcmp(temp_rule.name(), "TemporaryTableRule") == 0, "TemporaryTableRule name check");
    TEST(strcmp(trx_rule.name(), "TransactionStateRule") == 0, "TransactionStateRule name check");
    TEST(strcmp(query_rule.name(), "QueryTypeRule") == 0, "QueryTypeRule name check");
}

} // namespace

int main(int argc, char** argv)
{
    mxb::Log log;

    printf("=== pgreadwritesplit Rules Unit Tests ===\n");
    printf("Testing with SQL input and PgQueryClassifier integration\n\n");

    // Basic SQL routing tests
    test_sql_select_no_trx();
    test_sql_insert_no_trx();
    test_sql_update_no_trx();
    test_sql_delete_no_trx();

    // Transaction context tests
    test_sql_select_in_rw_trx();
    test_sql_select_in_ro_trx();
    test_sql_write_in_ro_trx();

    // Transaction command tests
    test_sql_begin();
    test_sql_commit();
    test_sql_rollback();
    test_sql_begin_read_only();

    // Lock to master tests
    test_sql_select_with_lock();
    test_sql_insert_with_lock();
    test_sql_with_lock_overrides_trx();

    // Temporary table tests
    test_sql_select_with_temp_table();
    test_sql_create_temp_table();
    test_temp_table_overrides_select();

    // DDL tests
    test_sql_create_table();
    test_sql_alter_table();
    test_sql_drop_table();
    test_sql_truncate();

    // Complex scenario tests
    test_complex_transaction_sequence();
    test_priority_order_enforcement();
    test_various_select_types();
    test_session_write_commands();

    // Rule properties tests
    test_rule_properties();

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
