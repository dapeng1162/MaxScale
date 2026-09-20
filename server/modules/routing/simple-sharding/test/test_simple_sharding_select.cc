#include "simple_sharding_select.hh"

#include "../../../../core/internal/config.hh"
#include "../../../../core/internal/servermanager.hh"
#include "../../../../core/test/test_utils.hh"

#include <catch2/catch_test_macros.hpp>
#include <maxscale/cn_strings.hh>

#include <memory>
#include <string>
#include <utility>

namespace
{
constexpr const char* HASH_A =
    "hmac-sha256:aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa-ab12cd34ef56gh78";
constexpr const char* HASH_B =
    "hmac-sha256:bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb-cd34ef56gh78ij90";
constexpr const char* SHARD_DB = "mem0_shard1";
constexpr const char* TENANT_A = "ab12cd34ef56gh78";
constexpr const char* TENANT_B = "cd34ef56gh78ij90";
constexpr const char* TENANT_SCHEMA_A = "user_ab12cd34ef56gh78";
constexpr const char* TENANT_ROLE_A = "mem0_tenant_ab12cd34ef56gh78";

using JsonPtr = std::unique_ptr<json_t, decltype(&json_decref)>;

class TestEndpoint final : public mxs::Endpoint
{
public:
    explicit TestEndpoint(SERVER* server)
        : m_server(server)
    {
    }

    bool connect() override
    {
        m_open = true;
        return true;
    }

    void close() override
    {
        m_open = false;
    }

    bool is_open() const override
    {
        return m_open;
    }

    mxs::Target* target() const override
    {
        return m_server;
    }

    bool routeQuery(GWBUF&& buffer) override
    {
        static_cast<void>(buffer);
        return false;
    }

    bool clientReply(GWBUF&& buffer, const mxs::ReplyRoute& down, const mxs::Reply& reply) override
    {
        static_cast<void>(buffer);
        static_cast<void>(down);
        static_cast<void>(reply);
        return false;
    }

    bool handleError(mxs::ErrorType type,
                     const std::string& error,
                     mxs::Endpoint* down,
                     const mxs::Reply& reply) override
    {
        static_cast<void>(type);
        static_cast<void>(error);
        static_cast<void>(down);
        static_cast<void>(reply);
        return false;
    }

    mxs::Component* parent() const override
    {
        return nullptr;
    }

private:
    SERVER* m_server {nullptr};     // Server exposed as this fake endpoint target.
    bool    m_open {false};         // Fake connection state.
};

SERVER* create_server(const char* name, uint16_t port)
{
    mxs::ConfigParameters params;
    params.set(CN_ADDRESS, "127.0.0.1");
    params.set(CN_PORT, std::to_string(port));

    auto* server = ServerManager::create_server(name, params);
    REQUIRE(server);
    server->clear_status(SERVER_NEED_DNS);
    return server;
}

JsonPtr load_json(const std::string& text)
{
    json_error_t error;
    JsonPtr json(json_loads(text.c_str(), 0, &error), json_decref);
    REQUIRE(json);
    return json;
}

bool parse_json_topology(const std::string& text,
                         mxs::shardtopology::TopologySnapshot* topology,
                         std::string* error = nullptr)
{
    mxs::config::Specification spec("simple-sharding-test", mxs::config::Specification::ROUTER);
    mxs::shardtopology::TopologyParam param(&spec, "topology", "test topology");
    auto json = load_json(text);
    return param.from_json(json.get(), topology, error);
}

std::string valid_json_topology(const char* server1, const char* server2)
{
    return std::string(R"({
        "schema_version": 1,
        "generation": 7,
        "shards": {
            "shard1": {
                "database": "mem0_shard1",
                "servers": {
                    ")") + server1 + R"(": {},
                    ")" + server2 + R"(": {}
                },
                "key_hashes": [
                    ")" + HASH_A + R"(",
                    ")" + HASH_B + R"("
                ]
            }
        }
    })";
}
}

