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
#include <fstream>
#include <sstream>
#include <string>
#include <vector>
#include <maxbase/log.hh>
#include <maxbase/alloc.hh>
#include <maxscale/parser.hh>
#include <maxscale/paths.hh>
#include "../../../protocol/Postgres/pgparser.hh"

// Include postgresprotocol for Parse packet creation helpers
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

    // Create a PostgreSQL Parse packet (type 'P')
    GWBUF create_parse_packet(const char* stmt_name, const char* sql)
    {
        size_t name_len = strlen(stmt_name) + 1;
        size_t sql_len = strlen(sql) + 1;
        size_t total_len = 1 + 4 + name_len + sql_len + 2; // cmd + len + name + sql + param_count

        GWBUF buf(total_len);
        uint8_t* ptr = buf.data();
        *ptr++ = 'P';
        ptr += pg::set_uint32(ptr, total_len - 1);
        ptr += pg::set_string(ptr, stmt_name);
        ptr += pg::set_string(ptr, sql);
        pg::set_uint16(ptr, 0); // 0 parameter types
        return buf;
    }

private:
    mxs::ParserPlugin* m_pPlugin = nullptr;
    std::unique_ptr<mxs::Parser> m_sParser;
};

// Expected entry parsed from .expected file
struct ExpectedEntry
{
    std::string sql;
    uint32_t type_mask;
    bool has_tmp_table;
};

// Parse type mask string like "sql::TYPE_READ|sql::TYPE_WRITE" into uint32_t
uint32_t parse_type_mask(const std::string& s)
{
    uint32_t mask = 0;
    std::stringstream ss(s);
    std::string token;
    while (std::getline(ss, token, '|'))
    {
        // Trim whitespace
        size_t start = token.find_first_not_of(" \t");
        size_t end = token.find_last_not_of(" \t");
        if (start == std::string::npos)
        {
            continue;
        }
        std::string part = token.substr(start, end - start + 1);
        if (part == "sql::TYPE_READ")
        {
            mask |= PgQueryClassifier::TYPE_READ;
        }
        else if (part == "sql::TYPE_WRITE")
        {
            mask |= PgQueryClassifier::TYPE_WRITE;
        }
        else if (part == "sql::TYPE_BEGIN_TRX")
        {
            mask |= PgQueryClassifier::TYPE_BEGIN_TRX;
        }
        else if (part == "sql::TYPE_COMMIT")
        {
            mask |= PgQueryClassifier::TYPE_COMMIT;
        }
        else if (part == "sql::TYPE_ROLLBACK")
        {
            mask |= PgQueryClassifier::TYPE_ROLLBACK;
        }
        else if (part == "sql::TYPE_CREATE_TMP_TABLE")
        {
            mask |= PgQueryClassifier::TYPE_CREATE_TMP_TABLE;
        }
    }
    return mask;
}

std::vector<ExpectedEntry> parse_expected_file(const std::string& filename)
{
    std::vector<ExpectedEntry> entries;
    std::ifstream file(filename);
    if (!file)
    {
        printf("Error: Cannot open expected file: %s\n", filename.c_str());
        return entries;
    }

    std::string line;
    ExpectedEntry current;
    bool in_entry = false;

    while (std::getline(file, line))
    {
        if (line.substr(0, 5) == "SQL: ")
        {
            if (in_entry)
            {
                entries.push_back(current);
            }
            current.sql = line.substr(5);
            current.type_mask = 0;
            current.has_tmp_table = false;
            in_entry = true;
        }
        else if (line.substr(0, 10) == "TypeMask: ")
        {
            current.type_mask = parse_type_mask(line.substr(10));
        }
        else if (line.substr(0, 10) == "Tables: " && in_entry)
        {
            // Detect temp table from tables line (not in expected, but we check separately)
        }
        else if (line == "---")
        {
            if (in_entry)
            {
                entries.push_back(current);
                in_entry = false;
            }
        }
    }

    if (in_entry)
    {
        entries.push_back(current);
    }

    return entries;
}

// ===== PgQueryClassifier::classify tests using real parser =====

