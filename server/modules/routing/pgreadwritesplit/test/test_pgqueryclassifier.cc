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
#include "../pgqueryclassifier.hh"

#include <cstdio>
#include <cstring>
#include <maxbase/log.hh>
#include <maxbase/alloc.hh>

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

// ===== classify_sql tests - SQL statement classification =====

void test_classify_sql_select()
{
    printf("Testing classify_sql(SELECT)...\n");

    uint32_t type = classify_sql("SELECT * FROM users");
    TEST(PgQueryClassifier::is_read_query(type));
    TEST(!PgQueryClassifier::is_write_query(type));
    TEST((type & PgQueryClassifier::TYPE_READ) != 0);
}

void test_classify_sql_select_uppercase()
{
    printf("Testing classify_sql(SELECT uppercase)...\n");

    uint32_t type = classify_sql("select id, name from accounts");
    TEST(PgQueryClassifier::is_read_query(type));
    TEST(!PgQueryClassifier::is_write_query(type));
}

void test_classify_sql_with_cte()
{
    printf("Testing classify_sql(WITH CTE)...\n");

    uint32_t type = classify_sql("WITH regional_sales AS (SELECT region, SUM(amount) AS total_sales FROM orders GROUP BY region) SELECT * FROM regional_sales");
    TEST(PgQueryClassifier::is_read_query(type));
    TEST(!PgQueryClassifier::is_write_query(type));
}

void test_classify_sql_insert()
{
    printf("Testing classify_sql(INSERT)...\n");

    uint32_t type = classify_sql("INSERT INTO users (name, email) VALUES ('John', 'john@example.com')");
    TEST(!PgQueryClassifier::is_read_query(type));
    TEST(PgQueryClassifier::is_write_query(type));
    TEST((type & PgQueryClassifier::TYPE_WRITE) != 0);
}

void test_classify_sql_update()
{
    printf("Testing classify_sql(UPDATE)...\n");

    uint32_t type = classify_sql("UPDATE users SET name = 'Jane' WHERE id = 1");
    TEST(!PgQueryClassifier::is_read_query(type));
    TEST(PgQueryClassifier::is_write_query(type));
}

void test_classify_sql_delete()
{
    printf("Testing classify_sql(DELETE)...\n");

    uint32_t type = classify_sql("DELETE FROM users WHERE id = 1");
    TEST(!PgQueryClassifier::is_read_query(type));
    TEST(PgQueryClassifier::is_write_query(type));
}

void test_classify_sql_begin()
{
    printf("Testing classify_sql(BEGIN)...\n");

    uint32_t type = classify_sql("BEGIN");
    TEST(PgQueryClassifier::is_transaction_command(type));
    TEST((type & PgQueryClassifier::TYPE_BEGIN_TRX) != 0);
}

void test_classify_sql_begin_transaction()
{
    printf("Testing classify_sql(START TRANSACTION)...\n");

    uint32_t type = classify_sql("START TRANSACTION");
    TEST(PgQueryClassifier::is_transaction_command(type));
    TEST((type & PgQueryClassifier::TYPE_BEGIN_TRX) != 0);
}

void test_classify_sql_commit()
{
    printf("Testing classify_sql(COMMIT)...\n");

    uint32_t type = classify_sql("COMMIT");
    TEST(PgQueryClassifier::is_transaction_command(type));
    TEST((type & PgQueryClassifier::TYPE_COMMIT) != 0);
}

void test_classify_sql_rollback()
{
    printf("Testing classify_sql(ROLLBACK)...\n");

    uint32_t type = classify_sql("ROLLBACK");
    TEST(PgQueryClassifier::is_transaction_command(type));
    TEST((type & PgQueryClassifier::TYPE_ROLLBACK) != 0);
}

void test_classify_sql_abort()
{
    printf("Testing classify_sql(ABORT)...\n");

    uint32_t type = classify_sql("ABORT");
    TEST(PgQueryClassifier::is_transaction_command(type));
    TEST((type & PgQueryClassifier::TYPE_ROLLBACK) != 0);
}

