#include <maxtest/testconnections.hh>
#include <maxpgsql/pg_connector.hh>

#include <chrono>
#include <cctype>
#include <cstdlib>
#include <fstream>
#include <filesystem>
#include <iterator>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>

namespace
{
constexpr const char* TENANT_A = "tenant0000000001";
constexpr const char* TENANT_B = "tenant0000000002";
constexpr const char* UNKNOWN_TENANT = "tenant0000000099";
constexpr const char* SERVICE_USER = "simple_sharding_service";
constexpr const char* TENANT_PASSWORD = "test";
constexpr const char* DB_A = "simple_shard_a";
constexpr const char* DB_B = "simple_shard_b";
constexpr int ADMIN_PORT = 18905;
constexpr int LISTENER_PORT = 4018;

std::string env_or_default(const char* name, const char* default_value)
{
    const char* value = std::getenv(name);
    return value ? value : default_value;
}

int env_port_or_default(const char* name, int default_value)
{
    const char* value = std::getenv(name);
    return value ? std::atoi(value) : default_value;
}

std::string trim_copy(std::string_view value)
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

std::string sql_quote(std::string_view value)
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

std::string superuser_conninfo(std::string_view db = "postgres")
{
    return "postgresql://mem0it_maxscale@/" + std::string(db);
}

std::string psql_shell_command(const std::string& conninfo, const std::string& sql, bool tuples_only = false)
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

bool run_psql(TestConnections& test,
              const std::string& conninfo,
              const std::string& sql,
              std::string* output = nullptr,
              bool tuples_only = false)
{
    auto res = test.run_shell_cmd_output(psql_shell_command(conninfo, sql, tuples_only), sql);
    if (output)
    {
        *output = trim_copy(res.output);
    }
    return res.rc == 0;
}

bool ensure_pg_hba_rules(TestConnections& test)
{
    std::string hba_file;
    if (!test.expect(run_psql(test, superuser_conninfo(), "SHOW hba_file;", &hba_file, true),
                     "Should be able to locate pg_hba.conf"))
    {
        return false;
    }

    std::ifstream input(hba_file);
    std::string contents((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
    if (!test.expect(input.good() || input.eof(), "Should be able to read '%s'", hba_file.c_str()))
    {
        return false;
    }

    constexpr std::string_view marker = "# simple-sharding-it begin";
    if (contents.find(marker) == std::string::npos)
    {
        std::ofstream output(hba_file, std::ios::app);
        if (!test.expect(output.is_open(), "Should be able to append to '%s'", hba_file.c_str()))
        {
            return false;
        }

        output << "\n# simple-sharding-it begin\n"
               << "host    all    " << SERVICE_USER << "     127.0.0.1/32    scram-sha-256\n"
               << "host    all    " << TENANT_A << "         127.0.0.1/32    scram-sha-256\n"
               << "host    all    " << TENANT_B << "         127.0.0.1/32    scram-sha-256\n"
               << "host    all    " << UNKNOWN_TENANT << "   127.0.0.1/32    scram-sha-256\n"
               << "# simple-sharding-it end\n";
    }

    return test.expect(run_psql(test, superuser_conninfo(), "SELECT pg_reload_conf();"),
                       "PostgreSQL should reload pg_hba.conf");
}

bool bootstrap_postgres(TestConnections& test)
{
    if (!ensure_pg_hba_rules(test))
    {
        return false;
    }

    const auto postgres_conn = superuser_conninfo();
    const auto reset_sql = std::string("SELECT pg_terminate_backend(pid) FROM pg_stat_activity ")
                           + "WHERE datname IN (" + sql_quote(DB_A) + ", " + sql_quote(DB_B)
                           + ") AND pid <> pg_backend_pid();"
                           + "DROP DATABASE IF EXISTS " + DB_A + ";"
                           + "DROP DATABASE IF EXISTS " + DB_B + ";"
                           + "DROP ROLE IF EXISTS " + SERVICE_USER + ";"
                           + "DROP ROLE IF EXISTS " + UNKNOWN_TENANT + ";"
                           + "DROP ROLE IF EXISTS " + TENANT_A + ";"
                           + "DROP ROLE IF EXISTS " + TENANT_B + ";"
                           + "CREATE ROLE " + SERVICE_USER + " LOGIN SUPERUSER PASSWORD "
                           + sql_quote(TENANT_PASSWORD) + ";"
                           + "CREATE ROLE " + TENANT_A + " LOGIN PASSWORD " + sql_quote(TENANT_PASSWORD) + ";"
                           + "CREATE ROLE " + TENANT_B + " LOGIN PASSWORD " + sql_quote(TENANT_PASSWORD) + ";"
                           + "CREATE ROLE " + UNKNOWN_TENANT + " LOGIN PASSWORD "
                           + sql_quote(TENANT_PASSWORD) + ";"
                           + "CREATE DATABASE " + DB_A + " OWNER test;"
                           + "CREATE DATABASE " + DB_B + " OWNER test;"
                           + "GRANT CONNECT ON DATABASE " + DB_A + " TO "
                           + TENANT_A + ", " + TENANT_B + ", " + UNKNOWN_TENANT + ";"
                           + "GRANT CONNECT ON DATABASE " + DB_B + " TO "
                           + TENANT_A + ", " + TENANT_B + ", " + UNKNOWN_TENANT + ";";

    if (!test.expect(run_psql(test, postgres_conn, reset_sql),
                     "PostgreSQL roles and shard databases should be reset"))
    {
        return false;
    }

    auto table_sql = std::string("CREATE TABLE public.simple_sharding_marker (")
                     + "tenant text NOT NULL, dbname text NOT NULL, server_port int NOT NULL, "
                     + "backend_pid int NOT NULL, created_at timestamptz NOT NULL DEFAULT now());"
                     + "GRANT SELECT, INSERT, DELETE ON public.simple_sharding_marker TO "
                     + TENANT_A + ", " + TENANT_B + ", " + UNKNOWN_TENANT + ";";

    return test.expect(run_psql(test, superuser_conninfo(DB_A), table_sql),
                       "Shard A marker table should be created")
           && test.expect(run_psql(test, superuser_conninfo(DB_B), table_sql),
                          "Shard B marker table should be created");
}

bool wait_for_tcp_listener(const std::string& host, int port, std::chrono::seconds timeout)
{
    auto deadline = std::chrono::steady_clock::now() + timeout;
    while (std::chrono::steady_clock::now() < deadline)
    {
        std::ostringstream cmd;
        cmd << "python3 - <<'PY' >/dev/null 2>&1\n"
            << "import socket\n"
            << "s=socket.socket()\n"
            << "s.settimeout(0.5)\n"
            << "s.connect((" << sql_quote(host) << ", " << port << "))\n"
            << "s.close()\n"
            << "PY";
        if (std::system(cmd.str().c_str()) == 0)
        {
            return true;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
    }
    return false;
}

bool wait_for_server_master(TestConnections& test,
                            const std::string& server,
                            std::chrono::seconds timeout,
                            std::string* diagnostics_out)
{
    auto deadline = std::chrono::steady_clock::now() + timeout;
    std::string diagnostics;

    while (std::chrono::steady_clock::now() < deadline)
    {
        std::ostringstream cmd;
        cmd << "--hosts=127.0.0.1:" << ADMIN_PORT
            << " --user=admin --password=mariadb api get servers/" << server
            << " data.attributes.state";
        auto result = test.maxctrl(cmd.str(), false);
        diagnostics = trim_copy(result.output);
        if (result.rc == 0
            && diagnostics.find("Running") != std::string::npos
            && diagnostics.find("Master") != std::string::npos)
        {
            return true;
        }

        std::this_thread::sleep_for(std::chrono::milliseconds(200));
    }

    if (diagnostics_out)
    {
        *diagnostics_out = diagnostics.empty() ? "no status returned" : diagnostics;
    }
    return false;
}

maxpgsql::PgSQL make_connection(const std::string& user, const std::string& password)
{
    maxpgsql::PgSQL conn;
    auto& settings = conn.connection_settings();
    settings.user = user;
    settings.password = password;
    settings.connect_timeout = 10;
    settings.read_timeout = 30;
    settings.write_timeout = 30;
    return conn;
}

bool open_tenant_connection(TestConnections& test,
                            maxpgsql::PgSQL* conn,
                            const std::string& user,
                            const std::string& database)
{
    auto host = env_or_default("PG_MXS_HOST", "127.0.0.1");
    auto ok = conn->open(host, LISTENER_PORT, database);
    test.expect(ok,
                "Tenant '%s' should connect to database '%s'%s%s",
                user.c_str(),
                database.c_str(),
                ok ? "" : ": ",
                ok ? "" : conn->error());
    return ok;
}

std::optional<std::string> query_single_string(maxpgsql::PgSQL& conn, const std::string& sql)
{
    auto result = conn.query(sql);
    if (result && result->next_row())
    {
        return result->get_string(0);
    }
    return std::nullopt;
}

bool expect_single_value(TestConnections& test,
                         maxpgsql::PgSQL& conn,
                         const std::string& sql,
                         const std::string& expected,
                         const char* label)
{
    auto value = query_single_string(conn, sql);
    return test.expect(value && *value == expected,
                       "%s: expected '%s', got '%s'",
                       label,
                       expected.c_str(),
                       value ? value->c_str() : "<no row>");
}

bool exercise_valid_tenant(TestConnections& test,
                           const std::string& user,
                           const std::string& database,
                           int expected_backend_port)
{
    auto conn = make_connection(user, TENANT_PASSWORD);
    if (!open_tenant_connection(test, &conn, user, database))
    {
        return false;
    }

    bool ok = expect_single_value(test,
                                  conn,
                                  "SELECT current_database()",
                                  database,
                                  "current_database should match selected shard");
    ok = expect_single_value(test,
                             conn,
                             "SELECT current_user",
                             user,
                             "current_user should match tenant")
         && ok;
    ok = expect_single_value(test,
                             conn,
                             "SELECT inet_server_port()::text",
                             std::to_string(expected_backend_port),
                             "backend physical port should be the shared PostgreSQL instance")
         && ok;

    auto backend_pid = query_single_string(conn, "SELECT pg_backend_pid()::text");
    ok = test.expect(backend_pid.has_value(), "First backend pid query should return a row") && ok;
    auto backend_pid_again = query_single_string(conn, "SELECT pg_backend_pid()::text");
    ok = test.expect(backend_pid && backend_pid_again && *backend_pid == *backend_pid_again,
                     "The session should stay on one backend connection")
         && ok;

    ok = conn.cmd("INSERT INTO public.simple_sharding_marker "
                  "SELECT current_user, current_database(), inet_server_port(), pg_backend_pid()")
         && ok;
    test.expect(ok, "Tenant '%s' should insert a marker row", user.c_str());
    return ok;
}

bool expect_count(TestConnections& test,
                  const std::string& database,
                  const std::string& tenant,
                  const std::string& expected)
{
    std::string output;
    auto sql = "SELECT COUNT(*) FROM public.simple_sharding_marker WHERE tenant = " + sql_quote(tenant) + ";";
    auto ok = run_psql(test, superuser_conninfo(database), sql, &output, true);
    return test.expect(ok && output == expected,
                       "Database '%s' should contain %s marker rows for '%s', got '%s'",
                       database.c_str(),
                       expected.c_str(),
                       tenant.c_str(),
                       output.c_str());
}

bool expect_connection_rejected(TestConnections& test,
                                const std::string& user,
                                const std::string& database,
                                const char* label)
{
    auto conn = make_connection(user, TENANT_PASSWORD);
    auto host = env_or_default("PG_MXS_HOST", "127.0.0.1");
    auto ok = conn.open(host, LISTENER_PORT, database);
    return test.expect(!ok, "%s should be rejected", label);
}
}

int main(int argc, char* argv[])
{
    TestConnections::skip_maxscale_start(true);
    TestConnections test(argc, argv);
    test.reset_timeout();

    const auto build_dir = std::filesystem::path(test.maxscale->cnf_path()).parent_path();
    const auto test_dir = build_dir / "simple_sharding_basic";
    const auto log_root = build_dir / "LOGS_LOCAL";
    const auto log_dir = log_root / "simple_sharding_basic";
    std::filesystem::create_directories(test_dir);
    std::filesystem::create_directories(log_dir);
    std::ofstream(log_root / "simple_sharding_basic.log", std::ios::app);

    if (!bootstrap_postgres(test))
    {
        return test.global_result;
    }

    test.tprintf("Starting MaxScale for simple-sharding integration test");
    if (!test.expect(test.maxscale->start_maxscale() == 0, "Failed to start MaxScale"))
    {
        return test.global_result;
    }

    auto stop_maxscale = [&test]() {
        test.tprintf("Stopping MaxScale");
        test.expect(test.maxscale->stop_maxscale() == 0, "Failed to stop MaxScale");
    };

    if (!test.expect(wait_for_tcp_listener(test.maxscale->ip4(), LISTENER_PORT, std::chrono::seconds(10)),
                     "simple-sharding listener should accept TCP connections"))
    {
        stop_maxscale();
        return test.global_result;
    }

    std::string diagnostics;
    if (!test.expect(wait_for_server_master(test, "server1", std::chrono::seconds(15), &diagnostics),
                     "server1 should be Running, Master%s%s",
                     diagnostics.empty() ? "" : ": ",
                     diagnostics.c_str()))
    {
        stop_maxscale();
        return test.global_result;
    }

    const auto backend_port = env_port_or_default("PG_MASTER_PORT", 5432);
    exercise_valid_tenant(test, TENANT_A, DB_A, backend_port);
    exercise_valid_tenant(test, TENANT_B, DB_B, backend_port);

    expect_count(test, DB_A, TENANT_A, "1");
    expect_count(test, DB_A, TENANT_B, "0");
    expect_count(test, DB_B, TENANT_A, "0");
    expect_count(test, DB_B, TENANT_B, "1");

    expect_connection_rejected(test,
                               TENANT_A,
                               DB_B,
                               "Tenant A connecting with shard B database");
    expect_connection_rejected(test,
                               UNKNOWN_TENANT,
                               DB_A,
                               "Unknown topology tenant connecting with a valid PostgreSQL role");

    stop_maxscale();
    return test.global_result;
}
