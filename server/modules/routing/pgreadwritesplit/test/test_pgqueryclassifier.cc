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
#include <maxscale/parser.hh>
#include <maxscale/paths.hh>
#include "../../../protocol/Postgres/pgparser.hh"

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

// Helper class to manage parser plugin lifecycle
class TestParserHelper
{
public:
    TestParserHelper()
    {
        mxs::set_datadir("/tmp");
        mxs::set_langdir(".");
        mxs::set_process_datadir("/tmp");

        // Set libdir to find the plugin
        std::string libdir = "/workspaces/run/mxs/lib";
        mxs::set_libdir(libdir.c_str());

        m_pPlugin = mxs::ParserPlugin::load("pp_pg_query");

        if (!m_pPlugin)
        {
            fprintf(stderr, "Error: Could not load pp_pg_query plugin\n");
            return;
        }

        if (!m_pPlugin->setup(mxs::Parser::SqlMode::DEFAULT) || !m_pPlugin->thread_init())
        {
            fprintf(stderr, "Error: Could not setup pp_pg_query plugin\n");
            mxs::ParserPlugin::unload(m_pPlugin);
            m_pPlugin = nullptr;
            return;
        }

        m_sParser = m_pPlugin->create_parser(&PgParser::Helper::get());

        uint64_t version = 15 * 100 * 0 * 100;
        m_sParser->set_server_version(version);
    }

    ~TestParserHelper()
    {
        if (m_pPlugin)
        {
            mxs::ParserPlugin::unload(m_pPlugin);
        }
    }

    mxs::Parser* parser()
    {
        return m_sParser.get();
    }

    bool has_parser() const
    {
        return m_sParser != nullptr;
    }

    // Create a PostgreSQL Query packet (type 'Q')
    GWBUF create_query_packet(const char* sql)
    {
        return PgParser::Helper::get().create_packet(sql);
    }

private:
    mxs::ParserPlugin* m_pPlugin = nullptr;
    std::unique_ptr<mxs::Parser> m_sParser;
};

// ===== PgQueryClassifier::classify tests using real parser =====

void test_classify_select(TestParserHelper& helper)
{
    printf("Testing PgQueryClassifier::classify(SELECT)...\n");

    PgQueryClassifier classifier;
    GWBUF buffer = helper.create_query_packet("SELECT * FROM users");
    uint32_t type = classifier.classify(buffer, *helper.parser());

    TEST(PgQueryClassifier::is_read_query(type));
    TEST(!PgQueryClassifier::is_write_query(type));
    TEST((type & PgQueryClassifier::TYPE_READ) != 0);
}

void test_classify_insert(TestParserHelper& helper)
{
    printf("Testing PgQueryClassifier::classify(INSERT)...\n");

    PgQueryClassifier classifier;
    GWBUF buffer = helper.create_query_packet("INSERT INTO users (name) VALUES ('John')");
    uint32_t type = classifier.classify(buffer, *helper.parser());

    TEST(!PgQueryClassifier::is_read_query(type));
    TEST(PgQueryClassifier::is_write_query(type));
    TEST((type & PgQueryClassifier::TYPE_WRITE) != 0);
}

void test_classify_update(TestParserHelper& helper)
{
    printf("Testing PgQueryClassifier::classify(UPDATE)...\n");

    PgQueryClassifier classifier;
    GWBUF buffer = helper.create_query_packet("UPDATE users SET name = 'Jane' WHERE id = 1");
    uint32_t type = classifier.classify(buffer, *helper.parser());

    TEST(!PgQueryClassifier::is_read_query(type));
    TEST(PgQueryClassifier::is_write_query(type));
}

void test_classify_delete(TestParserHelper& helper)
{
    printf("Testing PgQueryClassifier::classify(DELETE)...\n");

    PgQueryClassifier classifier;
    GWBUF buffer = helper.create_query_packet("DELETE FROM users WHERE id = 1");
    uint32_t type = classifier.classify(buffer, *helper.parser());

    TEST(!PgQueryClassifier::is_read_query(type));
    TEST(PgQueryClassifier::is_write_query(type));
}

