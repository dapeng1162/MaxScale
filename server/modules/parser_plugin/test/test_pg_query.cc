/*
 * Copyright (c) 2023 MariaDB plc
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

#include <algorithm>
#include <fstream>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>
#include <sys/stat.h>

#include <maxbase/assert.hh>
#include <maxscale/log.hh>
#include <maxscale/parser.hh>
#include <maxscale/paths.hh>
#include "../../protocol/Postgres/pgparser.hh"
#include "testreader.hh"

using namespace std;

struct TestResult {
    string sql;
    string operation;
    string type_mask;
    vector<string> tables;
    vector<string> functions;
};

class PgQueryTester
{
public:
    PgQueryTester(const char* libdir_override = nullptr)
    {
        mxs::set_datadir("/tmp");
        mxs::set_langdir(".");
        mxs::set_process_datadir("/tmp");

        if (!mxs_log_init(NULL, ".", MXB_LOG_TARGET_DEFAULT))
        {
            throw runtime_error("Failed to initialize the log");
        }

        m_pPlugin = load_plugin("pp_pg_query", libdir_override);

        if (!m_pPlugin)
        {
            throw runtime_error("Failed to load pp_pg_query");
        }

        m_sParser = m_pPlugin->create_parser(&PgParser::Helper::get());

        uint64_t version = 15 * 100 * 0 * 100;
        m_sParser->set_server_version(version);
    }

    ~PgQueryTester()
    {
        if (m_pPlugin)
        {
            mxs::ParserPlugin::unload(m_pPlugin);
        }
    }

    TestResult test(const string& sql)
    {
        TestResult result;
        result.sql = sql;

        GWBUF buffer = PgParser::Helper::get().create_packet(sql);

        // Get operation
        auto op = m_sParser->get_operation(buffer);
        result.operation = mxs::sql::to_string(op);

        // Get type mask
        auto type_mask = m_sParser->get_type_mask(buffer);
        result.type_mask = mxs::Parser::type_mask_to_string(type_mask);

        // Get table names
        auto table_names = m_sParser->get_table_names(buffer);
        for (const auto& tn : table_names)
        {
            result.tables.push_back(tn.to_string());
        }

        // Get function info
        const mxs::Parser::FunctionInfo* funcs = nullptr;
        size_t n_funcs = 0;
        m_sParser->get_function_info(buffer, &funcs, &n_funcs);
        for (size_t i = 0; i < n_funcs; ++i)
        {
            result.functions.push_back(string(funcs[i].name));
        }

        return result;
    }

private:
    mxs::ParserPlugin* load_plugin(const char* name, const char* libdir_override = nullptr)
    {
        if (libdir_override)
        {
            mxs::set_libdir(libdir_override);
        }
        else
        {
            string libdir = "../" + string(name);
            mxs::set_libdir(libdir.c_str());
        }
        mxs::ParserPlugin* pPlugin = mxs::ParserPlugin::load(name);

        if (pPlugin)
        {
            if (!pPlugin->setup(mxs::Parser::SqlMode::DEFAULT) || !pPlugin->thread_init())
            {
                cerr << "error: Could not setup or init plugin " << name << "." << endl;
                mxs::ParserPlugin::unload(pPlugin);
                pPlugin = nullptr;
            }
        }
        else
        {
            cerr << "error: Could not load plugin " << name << "." << endl;
        }

        return pPlugin;
    }

    mxs::ParserPlugin* m_pPlugin = nullptr;
    unique_ptr<mxs::Parser> m_sParser;
};

string format_result(const TestResult& result)
{
    ostringstream oss;
    oss << "SQL: " << result.sql << "\n";
    oss << "Operation: " << result.operation << "\n";
    oss << "TypeMask: " << result.type_mask << "\n";

    oss << "Tables:";
    if (result.tables.empty())
    {
        oss << " (none)";
    }
    else
    {
        for (const auto& t : result.tables)
        {
            if (t.find(' ') != string::npos)
            {
                oss << " \"" << t << "\"";
            }
            else
            {
                oss << " " << t;
            }
        }
    }
    oss << "\n";

    oss << "Functions:";
    if (result.functions.empty())
    {
        oss << " (none)";
    }
    else
    {
        for (const auto& f : result.functions)
        {
            if (f.find(' ') != string::npos)
            {
                oss << " \"" << f << "\"";
            }
            else
            {
                oss << " " << f;
            }
        }
    }
    oss << "\n";

    return oss.str();
}

vector<string> read_lines_raw(const string& filename)
{
    vector<string> lines;
    ifstream file(filename);
    string line;

    while (getline(file, line))
    {
        // Remove trailing whitespace
        line.erase(line.find_last_not_of(" \t\r\n") + 1);
        if (!line.empty())
        {
            lines.push_back(line);
        }
    }

    return lines;
}

vector<string> read_statements(const string& filename)
{
    vector<string> statements;
    ifstream file(filename);

    maxscale::TestReader reader(maxscale::TestReader::Expect::POSTGRES, file);

    string stmt;
    while (reader.get_statement(stmt) == maxscale::TestReader::RESULT_STMT)
    {
        statements.push_back(stmt);
    }

    // Fallback: TestReader drops any trailing statement without a terminator
    // (e.g. files with no semicolons). In that case, fall back to raw lines.
    if (statements.empty())
    {
        statements = read_lines_raw(filename);
    }

    return statements;
}

void write_results(const string& filename, const vector<TestResult>& results)
{
    ofstream file(filename);
    for (const auto& r : results)
    {
        file << format_result(r);
        file << "---\n";
    }
}

vector<TestResult> parse_expected(const string& filename)
{
    vector<TestResult> results;
    ifstream file(filename);
    string line;
    TestResult current;
    enum State { NONE, SQL, TABLES, FUNCTIONS } state = NONE;

    while (getline(file, line))
    {
        // Remove trailing CR
        if (!line.empty() && line.back() == '\r')
        {
            line.pop_back();
        }

        if (line == "---")
        {
            if (!current.sql.empty())
            {
                results.push_back(current);
                current = TestResult{};
            }
            state = NONE;
        }
        else if (line.rfind("SQL: ", 0) == 0)
        {
            current.sql = line.substr(5);
            state = SQL;
        }
        else if (line.rfind("Operation: ", 0) == 0)
        {
            current.operation = line.substr(11);
            state = NONE;
        }
        else if (line.rfind("TypeMask: ", 0) == 0)
        {
            current.type_mask = line.substr(10);
            state = NONE;
        }
        else if (line.rfind("Tables:", 0) == 0)
        {
            string rest = line.substr(7);
            // Parse space-separated table names, respecting double quotes
            size_t pos = 0;
            while (pos < rest.size())
            {
                while (pos < rest.size() && isspace(rest[pos])) pos++;
                if (pos >= rest.size()) break;
                string t;
                if (rest[pos] == '"')
                {
                    pos++;
                    while (pos < rest.size() && rest[pos] != '"')
                    {
                        t += rest[pos++];
                    }
                    if (pos < rest.size()) pos++;
                }
                else
                {
                    while (pos < rest.size() && !isspace(rest[pos]))
                    {
                        t += rest[pos++];
                    }
                }
                if (!t.empty() && t != "(none)")
                {
                    current.tables.push_back(t);
                }
            }
            state = TABLES;
        }
        else if (line.rfind("Functions:", 0) == 0)
        {
            string rest = line.substr(10);
            // Parse space-separated function names, respecting double quotes
            size_t pos = 0;
            while (pos < rest.size())
            {
                while (pos < rest.size() && isspace(rest[pos])) pos++;
                if (pos >= rest.size()) break;
                string f;
                if (rest[pos] == '"')
                {
                    pos++;
                    while (pos < rest.size() && rest[pos] != '"')
                    {
                        f += rest[pos++];
                    }
                    if (pos < rest.size()) pos++;
                }
                else
                {
                    while (pos < rest.size() && !isspace(rest[pos]))
                    {
                        f += rest[pos++];
                    }
                }
                if (!f.empty() && f != "(none)")
                {
                    current.functions.push_back(f);
                }
            }
            state = FUNCTIONS;
        }
        else if (state == SQL)
        {
            // Continuation of multi-line SQL
            current.sql += "\n" + line;
        }
    }

    if (!current.sql.empty())
    {
        results.push_back(current);
    }

    return results;
}

int compare_results(const vector<TestResult>& actual, const vector<TestResult>& expected)
{
    int errors = 0;

    if (actual.size() != expected.size())
    {
        cerr << "Error: Number of results mismatch. Actual: " << actual.size()
             << ", Expected: " << expected.size() << endl;
        errors++;
        return errors;
    }

    for (size_t i = 0; i < actual.size(); ++i)
    {
        const auto& a = actual[i];
        const auto& e = expected[i];

        if (a.sql != e.sql)
        {
            cerr << "Error[" << i << "]: SQL mismatch" << endl;
            cerr << "  Actual:   " << a.sql << endl;
            cerr << "  Expected: " << e.sql << endl;
            errors++;
        }

        if (a.operation != e.operation)
        {
            cerr << "Error[" << i << "]: Operation mismatch for: " << a.sql << endl;
            cerr << "  Actual:   " << a.operation << endl;
            cerr << "  Expected: " << e.operation << endl;
            errors++;
        }

        if (a.type_mask != e.type_mask)
        {
            cerr << "Error[" << i << "]: TypeMask mismatch for: " << a.sql << endl;
            cerr << "  Actual:   " << a.type_mask << endl;
            cerr << "  Expected: " << e.type_mask << endl;
            errors++;
        }

        if (a.tables != e.tables)
        {
            cerr << "Error[" << i << "]: Tables mismatch for: " << a.sql << endl;
            cerr << "  Actual:   ";
            for (const auto& t : a.tables) cerr << t << " ";
            cerr << endl;
            cerr << "  Expected: ";
            for (const auto& t : e.tables) cerr << t << " ";
            cerr << endl;
            errors++;
        }

        if (a.functions != e.functions)
        {
            cerr << "Error[" << i << "]: Functions mismatch for: " << a.sql << endl;
            cerr << "  Actual:   ";
            for (const auto& f : a.functions) cerr << f << " ";
            cerr << endl;
            cerr << "  Expected: ";
            for (const auto& f : e.functions) cerr << f << " ";
            cerr << endl;
            errors++;
        }
    }

    return errors;
}

void print_usage(const char* prog)
{
    cout << "Usage: " << prog << " [options] <input.sql> [<input2.sql> ...]\n"
         << "Options:\n"
         << "  -c          Compare mode: compare results with expected file(s)\n"
         << "  -r          Record mode: record results to output file(s)\n"
         << "  -e <file>   Expected results file (for compare mode, single file)\n"
         << "  -o <file|dir> Output results file (single) or directory (batch)\n"
         << "  -l <dir>    Plugin library directory\n"
         << "  -h          Show this help\n";
}

int main(int argc, char** argv)
{
    bool compare_mode = false;
    bool record_mode = false;
    string expected_file;
    string output_file;
    vector<string> input_files;
    string libdir;

    // Parse arguments
    for (int i = 1; i < argc; ++i)
    {
        string arg = argv[i];

        if (arg == "-c")
        {
            compare_mode = true;
        }
        else if (arg == "-r")
        {
            record_mode = true;
        }
        else if (arg == "-e" && i + 1 < argc)
        {
            expected_file = argv[++i];
        }
        else if (arg == "-o" && i + 1 < argc)
        {
            output_file = argv[++i];
        }
        else if (arg == "-l" && i + 1 < argc)
        {
            libdir = argv[++i];
        }
        else if (arg == "-h")
        {
            print_usage(argv[0]);
            return 0;
        }
        else if (arg[0] != '-')
        {
            input_files.push_back(arg);
        }
    }

    if (input_files.empty())
    {
        cerr << "Error: No input file specified" << endl;
        print_usage(argv[0]);
        return 1;
    }

    if (compare_mode && record_mode)
    {
        cerr << "Error: Cannot use both compare (-c) and record (-r) modes" << endl;
        return 1;
    }

    if (compare_mode && expected_file.empty() && input_files.size() > 1)
    {
        cerr << "Error: Compare mode with multiple files requires explicit -e per file, "
             << "or use single file input" << endl;
        return 1;
    }

    // Determine if output_file is a directory (for batch record mode)
    bool output_is_dir = false;
    if (record_mode && !output_file.empty())
    {
        struct stat st;
        if (stat(output_file.c_str(), &st) == 0 && S_ISDIR(st.st_mode))
        {
            output_is_dir = true;
        }
    }

    try
    {
        PgQueryTester tester(libdir.empty() ? nullptr : libdir.c_str());
        int total_errors = 0;
        size_t total_statements = 0;

        for (const auto& input_file : input_files)
        {
            vector<string> sql_lines = read_statements(input_file);
            vector<TestResult> results;

            for (const auto& sql : sql_lines)
            {
                results.push_back(tester.test(sql));
            }

            if (record_mode)
            {
                string out_path;
                if (output_is_dir)
                {
                    // Output to directory: <dir>/<basename>.expected
                    size_t pos = input_file.find_last_of("/\\");
                    string basename = (pos == string::npos) ? input_file : input_file.substr(pos + 1);
                    // Remove .sql extension and add .expected
                    if (basename.size() > 4 && basename.substr(basename.size() - 4) == ".sql")
                    {
                        basename = basename.substr(0, basename.size() - 4);
                    }
                    out_path = output_file + "/" + basename + ".expected";
                }
                else if (!output_file.empty())
                {
                    out_path = output_file;
                }
                else
                {
                    out_path = input_file + ".out";
                }
                write_results(out_path, results);
                cout << "Results recorded to: " << out_path << endl;
                total_statements += results.size();
            }
            else if (compare_mode)
            {
                string exp_path = expected_file.empty()
                    ? (input_file.substr(0, input_file.find_last_of('.')) + ".expected")
                    : expected_file;
                vector<TestResult> expected = parse_expected(exp_path);
                int errors = compare_results(results, expected);
                total_errors += errors;
                total_statements += results.size();
            }
            else
            {
                // Default: just print results
                for (const auto& r : results)
                {
                    cout << format_result(r);
                    cout << "---" << endl;
                }
            }
        }

        if (record_mode)
        {
            cout << "Processed " << total_statements << " statements across "
                 << input_files.size() << " file(s)" << endl;
            return 0;
        }
        else if (compare_mode)
        {
            if (total_errors == 0)
            {
                cout << "All " << total_statements << " tests passed across "
                     << input_files.size() << " file(s)!" << endl;
                return 0;
            }
            else
            {
                cerr << total_errors << " test(s) failed across "
                     << input_files.size() << " file(s)" << endl;
                return 1;
            }
        }
        return 0;
    }
    catch (const exception& e)
    {
        cerr << "Error: " << e.what() << endl;
        return 1;
    }
}
