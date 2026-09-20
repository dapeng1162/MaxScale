#include <maxtest/pg_testconnections.hh>
#include <maxtest/testconnections.hh>

#include "mem0_provider_test_common.hh"
#include "mem0_pg_age_test_common.hh"

#include <filesystem>
#include <fstream>
#include <optional>
#include <sstream>
#include <string>
#include <thread>

#include <maxbase/json.hh>

namespace
{
using mem0::test::infer_true::FAKE_PROVIDER_PORT;
using mem0::test::infer_true::FakeProviderServer;
using mem0::test::infer_true::ensure_directory;
using mem0::test::infer_true::ensure_placeholder_log;
using mem0::test::infer_true::rewrite_config_base_urls;
using mem0::test::infer_true::trace_stage;
using mem0::test::infer_true::wait_for_http_listener;

constexpr std::string_view API_KEY_A =
    "hmac-sha256:aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa-tenant0000000001";
constexpr std::string_view API_KEY_B =
    "hmac-sha256:bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb-tenant0000000002";
constexpr std::string_view WRONG_API_KEY =
    "hmac-sha256:cccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccc-tenant0000000099";
constexpr std::string_view TENANT_SCHEMA_A = "user_tenant0000000001";
constexpr std::string_view TENANT_SCHEMA_B = "user_tenant0000000002";
constexpr std::string_view TENANT_ROLE_A = "mem0_tenant_tenant0000000001";
constexpr std::string_view TENANT_ROLE_B = "mem0_tenant_tenant0000000002";
constexpr int ADMIN_PORT = 18903;
constexpr int LISTENER_PORT = 8443;

bool run_shell(TestConnections& test, const std::string& label, const std::string& cmd)
{
    trace_stage(label.c_str());
    auto res = test.run_shell_cmd_output(cmd, label);
    test.expect(res.rc == 0, "%s%s%s", label.c_str(), res.output.empty() ? "" : ": ", res.output.c_str());
    return res.rc == 0;
}

bool run_python_script(TestConnections& test, const std::string& label, const std::string& cmd)
{
    return run_shell(test, label, cmd);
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
    return run_shell(test, "mem0wrap_sdk_memory_client: generating TLS certificate", cmd.str());
}

std::string tenant_bootstrap_sql(std::string_view schema, std::string_view role)
{
    std::ostringstream sql;
    sql << "DROP SCHEMA IF EXISTS " << schema << " CASCADE;"
        << "DROP ROLE IF EXISTS " << role << ";"
        << "CREATE ROLE " << role << " NOLOGIN;"
        << "CREATE SCHEMA " << schema << " AUTHORIZATION test;"
        << "CREATE TABLE " << schema << ".memories ("
        << "id UUID PRIMARY KEY, vector extensions.vector(2), payload JSONB NOT NULL);"
        << "CREATE TABLE " << schema << ".memory_history ("
        << "id UUID PRIMARY KEY, memory_id TEXT NOT NULL, old_memory TEXT, new_memory TEXT, event TEXT NOT NULL, "
        << "created_at TIMESTAMPTZ, updated_at TIMESTAMPTZ, is_deleted BOOLEAN DEFAULT false, "
        << "actor_id TEXT, role TEXT);"
        << "CREATE TABLE " << schema << ".memory_messages ("
        << "id UUID PRIMARY KEY, session_scope TEXT, role TEXT, content TEXT, name TEXT, created_at TIMESTAMPTZ);"
        << "CREATE INDEX memory_history_memory_id_idx ON "
        << schema << ".memory_history(memory_id, created_at, updated_at);"
        << "CREATE INDEX memory_messages_scope_created_at_idx ON "
        << schema << ".memory_messages(session_scope, created_at DESC);"
        << "GRANT USAGE ON SCHEMA extensions TO " << role << ";"
        << "GRANT USAGE ON SCHEMA " << schema << " TO " << role << ";"
        << "GRANT SELECT, INSERT, UPDATE, DELETE ON ALL TABLES IN SCHEMA " << schema << " TO " << role << ";"
        << "GRANT " << role << " TO test;";
    return sql.str();
}

bool bootstrap_mem0wrap_database(TestConnections& test)
{
    const auto postgres_conn = mem0::test::graph_write::superuser_conninfo("postgres");
    const auto shard_conn = mem0::test::graph_write::superuser_conninfo("mem0_shard1");

    return run_psql_sql(test,
                        postgres_conn,
                        "SELECT pg_terminate_backend(pid) FROM pg_stat_activity "
                        "WHERE datname = 'mem0_shard1' AND pid <> pg_backend_pid()",
                        "mem0wrap_sdk_memory_client: terminating old shard sessions")
           && run_psql_sql(test,
                           postgres_conn,
                           "DROP DATABASE IF EXISTS mem0_shard1",
                           "mem0wrap_sdk_memory_client: dropping shard database")
           && run_psql_sql(test,
                           postgres_conn,
                           "CREATE DATABASE mem0_shard1 OWNER test",
                           "mem0wrap_sdk_memory_client: creating shard database")
           && run_psql_sql(test,
                           shard_conn,
                           "CREATE SCHEMA IF NOT EXISTS extensions; CREATE EXTENSION IF NOT EXISTS vector "
                           "WITH SCHEMA extensions;",
                           "mem0wrap_sdk_memory_client: creating extension schema")
           && run_psql_sql(test,
                           shard_conn,
                           tenant_bootstrap_sql(TENANT_SCHEMA_A, TENANT_ROLE_A),
                           "mem0wrap_sdk_memory_client: bootstrapping tenant A schema")
           && run_psql_sql(test,
                           shard_conn,
                           tenant_bootstrap_sql(TENANT_SCHEMA_B, TENANT_ROLE_B),
                           "mem0wrap_sdk_memory_client: bootstrapping tenant B schema");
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
        diagnostics = mem0::test::trim_copy(result.output);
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

bool expect_backend_pool_diagnostics(TestConnections& test)
{
    std::ostringstream cmd;
    cmd << "--hosts=127.0.0.1:" << ADMIN_PORT
        << " --user=admin --password=mariadb api get services/Mem0wrap-Service"
        << " data.attributes.router_diagnostics";
    auto result = test.maxctrl(cmd.str(), false);
    if (!test.expect(result.rc == 0,
                     "mem0wrap diagnostics should be available%s%s",
                     result.output.empty() ? "" : ": ",
                     result.output.c_str()))
    {
        return false;
    }

    auto json_begin = result.output.find('{');
    auto json_text = json_begin == std::string::npos ? result.output : result.output.substr(json_begin);

    mxb::Json diagnostics;
    if (!test.expect(json_begin != std::string::npos && diagnostics.load_string(json_text),
                     "mem0wrap diagnostics should be valid JSON: %s",
                     result.output.c_str()))
    {
        return false;
    }

    auto pool = diagnostics.get_object("backend_pool");
    return test.expect(pool.type() == mxb::Json::Type::OBJECT,
                       "mem0wrap diagnostics should include backend_pool")
           && test.expect(pool.contains("backend_cancellations"),
                          "backend_pool diagnostics should include backend_cancellations")
           && test.expect(pool.contains("backend_health_failures"),
                          "backend_pool diagnostics should include backend_health_failures");
}

bool load_json_file(const std::filesystem::path& path, mxb::Json* output, std::string* error_out)
{
    std::ifstream input(path);
    if (!input.is_open())
    {
        if (error_out)
        {
            *error_out = "could not open output file";
        }
        return false;
    }

    std::stringstream buffer;
    buffer << input.rdbuf();
    if (!input.good() && !input.eof())
    {
        if (error_out)
        {
            *error_out = "failed while reading output file";
        }
        return false;
    }

    output->reset();
    if (!output->load_string(buffer.str()) || output->type() != mxb::Json::Type::OBJECT)
    {
        if (error_out)
        {
            *error_out = "output file does not contain a JSON object";
        }
        return false;
    }

    return true;
}

std::optional<int64_t> query_count(PGTestConnections& pg, const std::string& query, std::string* error_out)
{
    auto result = pg.query_master(query);
    if (!result)
    {
        if (error_out)
        {
            *error_out = "query failed";
        }
        return std::nullopt;
    }

    if (!result->next_row())
    {
        if (error_out)
        {
            *error_out = "query returned no rows";
        }
        return std::nullopt;
    }

    return result->get_int(0);
}

bool expect_count(TestConnections& test, PGTestConnections& pg, const std::string& query, int64_t expected)
{
    std::string error;
    auto count = query_count(pg, query, &error);
    test.expect(count && *count == expected,
                "Expected count %ld for query '%s'%s%s",
                expected,
                query.c_str(),
                error.empty() ? "" : ": ",
                error.c_str());
    return count && *count == expected;
}
} // namespace

int main(int argc, char* argv[])
{
    TestConnections::skip_maxscale_start(true);
    TestConnections test(argc, argv);
    PGTestConnections pg(argc, argv);
    test.reset_timeout();

    FakeProviderServer provider(FAKE_PROVIDER_PORT);
    trace_stage("mem0wrap_sdk_memory_client: starting fake provider");
    test.expect(provider.start(),
                "The fake provider should start%s%s",
                provider.start_error().empty() ? "" : ": ",
                provider.start_error().c_str());

    std::string dir_error;
    test.expect(ensure_directory(std::filesystem::path(test.maxscale->cnf_path()).parent_path(), &dir_error),
                "The generated MaxScale config directory should exist%s%s",
                dir_error.empty() ? "" : ": ",
                dir_error.c_str());
    const auto build_dir = std::filesystem::path(test.maxscale->cnf_path()).parent_path();
    const auto log_dir = build_dir / "LOGS_LOCAL";
    const auto test_dir = build_dir / "mem0wrap_sdk_memory_client";
    test.expect(ensure_directory(log_dir / "mem0wrap_sdk_memory_client", &dir_error),
                "The MaxScale module config directory should exist%s%s",
                dir_error.empty() ? "" : ": ",
                dir_error.c_str());
    test.expect(ensure_placeholder_log(log_dir / "mem0wrap_sdk_memory_client.log", &dir_error),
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

    trace_stage("mem0wrap_sdk_memory_client: bootstrapping PostgreSQL shard");
    if (!test.expect(bootstrap_mem0wrap_database(test), "The mem0wrap PostgreSQL shard should be bootstrapped"))
    {
        return test.global_result;
    }

    if (!test.expect(pg.connect_master("mem0_shard1"), "Should connect to the mem0wrap shard database"))
    {
        return test.global_result;
    }

    trace_stage("mem0wrap_sdk_memory_client: starting MaxScale");
    if (!test.expect(test.maxscale->start_maxscale() == 0, "Failed to start MaxScale"))
    {
        return test.global_result;
    }

    trace_stage("mem0wrap_sdk_memory_client: waiting for HTTPS listener");
    if (!test.expect(wait_for_http_listener(test.maxscale->ip4(), LISTENER_PORT, std::chrono::seconds(10)),
                     "The mem0protocol HTTPS listener should accept TCP connections"))
    {
        test.maxscale->stop_maxscale();
        return test.global_result;
    }

    std::string diagnostics;
    trace_stage("mem0wrap_sdk_memory_client: waiting for PostgreSQL monitor");
    if (!test.expect(wait_for_server_master(test, "server1", std::chrono::seconds(15), &diagnostics),
                     "server1 should be Running, Master%s%s",
                     diagnostics.empty() ? "" : ": ",
                     diagnostics.c_str()))
    {
        test.maxscale->stop_maxscale();
        return test.global_result;
    }

    const auto token = std::to_string(provider.port());
    const auto user_id = std::string("sdk-user-") + token;
    const auto output_path = test_dir / "sdk_memory_client_smoke.json";

    std::ostringstream cmd;
    cmd << "env -u http_proxy -u https_proxy -u HTTP_PROXY -u HTTPS_PROXY -u all_proxy -u ALL_PROXY "
        << "/workspaces/mem0/.venv/bin/python "
        << (std::filesystem::path(mxt::SOURCE_DIR) / "scripts/mem0wrap_sdk_memory_client_smoke.py").string()
        << " --host https://" << test.maxscale->ip4() << ':' << LISTENER_PORT
        << " --api-key-a " << API_KEY_A
        << " --api-key-b " << API_KEY_B
        << " --wrong-api-key " << WRONG_API_KEY
        << " --user-id " << user_id
        << " --output " << output_path.string();

    test.expect(run_python_script(test,
                                  "mem0wrap_sdk_memory_client: running Python MemoryClient smoke test",
                                  cmd.str()),
                "The Python MemoryClient smoke test should succeed");

    mxb::Json output;
    std::string output_error;
    test.expect(load_json_file(output_path, &output, &output_error),
                "The smoke test should produce a JSON summary%s%s",
                output_error.empty() ? "" : ": ",
                output_error.c_str());

    std::string status;
    test.expect(output.try_get_string("status", &status) && status == "ok",
                "The smoke test summary should report status=ok");

    auto methods = output.get_array("methods");
    auto method_items = methods ? methods.get_array_elems() : std::vector<mxb::Json> {};
    test.expect(methods && methods.type() == mxb::Json::Type::ARRAY && method_items.size() == 10,
                "The smoke test summary should list all exercised SDK methods");

    trace_stage("mem0wrap_sdk_memory_client: validating backend pool diagnostics");
    test.expect(expect_backend_pool_diagnostics(test), "Backend pool diagnostics should include lifecycle fields");

    trace_stage("mem0wrap_sdk_memory_client: validating tenant row distribution");
    expect_count(test, pg, std::string("SELECT COUNT(*) FROM ") + std::string(TENANT_SCHEMA_A) + ".memories", 1);
    expect_count(test, pg, std::string("SELECT COUNT(*) FROM ") + std::string(TENANT_SCHEMA_B) + ".memories", 1);
    expect_count(test,
                 pg,
                 std::string("SELECT COUNT(*) FROM ") + std::string(TENANT_SCHEMA_A)
                 + ".memories WHERE payload->>'data' LIKE '%tenant B%'",
                 0);
    expect_count(test,
                 pg,
                 std::string("SELECT COUNT(*) FROM ") + std::string(TENANT_SCHEMA_B)
                 + ".memories WHERE payload->>'data' LIKE '%tenant A%'",
                 0);

    trace_stage("mem0wrap_sdk_memory_client: stopping MaxScale");
    test.expect(test.maxscale->stop_maxscale() == 0, "Failed to stop MaxScale");

    return test.global_result;
}