void test_classify_begin(TestParserHelper& helper)
{
    printf("Testing PgQueryClassifier::classify(BEGIN)...\n");

    PgQueryClassifier classifier;
    GWBUF buffer = helper.create_query_packet("BEGIN");
    uint32_t type = classifier.classify(buffer, *helper.parser());

    TEST(PgQueryClassifier::is_transaction_command(type));
    TEST((type & PgQueryClassifier::TYPE_BEGIN_TRX) != 0);
}

void test_classify_commit(TestParserHelper& helper)
{
    printf("Testing PgQueryClassifier::classify(COMMIT)...\n");

    PgQueryClassifier classifier;
    GWBUF buffer = helper.create_query_packet("COMMIT");
    uint32_t type = classifier.classify(buffer, *helper.parser());

    TEST(PgQueryClassifier::is_transaction_command(type));
    TEST((type & PgQueryClassifier::TYPE_COMMIT) != 0);
}

void test_classify_rollback(TestParserHelper& helper)
{
    printf("Testing PgQueryClassifier::classify(ROLLBACK)...\n");

    PgQueryClassifier classifier;
    GWBUF buffer = helper.create_query_packet("ROLLBACK");
    uint32_t type = classifier.classify(buffer, *helper.parser());

    TEST(PgQueryClassifier::is_transaction_command(type));
    TEST((type & PgQueryClassifier::TYPE_ROLLBACK) != 0);
}

void test_classify_create_table(TestParserHelper& helper)
{
    printf("Testing PgQueryClassifier::classify(CREATE TABLE)...\n");

    PgQueryClassifier classifier;
    GWBUF buffer = helper.create_query_packet("CREATE TABLE users (id INT PRIMARY KEY)");
    uint32_t type = classifier.classify(buffer, *helper.parser());

    TEST(!PgQueryClassifier::is_read_query(type));
    TEST(PgQueryClassifier::is_write_query(type));
}

void test_classify_create_temp_table(TestParserHelper& helper)
{
    printf("Testing PgQueryClassifier::classify(CREATE TEMP TABLE)...\n");

    PgQueryClassifier classifier;
    GWBUF buffer = helper.create_query_packet("CREATE TEMP TABLE temp_data (id INT)");
    uint32_t type = classifier.classify(buffer, *helper.parser());

    TEST(!PgQueryClassifier::is_read_query(type));
    TEST(PgQueryClassifier::is_write_query(type));
    TEST(PgQueryClassifier::creates_temporary_table(type));
    TEST((type & PgQueryClassifier::TYPE_CREATE_TMP_TABLE) != 0);
}

void test_classify_empty_buffer(TestParserHelper& helper)
{
    printf("Testing PgQueryClassifier::classify() with empty buffer...\n");

    PgQueryClassifier classifier;

    // Create an empty buffer
    uint8_t data = 0;
    GWBUF empty_buf(&data, 0);

    uint32_t type = classifier.classify(empty_buf, *helper.parser());
    TEST(type == PgQueryClassifier::TYPE_UNKNOWN);
}

void test_classify_select_for_update(TestParserHelper& helper)
{
    printf("Testing PgQueryClassifier::classify(SELECT FOR UPDATE)...\n");

    PgQueryClassifier classifier;
    GWBUF buffer = helper.create_query_packet("SELECT * FROM users FOR UPDATE");
    uint32_t type = classifier.classify(buffer, *helper.parser());

    TEST(PgQueryClassifier::is_read_query(type));
    TEST(PgQueryClassifier::is_write_query(type));
    TEST((type & PgQueryClassifier::TYPE_WRITE) != 0);
}

void test_classify_select_for_share(TestParserHelper& helper)
{
    printf("Testing PgQueryClassifier::classify(SELECT FOR SHARE)...\n");

    PgQueryClassifier classifier;
    GWBUF buffer = helper.create_query_packet("SELECT * FROM users FOR SHARE");
    uint32_t type = classifier.classify(buffer, *helper.parser());

    TEST(PgQueryClassifier::is_read_query(type));
    TEST(PgQueryClassifier::is_write_query(type));
}

void test_classify_select_for_no_key_update(TestParserHelper& helper)
{
    printf("Testing PgQueryClassifier::classify(SELECT FOR NO KEY UPDATE)...\n");

    PgQueryClassifier classifier;
    GWBUF buffer = helper.create_query_packet("SELECT * FROM users FOR NO KEY UPDATE");
    uint32_t type = classifier.classify(buffer, *helper.parser());

    TEST(PgQueryClassifier::is_read_query(type));
    TEST(PgQueryClassifier::is_write_query(type));
}

