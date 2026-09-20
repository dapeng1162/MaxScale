#include <maxtest/pg_testconnections.hh>
#include <maxtest/testconnections.hh>

#include "mem0_provider_test_common.hh"
#include "mem0_pg_age_test_common.hh"
#include "mem0_rest_test_common.hh"

#include <filesystem>
#include <fstream>
#include <optional>
#include <sstream>
#include <string>
#include <thread>

namespace
{
using mem0::test::infer_true::FAKE_PROVIDER_PORT;
using mem0::test::infer_true::FakeProviderServer;
using mem0::test::infer_true::ensure_directory;
using mem0::test::infer_true::ensure_placeholder_log;
using mem0::test::infer_true::rewrite_config_base_urls;
using mem0::test::infer_true::trace_stage;

constexpr std::string_view API_KEY =
    "hmac-sha256:dddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddd-tenant0000000101";
constexpr std::string_view TENANT_SCHEMA = "user_tenant0000000101";
constexpr std::string_view TENANT_ROLE = "mem0_tenant_tenant0000000101";
constexpr const char* A_COLLECTION = "mem0wrap_ab_a_memories";
constexpr const char* SHARD_DB = "mem0wrap_ab_shard1";
constexpr int LISTENER_PORT = 8444;

bool run_shell(TestConnections& test, const std::string& label, const std::string& cmd)
{
    trace_stage(label.c_str());
    auto res = test.run_shell_cmd_output(cmd, label);
    test.expect(res.rc == 0, "%s%s%s", label.c_str(), res.output.empty() ? "" : ": ", res.output.c_str());
    return res.rc == 0;
}

bool run_psql_sql(TestConnections& test,
                  const std::string& conninfo,
                  const std::string& sql,
                  const std::string& label)
{
    std::ostringstream cmd;
    cmd << "psql " << mem0::test::shell_quote(conninfo)
        << " -X -q -v ON_ERROR_STOP=1 -c " << mem0::test::shell_quote(sql);
    return run_shell(test, label, cmd.str());
}

bool generate_tls_cert(TestConnections& test,
                       const std::filesystem::path& cert_path,
                       const std::filesystem::path& key_path)
{
    std::string dir_error;
    if (!ensure_directory(cert_path.parent_path(), &dir_error))
    {
        test.add_failure("Could not create TLS certificate directory: %s", dir_error.c_str());
        return false;
    }

    std::ostringstream cmd;
    cmd << "openssl req -x509 -newkey rsa:2048 -sha256 -days 1 -nodes "
        << "-subj /CN=localhost "
        << "-keyout " << mem0::test::shell_quote(key_path.string()) << ' '
        << "-out " << mem0::test::shell_quote(cert_path.string())
        << " >/dev/null 2>&1";
    return run_shell(test, "mem0wrap_ab_add_infer_false: generating TLS certificate", cmd.str());
}

std::string tenant_bootstrap_sql()
{
    std::ostringstream sql;
    sql << "DROP SCHEMA IF EXISTS " << TENANT_SCHEMA << " CASCADE;"
        << "DROP ROLE IF EXISTS " << TENANT_ROLE << ";"
        << "CREATE ROLE " << TENANT_ROLE << " NOLOGIN;"
        << "CREATE SCHEMA " << TENANT_SCHEMA << " AUTHORIZATION test;"
        << "CREATE TABLE " << TENANT_SCHEMA << ".memories ("
        << "id UUID PRIMARY KEY, vector extensions.vector(2), payload JSONB NOT NULL);"
        << "CREATE TABLE " << TENANT_SCHEMA << ".memory_history ("
        << "id UUID PRIMARY KEY, memory_id TEXT NOT NULL, old_memory TEXT, new_memory TEXT, event TEXT NOT NULL, "
        << "created_at TIMESTAMPTZ, updated_at TIMESTAMPTZ, is_deleted BOOLEAN DEFAULT false, "
        << "actor_id TEXT, role TEXT);"
        << "CREATE TABLE " << TENANT_SCHEMA << ".memory_messages ("
        << "id UUID PRIMARY KEY, session_scope TEXT, role TEXT, content TEXT, name TEXT, created_at TIMESTAMPTZ);"
        << "CREATE INDEX memory_history_memory_id_idx ON "
        << TENANT_SCHEMA << ".memory_history(memory_id, created_at, updated_at);"
        << "CREATE INDEX memory_messages_scope_created_at_idx ON "
        << TENANT_SCHEMA << ".memory_messages(session_scope, created_at DESC);"
        << "GRANT USAGE ON SCHEMA extensions TO " << TENANT_ROLE << ";"
        << "GRANT USAGE ON SCHEMA " << TENANT_SCHEMA << " TO " << TENANT_ROLE << ";"
        << "GRANT SELECT, INSERT, UPDATE, DELETE ON ALL TABLES IN SCHEMA " << TENANT_SCHEMA
        << " TO " << TENANT_ROLE << ";"
        << "GRANT " << TENANT_ROLE << " TO test;";
    return sql.str();
}

bool bootstrap_mem0wrap_database(TestConnections& test)
{
    const auto postgres_conn = mem0::test::graph_write::superuser_conninfo("postgres");
    const auto shard_conn = mem0::test::graph_write::superuser_conninfo(SHARD_DB);

    return run_psql_sql(test,
                        postgres_conn,
                        std::string("SELECT pg_terminate_backend(pid) FROM pg_stat_activity WHERE datname = '")
                            + SHARD_DB + "' AND pid <> pg_backend_pid()",
                        "mem0wrap_ab_add_infer_false: terminating old shard sessions")
           && run_psql_sql(test,
                           postgres_conn,
                           std::string("DROP DATABASE IF EXISTS ") + SHARD_DB,
                           "mem0wrap_ab_add_infer_false: dropping shard database")
           && run_psql_sql(test,
                           postgres_conn,
                           std::string("CREATE DATABASE ") + SHARD_DB + " OWNER test",
                           "mem0wrap_ab_add_infer_false: creating shard database")
           && run_psql_sql(test,
                           shard_conn,
                           "CREATE SCHEMA IF NOT EXISTS extensions; CREATE EXTENSION IF NOT EXISTS vector "
                           "WITH SCHEMA extensions;",
                           "mem0wrap_ab_add_infer_false: creating extension schema")
           && run_psql_sql(test,
                           shard_conn,
                           tenant_bootstrap_sql(),
                           "mem0wrap_ab_add_infer_false: bootstrapping tenant schema");
}

bool reset_a_state(TestConnections& test, const std::string& conninfo)
{
    return run_psql_sql(test,
                        conninfo,
                        "DROP TABLE IF EXISTS public.mem0wrap_ab_a_memories CASCADE",
                        "mem0wrap_ab_add_infer_false: dropping A vector table")
           && run_psql_sql(test,
                           conninfo,
                           "DROP TABLE IF EXISTS public.mem0migrations CASCADE",
                           "mem0wrap_ab_add_infer_false: dropping A migrations table");
}

bool write_text_file(const std::filesystem::path& path, const std::string& content, std::string* error_out)
{
    std::ofstream output(path, std::ios::trunc);
    if (!output.is_open())
    {
        if (error_out)
        {
            *error_out = "could not open file for writing";
        }
        return false;
    }

    output << content;
    if (!output.good())
    {
        if (error_out)
        {
            *error_out = "failed while writing file";
        }
        return false;
    }
    return true;
}

std::string json_escape(std::string_view value)
{
    std::string escaped;
    escaped.reserve(value.size() + 8);
    for (char ch : value)
    {
        if (ch == '"' || ch == '\\')
        {
            escaped.push_back('\\');
        }
        escaped.push_back(ch);
    }
    return escaped;
}

std::string build_runtime_scenario(const std::string& memory_text, const std::string& user_id)
{
    return std::string(R"({"messages":[{"role":"user","content":")")
           + json_escape(memory_text)
           + R"("}],"user_id":")"
           + json_escape(user_id)
           + R"(","metadata":{"category":"food","suite":"mem0wrap-ab"},"infer":false})";
}