void test_classify_sql_create_table()
{
    printf("Testing classify_sql(CREATE TABLE)...\n");

    uint32_t type = classify_sql("CREATE TABLE users (id INT PRIMARY KEY, name VARCHAR(100))");
    TEST(!PgQueryClassifier::is_read_query(type));
    TEST(PgQueryClassifier::is_write_query(type));
}

void test_classify_sql_create_temp_table()
{
    printf("Testing classify_sql(CREATE TEMP TABLE)...\n");

    uint32_t type = classify_sql("CREATE TEMP TABLE temp_data (id INT)");
    TEST(!PgQueryClassifier::is_read_query(type));
    TEST(PgQueryClassifier::is_write_query(type));
    TEST(PgQueryClassifier::creates_temporary_table(type));
    TEST((type & PgQueryClassifier::TYPE_CREATE_TMP_TABLE) != 0);
}

void test_classify_sql_create_temporary_table()
{
    printf("Testing classify_sql(CREATE TEMPORARY TABLE)...\n");

    uint32_t type = classify_sql("CREATE TEMPORARY TABLE temp_results AS SELECT * FROM orders");
    TEST(!PgQueryClassifier::is_read_query(type));
    TEST(PgQueryClassifier::is_write_query(type));
    TEST(PgQueryClassifier::creates_temporary_table(type));
}

void test_classify_sql_alter_table()
{
    printf("Testing classify_sql(ALTER TABLE)...\n");

    uint32_t type = classify_sql("ALTER TABLE users ADD COLUMN age INT");
    TEST(!PgQueryClassifier::is_read_query(type));
    TEST(PgQueryClassifier::is_write_query(type));
}

void test_classify_sql_drop_table()
{
    printf("Testing classify_sql(DROP TABLE)...\n");

    uint32_t type = classify_sql("DROP TABLE old_users");
    TEST(!PgQueryClassifier::is_read_query(type));
    TEST(PgQueryClassifier::is_write_query(type));
}

void test_classify_sql_truncate()
{
    printf("Testing classify_sql(TRUNCATE)...\n");

    uint32_t type = classify_sql("TRUNCATE TABLE logs");
    TEST(!PgQueryClassifier::is_read_query(type));
    TEST(PgQueryClassifier::is_write_query(type));
}

void test_classify_sql_set()
{
    printf("Testing classify_sql(SET)...\n");

    uint32_t type = classify_sql("SET search_path TO public, myschema");
    TEST(!PgQueryClassifier::is_read_query(type));
    TEST(!PgQueryClassifier::is_write_query(type));
    TEST((type & PgQueryClassifier::TYPE_SESSION_WRITE) != 0);
}

void test_classify_sql_select_into()
{
    printf("Testing classify_sql(SELECT INTO)...\n");

    // SELECT INTO (not TEMP) should be treated as write
    uint32_t type = classify_sql("SELECT * INTO new_table FROM old_table");
    TEST(PgQueryClassifier::is_write_query(type));
}

void test_classify_sql_merge()
{
    printf("Testing classify_sql(MERGE)...\n");

    uint32_t type = classify_sql("MERGE INTO target USING source ON target.id = source.id WHEN MATCHED THEN UPDATE SET name = source.name");
    TEST(!PgQueryClassifier::is_read_query(type));
    TEST(PgQueryClassifier::is_write_query(type));
}

void test_classify_sql_end()
{
    printf("Testing classify_sql(END)...\n");

    uint32_t type = classify_sql("END");
    TEST(PgQueryClassifier::is_transaction_command(type));
    TEST((type & PgQueryClassifier::TYPE_COMMIT) != 0);
}

void test_classify_sql_begin_read_only()
{
    printf("Testing classify_sql(BEGIN READ ONLY)...\n");

    uint32_t type = classify_sql("BEGIN READ ONLY");
    TEST(PgQueryClassifier::is_transaction_command(type));
    TEST(PgQueryClassifier::is_read_query(type));
    TEST((type & PgQueryClassifier::TYPE_BEGIN_TRX) != 0);
    TEST((type & PgQueryClassifier::TYPE_READ) != 0);
}

void test_classify_sql_begin_read_write()
{
    printf("Testing classify_sql(BEGIN READ WRITE)...\n");

    uint32_t type = classify_sql("BEGIN READ WRITE");
    TEST(PgQueryClassifier::is_transaction_command(type));
    TEST(PgQueryClassifier::is_write_query(type));
    TEST((type & PgQueryClassifier::TYPE_BEGIN_TRX) != 0);
    TEST((type & PgQueryClassifier::TYPE_WRITE) != 0);
}

