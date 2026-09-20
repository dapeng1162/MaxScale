#pragma once

#include <maxtest/testconnections.hh>

#include <chrono>
#include <cctype>
#include <cstdint>
#include <exception>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>

namespace mem0::test::graph_write
{
constexpr std::string_view GRAPH_NAME = "mem0_graph";
constexpr std::string_view SUPERUSER_NAME = "mem0it_maxscale";

inline std::string sql_quote(std::string_view value)
{
    std::string quoted;
    quoted.reserve(value.size() + 2);
    quoted.push_back('\'');
    for (char ch : value)
    {
        if (ch == '\'')
        {
            quoted.push_back('\'');
        }
        quoted.push_back(ch);
    }
    quoted.push_back('\'');
    return quoted;
}

inline std::string sql_identifier_quote(std::string_view value)
{
    std::string quoted;
    quoted.reserve(value.size() + 2);
    quoted.push_back('"');
    for (char ch : value)
    {
        if (ch == '"')
        {
            quoted.push_back('"');
        }
        quoted.push_back(ch);
    }
    quoted.push_back('"');
    return quoted;
}

inline std::string trim_copy(std::string_view value)
{
    size_t begin = 0;
    size_t end = value.size();

    while (begin < end && std::isspace(static_cast<unsigned char>(value[begin])))
    {
        ++begin;
    }
    while (end > begin && std::isspace(static_cast<unsigned char>(value[end - 1])))
    {
        --end;
    }

    return std::string(value.substr(begin, end - begin));
}

inline std::string superuser_conninfo(std::string_view db = "test")
{
    return "postgresql://" + std::string(SUPERUSER_NAME) + "@/" + std::string(db);
}

inline std::string psql_shell_command(const std::string& conninfo, const std::string& sql, bool tuples_only = false)
{
    std::ostringstream cmd;
    cmd << "psql '" << conninfo << "' -X -q -v ON_ERROR_STOP=1";
    if (tuples_only)
    {
        cmd << " -A -t";
    }
    cmd << " <<'SQL'\n";
    cmd << sql << '\n';
    cmd << "SQL";
    return cmd.str();
}

inline bool run_psql(TestConnections& test,
                     const std::string& conninfo,
                     const std::string& sql,
                     std::string* error_out = nullptr,
                     bool tuples_only = false)
{
    auto res = test.run_shell_cmd_output(psql_shell_command(conninfo, sql, tuples_only), sql);
    if (res.rc != 0)
    {
        if (error_out)
        {
            *error_out = trim_copy(res.output);
        }
        return false;
    }
    return true;
}

inline bool role_has_setting(TestConnections& test,
                             std::string_view role_name,
                             std::string_view setting,
                             std::string* error_out = nullptr)
{
    const auto sql = "SELECT EXISTS ("
                     "SELECT 1 FROM pg_roles "
                     "WHERE rolname = " + sql_quote(role_name)
                     + " AND rolconfig IS NOT NULL "
                       "AND "
                       + sql_quote(setting) + " = ANY(rolconfig)"
                       ")::int;";

    auto res = test.run_shell_cmd_output(psql_shell_command(superuser_conninfo(), sql, true), sql);
    if (res.rc != 0)
    {
        if (error_out)
        {
            *error_out = trim_copy(res.output);
        }
        return false;
    }

    return trim_copy(res.output) == "1";
}

inline bool ensure_role_setting(TestConnections& test,
                                std::string_view role_name,
                                std::string_view setting,
                                std::string* error_out = nullptr)
{
    std::string lookup_error;
    auto has_setting = role_has_setting(test, role_name, setting, &lookup_error);
    if (!lookup_error.empty())
    {
        if (error_out)
        {
            *error_out = lookup_error;
        }
        return false;
    }

    if (has_setting)
    {
        return true;
    }

    return run_psql(test,
                    superuser_conninfo(),
                    "ALTER ROLE " + sql_identifier_quote(role_name) + " SET " + std::string(setting) + ";",
                    error_out);
}

inline bool provision_age_graph(TestConnections& test,
                                std::string_view backend_user,
                                std::string* error_out = nullptr)
{
    if (!ensure_role_setting(test, backend_user, "session_preload_libraries = 'age'", error_out))
    {
        return false;
    }

    if (!ensure_role_setting(test, SUPERUSER_NAME, "session_preload_libraries = 'age'", error_out))
    {
        return false;
    }

    if (!ensure_role_setting(test, SUPERUSER_NAME, "search_path = ag_catalog, public", error_out))
    {
        return false;
    }

    const auto sql = std::string("CREATE EXTENSION IF NOT EXISTS age;")
                     + "SET search_path = ag_catalog, public;"
                     + "DO $$"
                     + "BEGIN"
                     + "    IF NOT EXISTS (SELECT 1 FROM ag_catalog.ag_graph WHERE name = "
                     + sql_quote(GRAPH_NAME)
                     + ") THEN"
                     + "        PERFORM ag_catalog.create_graph(" + sql_quote(GRAPH_NAME) + ");"
                     + "    END IF;"
                     + "END;"
                     + "$$;"
                     // Pre-create the single label used by the G1 graph-write path so
                     // the backend user only needs DML on an existing graph table.
                     + "SELECT * FROM ag_catalog.cypher(" + sql_quote(GRAPH_NAME)
                     + ", $$"
                       "MERGE (n:Mem0GraphEntry {memory_id: '__mem0_graph_bootstrap__'}) "
                       "SET n.memory = '__mem0_graph_bootstrap__' "
                       "RETURN n.memory_id AS memory_id"
                       "$$) AS (memory_id agtype);"
                     + "SELECT * FROM ag_catalog.cypher(" + sql_quote(GRAPH_NAME)
                     + ", $$"
                       "MATCH (n:Mem0GraphEntry {memory_id: '__mem0_graph_bootstrap__'}) "
                       "DELETE n "
                       "RETURN 1 AS deleted"
                       "$$) AS (deleted agtype);"
                     + "GRANT USAGE ON SCHEMA ag_catalog TO " + sql_identifier_quote(backend_user) + ";"
                     + "GRANT USAGE ON SCHEMA " + sql_identifier_quote(GRAPH_NAME) + " TO " + sql_identifier_quote(backend_user) + ";"
                     + "GRANT SELECT ON ALL TABLES IN SCHEMA ag_catalog TO " + sql_identifier_quote(backend_user) + ";"
                     + "GRANT ALL PRIVILEGES ON ALL TABLES IN SCHEMA " + sql_identifier_quote(GRAPH_NAME) + " TO " + sql_identifier_quote(backend_user) + ";"
                     + "GRANT ALL PRIVILEGES ON ALL SEQUENCES IN SCHEMA " + sql_identifier_quote(GRAPH_NAME) + " TO " + sql_identifier_quote(backend_user) + ";"
                     + "GRANT EXECUTE ON ALL FUNCTIONS IN SCHEMA ag_catalog TO " + sql_identifier_quote(backend_user) + ";";
    return run_psql(test, superuser_conninfo(), sql, error_out);
}

inline std::string graph_count_sql(std::string_view graph_name, std::string_view cypher_query)
{
    std::string sql = "SELECT count(*) FROM ag_catalog.cypher(";
    sql += sql_quote(graph_name);
    sql += ", $$";
    sql += cypher_query;
    sql += "$$) AS (n agtype);";
    return sql;
}

inline std::optional<int64_t> fetch_graph_count(TestConnections& test,
                                                const std::string& conninfo,
                                                std::string_view graph_name,
                                                std::string_view cypher_query,
                                                std::string* error_out = nullptr)
{
    auto res = test.run_shell_cmd_output(psql_shell_command(conninfo,
                                                           graph_count_sql(graph_name, cypher_query),
                                                           true),
                                         "graph count query");
    if (res.rc != 0)
    {
        if (error_out)
        {
            *error_out = trim_copy(res.output);
        }
        return std::nullopt;
    }

    auto out = trim_copy(res.output);
    if (out.empty())
    {
        if (error_out)
        {
            *error_out = "empty graph count result";
        }
        return std::nullopt;
    }

    try
    {
        return std::stoll(out);
    }
    catch (const std::exception&)
    {
        if (error_out)
        {
            *error_out = "invalid graph count result: " + out;
        }
        return std::nullopt;
    }
}

inline bool wait_for_graph_count(TestConnections& test,
                                 const std::string& conninfo,
                                 std::string_view graph_name,
                                 std::string_view cypher_query,
                                 int64_t expected,
                                 std::chrono::seconds timeout,
                                 std::string* diagnostics = nullptr)
{
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    std::string last_error;

    while (std::chrono::steady_clock::now() <= deadline)
    {
        auto count = fetch_graph_count(test, conninfo, graph_name, cypher_query, &last_error);
        if (count && *count == expected)
        {
            if (diagnostics)
            {
                diagnostics->clear();
            }
            return true;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }

    if (diagnostics)
    {
        *diagnostics = last_error;
    }
    return false;
}
} // namespace mem0::test::graph_write