std::string build_a_driver_command(const std::filesystem::path& scenario,
                                   const std::filesystem::path& output,
                                   const std::filesystem::path& history_db_path,
                                   const std::string& provider_base_url,
                                   const std::string& pg_connection_string)
{
    std::ostringstream cmd;
    cmd << "/workspaces/mem0/.venv/bin/python "
        << (std::filesystem::path(mxt::SOURCE_DIR) / "scripts/mem0_native_add_driver.py").string()
        << " --scenario " << mem0::test::shell_quote(scenario.string())
        << " --output " << mem0::test::shell_quote(output.string())
        << " --pg-connection-string " << mem0::test::shell_quote(pg_connection_string)
        << " --history-db-path " << mem0::test::shell_quote(history_db_path.string())
        << " --provider-base-url " << mem0::test::shell_quote(provider_base_url)
        << " --collection-name " << A_COLLECTION;
    return cmd.str();
}

std::string build_b_driver_command(const std::filesystem::path& scenario,
                                   const std::filesystem::path& output,
                                   const std::string& host)
{
    std::ostringstream cmd;
    cmd << "env -u http_proxy -u https_proxy -u HTTP_PROXY -u HTTPS_PROXY -u all_proxy -u ALL_PROXY "
        << "/workspaces/mem0/.venv/bin/python "
        << (std::filesystem::path(mxt::SOURCE_DIR) / "scripts/mem0wrap_ab_add_driver.py").string()
        << " --scenario " << mem0::test::shell_quote(scenario.string())
        << " --output " << mem0::test::shell_quote(output.string())
        << " --host " << mem0::test::shell_quote(host)
        << " --api-key " << API_KEY;
    return cmd.str();
}