void test_classify_sql_empty()
{
    printf("Testing classify_sql(empty)...\n");

    uint32_t type = classify_sql("");
    TEST(type == PgQueryClassifier::TYPE_UNKNOWN);
}

void test_classify_sql_unknown()
{
    printf("Testing classify_sql(unknown command)...\n");

    // Unknown commands default to write for safety
    uint32_t type = classify_sql("VACUUM ANALYZE");
    TEST(PgQueryClassifier::is_write_query(type));
}

// ===== Query type check tests =====

void test_is_read_query()
{
    printf("Testing is_read_query()...\n");

    TEST(PgQueryClassifier::is_read_query(PgQueryClassifier::TYPE_READ));
    TEST(!PgQueryClassifier::is_read_query(PgQueryClassifier::TYPE_WRITE));
    TEST(!PgQueryClassifier::is_read_query(PgQueryClassifier::TYPE_UNKNOWN));
    TEST(PgQueryClassifier::is_read_query(PgQueryClassifier::TYPE_READ | PgQueryClassifier::TYPE_WRITE));
}

void test_is_write_query()
{
    printf("Testing is_write_query()...\n");

    TEST(PgQueryClassifier::is_write_query(PgQueryClassifier::TYPE_WRITE));
    TEST(!PgQueryClassifier::is_write_query(PgQueryClassifier::TYPE_READ));
    TEST(!PgQueryClassifier::is_write_query(PgQueryClassifier::TYPE_UNKNOWN));
    TEST(PgQueryClassifier::is_write_query(PgQueryClassifier::TYPE_READ | PgQueryClassifier::TYPE_WRITE));
}

void test_is_transaction_command()
{
    printf("Testing is_transaction_command()...\n");

    TEST(PgQueryClassifier::is_transaction_command(PgQueryClassifier::TYPE_BEGIN_TRX));
    TEST(PgQueryClassifier::is_transaction_command(PgQueryClassifier::TYPE_COMMIT));
    TEST(PgQueryClassifier::is_transaction_command(PgQueryClassifier::TYPE_ROLLBACK));
    TEST(!PgQueryClassifier::is_transaction_command(PgQueryClassifier::TYPE_READ));
    TEST(!PgQueryClassifier::is_transaction_command(PgQueryClassifier::TYPE_WRITE));

    // Combined type
    TEST(PgQueryClassifier::is_transaction_command(PgQueryClassifier::TYPE_BEGIN_TRX | PgQueryClassifier::TYPE_READ));
}

void test_creates_temporary_table()
{
    printf("Testing creates_temporary_table()...\n");

    TEST(PgQueryClassifier::creates_temporary_table(PgQueryClassifier::TYPE_CREATE_TMP_TABLE));
    TEST(!PgQueryClassifier::creates_temporary_table(PgQueryClassifier::TYPE_WRITE));
    TEST(!PgQueryClassifier::creates_temporary_table(PgQueryClassifier::TYPE_READ));

    // Combined type
    TEST(PgQueryClassifier::creates_temporary_table(PgQueryClassifier::TYPE_WRITE | PgQueryClassifier::TYPE_CREATE_TMP_TABLE));
}

// ===== query_type_to_string tests =====

void test_query_type_to_string()
{
    printf("Testing query_type_to_string()...\n");

    TEST(strcmp(query_type_to_string(PgQueryClassifier::TYPE_UNKNOWN), "UNKNOWN") == 0);
    TEST(strcmp(query_type_to_string(PgQueryClassifier::TYPE_READ), "READ") == 0);
    TEST(strcmp(query_type_to_string(PgQueryClassifier::TYPE_WRITE), "WRITE") == 0);

    // Combined types
    const char* combined = query_type_to_string(PgQueryClassifier::TYPE_READ | PgQueryClassifier::TYPE_WRITE);
    TEST(strstr(combined, "READ") != nullptr);
    TEST(strstr(combined, "WRITE") != nullptr);
}

// ===== target_to_string tests =====