SCENARIO("simple-sharding selects a shard route by PostgreSQL username")
{
    run_unit_test([]() {
        auto* server1 = create_server("simple-sharding-route-server1", 5441);
        auto* server2 = create_server("simple-sharding-route-server2", 5442);

        mxs::shardtopology::TopologySnapshot topology;
        auto json = valid_json_topology("simple-sharding-route-server1", "simple-sharding-route-server2");
        REQUIRE(parse_json_topology(json, &topology));

        server1->set_status(SERVER_RUNNING | SERVER_MASTER);
        server2->set_status(SERVER_RUNNING | SERVER_SLAVE);

        TestEndpoint endpoint1(server1);
        TestEndpoint endpoint2(server2);
        mxs::Endpoints endpoints {&endpoint1, &endpoint2};

        auto result = simple_sharding::select_endpoint(topology, TENANT_A, SHARD_DB, endpoints);
        REQUIRE(result.status == simple_sharding::SelectionStatus::OK);
        CHECK(result.endpoint == &endpoint1);
        CHECK(result.matched_hash == HASH_A);
        CHECK(result.route.shard_id == "shard1");
        CHECK(result.route.server == server1);
        CHECK(result.route.shard_database == SHARD_DB);
        CHECK(result.route.tenant_schema == TENANT_SCHEMA_A);
        CHECK(result.route.tenant_role == TENANT_ROLE_A);

        result = simple_sharding::select_endpoint(topology, TENANT_B, SHARD_DB, endpoints);
        REQUIRE(result.status == simple_sharding::SelectionStatus::OK);
        CHECK(result.matched_hash == HASH_B);
        CHECK(result.endpoint == &endpoint1);
    });
}

SCENARIO("simple-sharding rejects invalid session routing inputs")
{
    run_unit_test([]() {
        auto* server1 = create_server("simple-sharding-reject-server1", 5451);
        auto* server2 = create_server("simple-sharding-reject-server2", 5452);
        auto* server3 = create_server("simple-sharding-reject-server3", 5453);

        mxs::shardtopology::TopologySnapshot topology;
        auto json = valid_json_topology("simple-sharding-reject-server1", "simple-sharding-reject-server2");
        REQUIRE(parse_json_topology(json, &topology));

        TestEndpoint endpoint1(server1);
        TestEndpoint endpoint2(server2);
        TestEndpoint endpoint3(server3);
        mxs::Endpoints shard_endpoints {&endpoint1, &endpoint2};
        mxs::Endpoints unrelated_endpoints {&endpoint3};

        mxs::shardtopology::TopologySnapshot empty_topology;
        auto result = simple_sharding::select_endpoint(empty_topology, TENANT_A, SHARD_DB, shard_endpoints);
        CHECK(result.status == simple_sharding::SelectionStatus::TOPOLOGY_MISSING);

        result = simple_sharding::select_endpoint(topology, "unknown000000000", SHARD_DB, shard_endpoints);
        CHECK(result.status == simple_sharding::SelectionStatus::UNKNOWN_USER);

        mxs::shardtopology::TopologySnapshot missing_shard;
        mxs::shardtopology::ShardTopology unrelated_shard;
        unrelated_shard.id = "unrelated";
        missing_shard.shards.emplace(unrelated_shard.id, std::move(unrelated_shard));
        missing_shard.hash_to_route.emplace(
            HASH_A,
            mxs::shardtopology::HashRoute {"missing-shard", TENANT_SCHEMA_A, TENANT_ROLE_A});
        result = simple_sharding::select_endpoint(missing_shard, TENANT_A, SHARD_DB, shard_endpoints);
        CHECK(result.status == simple_sharding::SelectionStatus::INVALID_TOPOLOGY);

        server1->set_status(SERVER_RUNNING | SERVER_SLAVE);
        server2->set_status(SERVER_RUNNING | SERVER_SLAVE);
        result = simple_sharding::select_endpoint(topology, TENANT_A, SHARD_DB, shard_endpoints);
        CHECK(result.status == simple_sharding::SelectionStatus::NO_RUNNING_MASTER);

        server1->set_status(SERVER_RUNNING | SERVER_MASTER);
        server2->set_status(SERVER_RUNNING | SERVER_MASTER);
        result = simple_sharding::select_endpoint(topology, TENANT_A, SHARD_DB, shard_endpoints);
        CHECK(result.status == simple_sharding::SelectionStatus::MULTIPLE_RUNNING_MASTERS);

        server2->clear_status(SERVER_MASTER);
        server2->set_status(SERVER_RUNNING | SERVER_SLAVE);
        result = simple_sharding::select_endpoint(topology, TENANT_A, "wrong_db", shard_endpoints);
        CHECK(result.status == simple_sharding::SelectionStatus::DATABASE_MISMATCH);

        result = simple_sharding::select_endpoint(topology, TENANT_A, SHARD_DB, unrelated_endpoints);
        CHECK(result.status == simple_sharding::SelectionStatus::SERVER_NOT_IN_SERVICE);
    });
}