std::string build_a_snapshot_command(const std::filesystem::path& output,
                                     const std::string& pg_connection_string,
                                     const std::filesystem::path& history_db_path,
                                     const std::filesystem::path& scenario)
{
    std::ostringstream cmd;
    cmd << "/workspaces/mem0/.venv/bin/python "
        << (std::filesystem::path(mxt::SOURCE_DIR) / "scripts/mem0_native_snapshot.py").string()
        << " --backend a"
        << " --pg-connection-string " << mem0::test::shell_quote(pg_connection_string)
        << " --history-db-path " << mem0::test::shell_quote(history_db_path.string())
        << " --collection-name " << A_COLLECTION
        << " --scenario " << mem0::test::shell_quote(scenario.string())
        << " --output " << mem0::test::shell_quote(output.string());
    return cmd.str();
}

std::string build_b_snapshot_command(const std::filesystem::path& output,
                                     const std::string& pg_connection_string,
                                     const std::filesystem::path& scenario)
{
    std::ostringstream cmd;
    cmd << "/workspaces/mem0/.venv/bin/python "
        << (std::filesystem::path(mxt::SOURCE_DIR) / "scripts/mem0wrap_ab_snapshot.py").string()
        << " --pg-connection-string " << mem0::test::shell_quote(pg_connection_string)
        << " --tenant-schema " << TENANT_SCHEMA
        << " --scenario " << mem0::test::shell_quote(scenario.string())
        << " --output " << mem0::test::shell_quote(output.string());
    return cmd.str();
}

std::string build_compare_command(const std::filesystem::path& left, const std::filesystem::path& right)
{
    std::ostringstream cmd;
    cmd << "/workspaces/mem0/.venv/bin/python "
        << (std::filesystem::path(mxt::SOURCE_DIR) / "scripts/mem0_snapshot_compare.py").string()
        << " --left " << mem0::test::shell_quote(left.string())
        << " --right " << mem0::test::shell_quote(right.string());
    return cmd.str();
}
}