void test_classify_from_file(TestParserHelper& helper, const std::string& sql_file,
                             const std::string& expected_file)
{
    printf("Testing PgQueryClassifier::classify from %s...\n", sql_file.c_str());

    auto expected_entries = parse_expected_file(expected_file);
    if (expected_entries.empty())
    {
        printf("Error: No expected entries found in %s\n", expected_file.c_str());
        fails++;
        return;
    }

    for (const auto& entry : expected_entries)
    {
        PgQueryClassifier classifier;
        GWBUF buffer = helper.create_query_packet(entry.sql.c_str());
        uint32_t actual_type = classifier.classify(buffer, *helper.parser());

        if (actual_type != entry.type_mask)
        {
            fails++;
            printf("FAIL: SQL '%s'\n", entry.sql.c_str());
            printf("      Expected type_mask: 0x%08x\n", entry.type_mask);
            printf("      Actual type_mask:   0x%08x\n", actual_type);
        }
    }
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

void test_is_session_write_query()
{
    printf("Testing is_session_write_query()...\n");

    TEST(PgQueryClassifier::is_session_write_query(PgQueryClassifier::TYPE_SESSION_WRITE));
    TEST(!PgQueryClassifier::is_session_write_query(PgQueryClassifier::TYPE_READ));
    TEST(!PgQueryClassifier::is_session_write_query(PgQueryClassifier::TYPE_WRITE));
    TEST(!PgQueryClassifier::is_session_write_query(PgQueryClassifier::TYPE_UNKNOWN));

    // Combined type
    TEST(PgQueryClassifier::is_session_write_query(PgQueryClassifier::TYPE_READ | PgQueryClassifier::TYPE_SESSION_WRITE));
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

// ===== get_table_names tests =====

void test_get_table_names_create_temp_table(TestParserHelper& helper)
{
    printf("Testing get_table_names() for CREATE TEMP TABLE...\n");

    GWBUF buf = helper.create_query_packet("CREATE TEMP TABLE tmp_foo (id INT PRIMARY KEY)");
    PgQueryClassifier classifier;
    auto table_names = classifier.get_table_names(buf, *helper.parser());

    TEST(table_names.size() == 1);
    if (table_names.size() == 1)
    {
        TEST(std::string(table_names[0].table) == "tmp_foo");
    }
}

void test_get_table_names_select(TestParserHelper& helper)
{
    printf("Testing get_table_names() for SELECT...\n");

    GWBUF buf = helper.create_query_packet("SELECT * FROM tmp_foo, bar");
    PgQueryClassifier classifier;
    auto table_names = classifier.get_table_names(buf, *helper.parser());

    TEST(table_names.size() == 2);
    if (table_names.size() == 2)
    {
        TEST(std::string(table_names[0].table) == "tmp_foo" || std::string(table_names[1].table) == "tmp_foo");
        TEST(std::string(table_names[0].table) == "bar" || std::string(table_names[1].table) == "bar");
    }
}

void test_get_table_names_drop_table(TestParserHelper& helper)
{
    printf("Testing get_table_names() for DROP TABLE...\n");

    GWBUF buf = helper.create_query_packet("DROP TABLE tmp_foo");
    PgQueryClassifier classifier;
    auto table_names = classifier.get_table_names(buf, *helper.parser());

    TEST(table_names.size() == 1);
    if (table_names.size() == 1)
    {
        TEST(std::string(table_names[0].table) == "tmp_foo");
    }
}

void test_get_table_names_create_temp_table_as(TestParserHelper& helper)
{
    printf("Testing get_table_names() for CREATE TEMP TABLE AS...\n");

    GWBUF buf = helper.create_query_packet("CREATE TEMP TABLE tmp_dest AS SELECT * FROM src");
    PgQueryClassifier classifier;
    auto table_names = classifier.get_table_names(buf, *helper.parser());

    // Should extract both target and source tables
    TEST(table_names.size() == 2);
    if (table_names.size() == 2)
    {
        bool has_tmp_dest = false;
        bool has_src = false;
        for (const auto& tn : table_names)
        {
            if (std::string(tn.table) == "tmp_dest")
                has_tmp_dest = true;
            if (std::string(tn.table) == "src")
                has_src = true;
        }
        TEST(has_tmp_dest);
        TEST(has_src);
    }
}

// ===== get_operation tests =====

void test_get_operation_drop_table(TestParserHelper& helper)
{
    printf("Testing get_operation() for DROP TABLE...\n");

    GWBUF buf = helper.create_query_packet("DROP TABLE tmp_foo");
    auto op = PgQueryClassifier::get_operation(buf, *helper.parser());

    TEST(op == mxs::sql::OP_DROP_TABLE);
}

void test_get_operation_create_table(TestParserHelper& helper)
{
    printf("Testing get_operation() for CREATE TABLE...\n");

    GWBUF buf = helper.create_query_packet("CREATE TEMP TABLE tmp_foo (id INT)");
    auto op = PgQueryClassifier::get_operation(buf, *helper.parser());

    TEST(op == mxs::sql::OP_CREATE_TABLE);
}

// ===== Parse message classification tests =====

void test_parse_classify_select(TestParserHelper& helper)
{
    printf("Testing Parse packet classification for SELECT...\n");

    PgQueryClassifier classifier;
    GWBUF buf = helper.create_parse_packet("", "SELECT 1");
    uint32_t type = classifier.classify(buf, *helper.parser());

    TEST(type == PgQueryClassifier::TYPE_READ);
}

void test_parse_classify_insert(TestParserHelper& helper)
{
    printf("Testing Parse packet classification for INSERT...\n");

    PgQueryClassifier classifier;
    GWBUF buf = helper.create_parse_packet("", "INSERT INTO t VALUES (1)");
    uint32_t type = classifier.classify(buf, *helper.parser());

    TEST(type == PgQueryClassifier::TYPE_WRITE);
}

void test_parse_classify_update(TestParserHelper& helper)
{
    printf("Testing Parse packet classification for UPDATE...\n");

    PgQueryClassifier classifier;
    GWBUF buf = helper.create_parse_packet("stmt1", "UPDATE t SET x = 1");
    uint32_t type = classifier.classify(buf, *helper.parser());

    TEST(type == PgQueryClassifier::TYPE_WRITE);
}

void test_parse_classify_delete(TestParserHelper& helper)
{
    printf("Testing Parse packet classification for DELETE...\n");

    PgQueryClassifier classifier;
    GWBUF buf = helper.create_parse_packet("", "DELETE FROM t WHERE id = 1");
    uint32_t type = classifier.classify(buf, *helper.parser());

    TEST(type == PgQueryClassifier::TYPE_WRITE);
}

void test_parse_classify_begin(TestParserHelper& helper)
{
    printf("Testing Parse packet classification for BEGIN...\n");

    PgQueryClassifier classifier;
    GWBUF buf = helper.create_parse_packet("", "BEGIN");
    uint32_t type = classifier.classify(buf, *helper.parser());

    TEST(type == PgQueryClassifier::TYPE_BEGIN_TRX);
}

void test_parse_classify_set(TestParserHelper& helper)
{
    printf("Testing Parse packet classification for SET...\n");

    PgQueryClassifier classifier;
    GWBUF buf = helper.create_parse_packet("", "SET search_path = public");
    uint32_t type = classifier.classify(buf, *helper.parser());

    // SET should be classified as session write or at least write
    TEST((type & PgQueryClassifier::TYPE_SESSION_WRITE) != 0 || (type & PgQueryClassifier::TYPE_WRITE) != 0);
}

void test_parse_classify_empty_buffer(TestParserHelper& helper)
{
    printf("Testing Parse packet classification with empty buffer...\n");

    PgQueryClassifier classifier;
    uint8_t data = 0;
    GWBUF empty_buf(&data, 0);

    uint32_t type = classifier.classify(empty_buf, *helper.parser());
    TEST(type == PgQueryClassifier::TYPE_UNKNOWN);
}

void test_parse_get_sql(TestParserHelper& helper)
{
    printf("Testing pg::get_sql() for Parse packet...\n");

    GWBUF buf = helper.create_parse_packet("stmt_name", "SELECT * FROM foo");
    auto sql = pg::get_sql(buf);

    TEST(std::string(sql) == "SELECT * FROM foo");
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
    std::string test_dir = "/workspaces/maxscale/server/modules/parser_plugin/test/postgres";
    test_classify_from_file(helper,
                            test_dir + "/test_pgqueryclassifier.sql",
                            test_dir + "/expected/test_pgqueryclassifier.expected");
    test_classify_empty_buffer(helper);
    printf("\n");

    printf("=== Query type check tests ===\n");
    // Query type check tests
    test_is_read_query();
    test_is_write_query();
    test_is_transaction_command();
    test_creates_temporary_table();
    test_is_session_write_query();

    printf("\n=== String conversion tests ===\n");
    // String conversion tests
    test_query_type_to_string();
    test_target_to_string();

    printf("\n=== Classifier method tests ===\n");
    // Classifier method tests
    test_classifier_is_read_query();

    printf("\n=== get_table_names tests ===\n");
    test_get_table_names_create_temp_table(helper);
    test_get_table_names_select(helper);
    test_get_table_names_drop_table(helper);
    test_get_table_names_create_temp_table_as(helper);

    printf("\n=== get_operation tests ===\n");
    test_get_operation_drop_table(helper);
    test_get_operation_create_table(helper);

    printf("\n=== Parse packet classification tests ===\n");
    test_parse_classify_select(helper);
    test_parse_classify_insert(helper);
    test_parse_classify_update(helper);
    test_parse_classify_delete(helper);
    test_parse_classify_begin(helper);
    test_parse_classify_set(helper);
    test_parse_classify_empty_buffer(helper);
    test_parse_get_sql(helper);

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