void test_classify_select_for_key_share(TestParserHelper& helper)
{
    printf("Testing PgQueryClassifier::classify(SELECT FOR KEY SHARE)...\n");

    PgQueryClassifier classifier;
    GWBUF buffer = helper.create_query_packet("SELECT * FROM users FOR KEY SHARE");
    uint32_t type = classifier.classify(buffer, *helper.parser());

    TEST(PgQueryClassifier::is_read_query(type));
    TEST(PgQueryClassifier::is_write_query(type));
}

void test_classify_modifying_cte_update(TestParserHelper& helper)
{
    printf("Testing PgQueryClassifier::classify(modifying CTE UPDATE)...\n");

    PgQueryClassifier classifier;
    GWBUF buffer = helper.create_query_packet(
        "WITH x AS (UPDATE users SET name = 'x' RETURNING *) SELECT * FROM x");
    uint32_t type = classifier.classify(buffer, *helper.parser());

    TEST(PgQueryClassifier::is_read_query(type));
    TEST(PgQueryClassifier::is_write_query(type));
}

void test_classify_modifying_cte_insert(TestParserHelper& helper)
{
    printf("Testing PgQueryClassifier::classify(modifying CTE INSERT)...\n");

    PgQueryClassifier classifier;
    GWBUF buffer = helper.create_query_packet(
        "WITH x AS (INSERT INTO users VALUES (1)) SELECT * FROM x");
    uint32_t type = classifier.classify(buffer, *helper.parser());

    TEST(PgQueryClassifier::is_read_query(type));
    TEST(PgQueryClassifier::is_write_query(type));
}

void test_classify_modifying_cte_delete(TestParserHelper& helper)
{
    printf("Testing PgQueryClassifier::classify(modifying CTE DELETE)...\n");

    PgQueryClassifier classifier;
    GWBUF buffer = helper.create_query_packet(
        "WITH x AS (DELETE FROM users) SELECT * FROM x");
    uint32_t type = classifier.classify(buffer, *helper.parser());

    TEST(PgQueryClassifier::is_read_query(type));
    TEST(PgQueryClassifier::is_write_query(type));
}

void test_classify_readonly_cte(TestParserHelper& helper)
{
    printf("Testing PgQueryClassifier::classify(read-only CTE)...\n");

    PgQueryClassifier classifier;
    GWBUF buffer = helper.create_query_packet(
        "WITH x AS (SELECT 1) SELECT * FROM x");
    uint32_t type = classifier.classify(buffer, *helper.parser());

    TEST(PgQueryClassifier::is_read_query(type));
    TEST(!PgQueryClassifier::is_write_query(type));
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

} // namespace

int main(int argc, char** argv)
{
    mxb::Log log;

    printf("=== PgQueryClassifier Unit Tests ===\n\n");

    // Create parser helper
    TestParserHelper helper;

    // Run parser-based classify tests if parser is available
    if (!helper.has_parser())
    {
        printf("Error: Parser not available, tests cannot run\n");
        return 1;
    }

    printf("=== Parser-based PgQueryClassifier::classify tests ===\n");
    test_classify_select(helper);
    test_classify_insert(helper);
    test_classify_update(helper);
    test_classify_delete(helper);
    test_classify_begin(helper);
    test_classify_commit(helper);
    test_classify_rollback(helper);
    test_classify_create_table(helper);
    test_classify_create_temp_table(helper);
    test_classify_empty_buffer(helper);
    test_classify_select_for_update(helper);
    test_classify_select_for_share(helper);
    test_classify_select_for_no_key_update(helper);
    test_classify_select_for_key_share(helper);
    test_classify_modifying_cte_update(helper);
    test_classify_modifying_cte_insert(helper);
    test_classify_modifying_cte_delete(helper);
    test_classify_readonly_cte(helper);
    printf("\n");

    printf("=== Query type check tests ===\n");
    // Query type check tests
    test_is_read_query();
    test_is_write_query();
    test_is_transaction_command();
    test_creates_temporary_table();

    printf("\n=== String conversion tests ===\n");
    // String conversion tests
    test_query_type_to_string();
    test_target_to_string();

    printf("\n=== Classifier method tests ===\n");
    // Classifier method tests
    test_classifier_is_read_query();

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