void test_target_to_string()
{
    printf("Testing target_to_string()...\n");

    TEST(strcmp(target_to_string(TARGET_MASTER), "MASTER") == 0);
    TEST(strcmp(target_to_string(TARGET_SLAVE), "SLAVE") == 0);
    TEST(strcmp(target_to_string(TARGET_ALL), "ALL") == 0);
    TEST(strcmp(target_to_string(TARGET_UNDEFINED), "UNDEFINED") == 0);
}

// ===== PgQueryClassifier class tests =====

void test_classifier_is_read_query()
{
    printf("Testing PgQueryClassifier::is_read_query() static method...\n");

    // Test the static methods with various query types
    TEST(PgQueryClassifier::is_read_query(PgQueryClassifier::TYPE_READ));
    TEST(!PgQueryClassifier::is_read_query(PgQueryClassifier::TYPE_WRITE));

    // Combined: has READ bit
    uint32_t combined = PgQueryClassifier::TYPE_READ | PgQueryClassifier::TYPE_BEGIN_TRX;
    TEST(PgQueryClassifier::is_read_query(combined));
}

void test_classifier_classify_empty_buffer()
{
    printf("Testing PgQueryClassifier::classify() with empty buffer...\n");

    PgQueryClassifier classifier;

    // Create an empty buffer
    uint8_t data = 0;
    GWBUF empty_buf(&data, 0);

    uint32_t type = classifier.classify(empty_buf);
    TEST(type == PgQueryClassifier::TYPE_UNKNOWN);
}

void test_classifier_classify_bind_command()
{
    printf("Testing PgQueryClassifier::classify() with BIND command...\n");

    PgQueryClassifier classifier;

    // Create a buffer with BIND command ('B')
    uint8_t data = 'B';
    GWBUF buf(&data, 1);

    uint32_t type = classifier.classify(buf);
    TEST(type == PgQueryClassifier::TYPE_UNKNOWN);
}

void test_classifier_classify_execute_command()
{
    printf("Testing PgQueryClassifier::classify() with EXECUTE command...\n");

    PgQueryClassifier classifier;

    // Create a buffer with EXECUTE command ('E')
    uint8_t data = 'E';
    GWBUF buf(&data, 1);

    uint32_t type = classifier.classify(buf);
    TEST(type == PgQueryClassifier::TYPE_READ);
}

void test_classifier_classify_sync_command()
{
    printf("Testing PgQueryClassifier::classify() with SYNC command...\n");

    PgQueryClassifier classifier;

    // Create a buffer with SYNC command ('S')
    uint8_t data = 'S';
    GWBUF buf(&data, 1);

    uint32_t type = classifier.classify(buf);
    TEST(type == PgQueryClassifier::TYPE_UNKNOWN);
}

} // namespace

int main(int argc, char** argv)
{
    mxb::Log log;

    printf("=== PgQueryClassifier Unit Tests ===\n\n");

    // SQL classification tests
    test_classify_sql_select();
    test_classify_sql_select_uppercase();
    test_classify_sql_with_cte();
    test_classify_sql_insert();
    test_classify_sql_update();
    test_classify_sql_delete();
    test_classify_sql_begin();
    test_classify_sql_begin_transaction();
    test_classify_sql_commit();
    test_classify_sql_rollback();
    test_classify_sql_abort();
    test_classify_sql_create_table();
    test_classify_sql_create_temp_table();
    test_classify_sql_create_temporary_table();
    test_classify_sql_alter_table();
    test_classify_sql_drop_table();
    test_classify_sql_truncate();
    test_classify_sql_set();
    test_classify_sql_select_into();
    test_classify_sql_merge();
    test_classify_sql_end();
    test_classify_sql_begin_read_only();
    test_classify_sql_begin_read_write();
    test_classify_sql_empty();
    test_classify_sql_unknown();

    // Query type check tests
    test_is_read_query();
    test_is_write_query();
    test_is_transaction_command();
    test_creates_temporary_table();

    // String conversion tests
    test_query_type_to_string();
    test_target_to_string();

    // Classifier method tests
    test_classifier_is_read_query();
    test_classifier_classify_empty_buffer();
    test_classifier_classify_bind_command();
    test_classifier_classify_execute_command();
    test_classifier_classify_sync_command();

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