int main(int argc, char* argv[])
{
    TestConnections::skip_maxscale_start(true);
    TestConnections test(argc, argv);
    PGTestConnections pg(argc, argv);
    test.reset_timeout();

    FakeProviderServer provider(FAKE_PROVIDER_PORT);
    trace_stage("mem0wrap_ab_add_infer_false: starting fake provider");
    test.expect(provider.start(),
                "The fake provider should start%s%s",
                provider.start_error().empty() ? "" : ": ",
                provider.start_error().c_str());

    std::string dir_error;
    const auto build_dir = std::filesystem::path(test.maxscale->cnf_path()).parent_path();
    const auto test_dir = build_dir / "mem0wrap_ab_add_infer_false";
    test.expect(ensure_directory(test_dir, &dir_error),
                "The AB output directory should exist%s%s",
                dir_error.empty() ? "" : ": ",
                dir_error.c_str());
    test.expect(ensure_directory(build_dir / "LOGS_LOCAL/mem0wrap_ab_add_infer_false", &dir_error),
                "The MaxScale module config directory should exist%s%s",
                dir_error.empty() ? "" : ": ",
                dir_error.c_str());
    test.expect(ensure_placeholder_log(build_dir / "LOGS_LOCAL/mem0wrap_ab_add_infer_false.log", &dir_error),
                "The local log directory should contain a placeholder log file%s%s",
                dir_error.empty() ? "" : ": ",
                dir_error.c_str());
    test.expect(generate_tls_cert(test, test.maxscale->cert_path(), test.maxscale->cert_key_path()),
                "The mem0protocol TLS certificate should be generated");

    std::string config_error;
    test.expect(rewrite_config_base_urls(test.maxscale->cnf_path(), provider.port(), &config_error),
                "The generated MaxScale config should point at the fake provider%s%s",
                config_error.empty() ? "" : ": ",
                config_error.c_str());

    const auto a_conn = mem0::test::make_pg_connection_string("test");
    const auto b_conn = mem0::test::make_pg_connection_string(SHARD_DB);
    trace_stage("mem0wrap_ab_add_infer_false: resetting A-path PostgreSQL state");
    test.expect(reset_a_state(test, a_conn), "Should reset the A-path PostgreSQL state");
    trace_stage("mem0wrap_ab_add_infer_false: bootstrapping mem0wrap shard");
    if (!test.expect(bootstrap_mem0wrap_database(test), "The mem0wrap PostgreSQL shard should be bootstrapped"))
    {
        return test.global_result;
    }

    trace_stage("mem0wrap_ab_add_infer_false: starting MaxScale");
    if (!test.expect(test.maxscale->start_maxscale() == 0, "Failed to start MaxScale"))
    {
        return test.global_result;
    }

    trace_stage("mem0wrap_ab_add_infer_false: waiting for HTTPS listener");
    if (!test.expect(mem0::test::infer_true::wait_for_http_listener(test.maxscale->ip4(),
                                                                    LISTENER_PORT,
                                                                    std::chrono::seconds(10)),
                     "The mem0protocol HTTPS listener should accept TCP connections"))
    {
        test.maxscale->stop_maxscale();
        return test.global_result;
    }

    if (!test.expect(pg.connect_master(SHARD_DB), "Should connect to the mem0wrap shard database"))
    {
        test.maxscale->stop_maxscale();
        return test.global_result;
    }

    const auto suffix = std::to_string(provider.port());
    const auto user_id = "mem0wrap-ab-user-" + suffix;
    const auto memory_text = "Remember I like pizza mem0wrap AB run " + suffix;
    const auto runtime_scenario = test_dir / "add_infer_false.runtime.json";
    const auto history_db_path = test_dir / "history_a.sqlite";
    const auto a_result = test_dir / "a_result.json";
    const auto b_result = test_dir / "b_result.json";
    const auto a_snapshot = test_dir / "a_snapshot.json";
    const auto b_snapshot = test_dir / "b_snapshot.json";

    std::error_code remove_ec;
    std::filesystem::remove(history_db_path, remove_ec);

    std::string scenario_error;
    test.expect(write_text_file(runtime_scenario, build_runtime_scenario(memory_text, user_id), &scenario_error),
                "The runtime A/B scenario should be written%s%s",
                scenario_error.empty() ? "" : ": ",
                scenario_error.c_str());

    const auto provider_url = mem0::test::infer_true::make_base_url(provider.port());
    auto a_driver = build_a_driver_command(runtime_scenario, a_result, history_db_path, provider_url, a_conn);
    auto b_driver = build_b_driver_command(runtime_scenario,
                                           b_result,
                                           std::string("https://") + test.maxscale->ip4() + ":"
                                           + std::to_string(LISTENER_PORT));
    bool a_ready = run_shell(test, "mem0wrap_ab_add_infer_false: running A-path driver", a_driver);
    bool b_ready = run_shell(test, "mem0wrap_ab_add_infer_false: running mem0wrap B-path driver", b_driver);

    bool a_snapshot_ready = false;
    if (a_ready)
    {
        auto cmd = build_a_snapshot_command(a_snapshot, a_conn, history_db_path, runtime_scenario);
        a_snapshot_ready = run_shell(test, "mem0wrap_ab_add_infer_false: exporting A snapshot", cmd);
    }

    bool b_snapshot_ready = false;
    if (b_ready)
    {
        auto cmd = build_b_snapshot_command(b_snapshot, b_conn, runtime_scenario);
        b_snapshot_ready = run_shell(test, "mem0wrap_ab_add_infer_false: exporting mem0wrap snapshot", cmd);
    }

    if (a_snapshot_ready && b_snapshot_ready)
    {
        auto cmd = build_compare_command(a_snapshot, b_snapshot);
        test.expect(run_shell(test, "mem0wrap_ab_add_infer_false: comparing snapshots", cmd),
                    "The A/mem0wrap snapshots should match");
    }

    trace_stage("mem0wrap_ab_add_infer_false: stopping MaxScale");
    test.expect(test.maxscale->stop_maxscale() == 0, "Failed to stop MaxScale");
    return test.global_result;
}
