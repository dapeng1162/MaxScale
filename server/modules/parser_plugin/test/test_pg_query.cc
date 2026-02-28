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

#include <maxbase/assert.hh>
#include <maxscale/log.hh>
#include <maxscale/parser.hh>
#include <maxscale/paths.hh>
#include "../../protocol/Postgres/pgparser.hh"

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
            oss << " " << t;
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
            oss << " " << f;
        }
    }
    oss << "\n";

    return oss.str();
}

vector<string> read_lines(const string& filename)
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

    while (getline(file, line))
    {
        // Remove trailing whitespace and CR
        line.erase(line.find_last_not_of("\r") + 1);

        if (line == "---")
        {
            if (!current.sql.empty())
            {
                results.push_back(current);
                current = TestResult{};
            }
        }
        else if (line.rfind("SQL: ", 0) == 0)
        {
            current.sql = line.substr(5);
        }
        else if (line.rfind("Operation: ", 0) == 0)
        {
            current.operation = line.substr(11);
        }
        else if (line.rfind("TypeMask: ", 0) == 0)
        {
            current.type_mask = line.substr(10);
        }
        else if (line.rfind("Tables:", 0) == 0)
        {
            string rest = line.substr(7);
            // Parse space-separated table names
            istringstream iss(rest);
            string t;
            while (iss >> t)
            {
                if (t != "(none)")
                {
                    current.tables.push_back(t);
                }
            }
        }
        else if (line.rfind("Functions:", 0) == 0)
        {
            string rest = line.substr(10);
            istringstream iss(rest);
            string f;
            while (iss >> f)
            {
                if (f != "(none)")
                {
                    current.functions.push_back(f);
                }
            }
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
    cout << "Usage: " << prog << " [options] <input.sql>\n"
         << "Options:\n"
         << "  -c          Compare mode: compare results with expected file\n"
         << "  -r          Record mode: record results to output file\n"
         << "  -e <file>   Expected results file (for compare mode)\n"
         << "  -o <file>   Output results file (for record mode)\n"
         << "  -l <dir>    Plugin library directory\n"
         << "  -h          Show this help\n";
}

int main(int argc, char** argv)
{
    bool compare_mode = false;
    bool record_mode = false;
    string expected_file;
    string output_file;
    string input_file;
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
            input_file = arg;
        }
    }

    if (input_file.empty())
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

    if (compare_mode && expected_file.empty())
    {
        cerr << "Error: Compare mode requires expected file (-e)" << endl;
        return 1;
    }

    if (record_mode && output_file.empty())
    {
        // Default output file for record mode
        output_file = input_file + ".out";
    }

    try
    {
        PgQueryTester tester(libdir.empty() ? nullptr : libdir.c_str());

        vector<string> sql_lines = read_lines(input_file);
        vector<TestResult> results;

        for (const auto& sql : sql_lines)
        {
            results.push_back(tester.test(sql));
        }

        if (record_mode)
        {
            write_results(output_file, results);
            cout << "Results recorded to: " << output_file << endl;
            cout << "Processed " << results.size() << " statements" << endl;
            return 0;
        }
        else if (compare_mode)
        {
            vector<TestResult> expected = parse_expected(expected_file);
            int errors = compare_results(results, expected);

            if (errors == 0)
            {
                cout << "All " << results.size() << " tests passed!" << endl;
                return 0;
            }
            else
            {
                cerr << errors << " test(s) failed" << endl;
                return 1;
            }
        }
        else
        {
            // Default: just print results
            for (const auto& r : results)
            {
                cout << format_result(r);
                cout << "---" << endl;
            }
            return 0;
        }
    }
    catch (const exception& e)
    {
        cerr << "Error: " << e.what() << endl;
        return 1;
    }
}
