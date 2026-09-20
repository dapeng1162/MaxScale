#include "mem0wrap_router.hh"
#include "mem0wrap_topology.hh"

#include "../../../../core/internal/config.hh"
#include "../../../../core/internal/servermanager.hh"
#include "../../../../core/test/test_utils.hh"

#include <catch2/catch_test_macros.hpp>
#include <maxbase/ini.hh>
#include <maxscale/cn_strings.hh>

#include <memory>

namespace
{
constexpr const char* HASH_A =
    "hmac-sha256:aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa-ab12cd34ef56gh78";
constexpr const char* HASH_B =
    "hmac-sha256:bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb-cd34ef56gh78ij90";
constexpr const char* HASH_C =
    "hmac-sha256:cccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccc-ef56gh78ij90kl12";
constexpr const char* HASH_D =
    "hmac-sha256:dddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddd-gh78ij90kl12mn34";
constexpr const char* SHARD_DB = "mem0_shard1";
constexpr const char* TENANT_SCHEMA_A = "user_ab12cd34ef56gh78";
constexpr const char* TENANT_SCHEMA_B = "user_cd34ef56gh78ij90";
constexpr const char* TENANT_SCHEMA_C = "user_ef56gh78ij90kl12";
constexpr const char* TENANT_ROLE_A = "mem0_tenant_ab12cd34ef56gh78";
constexpr const char* TENANT_ROLE_B = "mem0_tenant_cd34ef56gh78ij90";

using JsonPtr = std::unique_ptr<json_t, decltype(&json_decref)>;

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

std::unique_ptr<mem0wrap::TopologyParam> make_param(mxs::config::Specification* spec)
{
    return std::make_unique<mem0wrap::TopologyParam>(spec, "topology", "test topology");
}

JsonPtr load_json(const char* text)
{
    json_error_t error;
    JsonPtr json(json_loads(text, 0, &error), json_decref);
    REQUIRE(json);
    return json;
}

bool parse_json_topology(const char* text, mem0wrap::TopologySnapshot* topology, std::string* error = nullptr)
{
    mxs::config::Specification spec("mem0wrap-test", mxs::config::Specification::ROUTER);
    auto param = make_param(&spec);
    auto json = load_json(text);
    return param->from_json(json.get(), topology, error);
}

std::string valid_json_topology(const char* server1, const char* server2)
{
    return std::string(R"({
        "schema_version": 1,
        "generation": 12,
        "shards": {
            "shard1": {
                "database": "mem0_shard1",
                "servers": {
                    ")") + server1 + R"(": {},
                    ")" + server2 + R"(": {}
                },
                "key_hashes": [
                    ")" + HASH_B + R"(",
                    ")" + HASH_A + R"("
                ]
            }
        }
    })";
}

bool configure(mem0wrap::Router::Config* config, json_t* params)
{
    return config->specification().validate(params) && config->configure(params);
}
}

SCENARIO("mem0wrap topology parses include-section topology")
{
    run_unit_test([]() {
        create_server("mem0wrap-include-server1", 3307);
        create_server("mem0wrap-include-server2", 3308);

        auto config_text = std::string(R"(
[shard1]
type=include
servers=mem0wrap-include-server1,mem0wrap-include-server2
database=mem0_shard1
key_hashes=)") + HASH_A + "," + HASH_B + R"(

[Mem0-Service]
type=service
router=mem0wrap
topology=shard1
)";

        auto parsed = mxb::ini::parse_config_text_to_map(config_text);
        REQUIRE(parsed.errors.empty());

        config_clear_include_section_registry();
        ConfigSectionMap context;
        REQUIRE(config_add_to_context("mem0wrap-topology-test",
                                      ConfigSection::SourceType::MAIN,
                                      parsed.config,
                                      context));

        mxs::config::Specification spec("mem0wrap-test", mxs::config::Specification::ROUTER);
        auto param = make_param(&spec);

        mem0wrap::TopologySnapshot topology;
        std::string error;
        REQUIRE(param->from_string("shard1", &topology, &error));
        CHECK(topology.generation == 0);
        REQUIRE(topology.shards.count("shard1") == 1);
        const auto& shard = topology.shards.at("shard1");
        CHECK(shard.server_names.size() == 2);
        CHECK(shard.database == SHARD_DB);
        CHECK(shard.key_hashes.size() == 2);
        CHECK(topology.hash_to_route.at(HASH_A).shard_id == "shard1");
        CHECK(topology.hash_to_route.at(HASH_A).tenant_schema == TENANT_SCHEMA_A);
        CHECK(topology.hash_to_route.at(HASH_A).tenant_role == TENANT_ROLE_A);
        CHECK(topology.hash_to_route.at(HASH_B).tenant_schema == TENANT_SCHEMA_B);
    });
}

SCENARIO("mem0wrap topology parses REST shard-scoped JSON")
{
    run_unit_test([]() {
        create_server("mem0wrap-json-server1", 3311);
        create_server("mem0wrap-json-server2", 3312);

        mem0wrap::TopologySnapshot topology;
        auto json = valid_json_topology("mem0wrap-json-server1", "mem0wrap-json-server2");
        REQUIRE(parse_json_topology(json.c_str(), &topology));

        CHECK(topology.schema_version == 1);
        CHECK(topology.generation == 12);
        REQUIRE(topology.shards.count("shard1") == 1);
        CHECK(topology.shards.at("shard1").database == SHARD_DB);
        CHECK(topology.hash_to_route.at(HASH_A).shard_id == "shard1");
        CHECK(topology.hash_to_route.at(HASH_A).tenant_schema == TENANT_SCHEMA_A);
        CHECK(mem0wrap::tenant_schema_from_api_key_hash(HASH_C) == TENANT_SCHEMA_C);

        JsonPtr dumped(mem0wrap::topology_to_json(topology), json_decref);
        REQUIRE(json_is_object(dumped.get()));
        CHECK(json_object_get(dumped.get(), "shards"));

        mem0wrap::TopologySnapshot round_trip;
        mxs::config::Specification spec("mem0wrap-test", mxs::config::Specification::ROUTER);
        auto param = make_param(&spec);
        REQUIRE(param->from_json(dumped.get(), &round_trip));
        CHECK(round_trip == topology);
    });
}

SCENARIO("mem0wrap topology rejects invalid JSON definitions")
{
    run_unit_test([]() {
        create_server("mem0wrap-invalid-server1", 3321);
        create_server("mem0wrap-invalid-server2", 3322);

        // Duplicate key hash across shards.
        {
            auto json = std::string(R"({
                "schema_version": 1,
                "generation": 1,
                "shards": {
                    "shard1": {
                        "database": "mem0_shard1",
                        "servers": {"mem0wrap-invalid-server1": {}},
                        "key_hashes": [")") + HASH_A + R"("]
                    },
                    "shard2": {
                        "database": "mem0_shard2",
                        "servers": {"mem0wrap-invalid-server2": {}},
                        "key_hashes": [")" + HASH_A + R"("]
                    }
                }
            })";
            mem0wrap::TopologySnapshot topology;
            CHECK_FALSE(parse_json_topology(json.c_str(), &topology));
        }

        // Unknown server.
        {
            auto json = std::string(R"({
                "schema_version": 1,
                "generation": 1,
                "shards": {
                    "shard1": {
                        "database": "mem0_shard1",
                        "servers": {"mem0wrap-missing-server": {}},
                        "key_hashes": [")") + HASH_A + R"("]
                    }
                }
            })";
            mem0wrap::TopologySnapshot topology;
            CHECK_FALSE(parse_json_topology(json.c_str(), &topology));
        }

        // Empty servers object.
        {
            auto json = std::string(R"({
                "schema_version": 1,
                "generation": 1,
                "shards": {"shard1": {"database": "mem0_shard1", "servers": {}, "key_hashes": [")") + HASH_A + R"("]}}
            })";
            mem0wrap::TopologySnapshot topology;
            CHECK_FALSE(parse_json_topology(json.c_str(), &topology));
        }

        // Missing key_hashes.
        {
            auto json = R"({
                "schema_version": 1,
                "generation": 1,
                "shards": {"shard1": {"database": "mem0_shard1", "servers": {"mem0wrap-invalid-server1": {}}}}
            })";
            mem0wrap::TopologySnapshot topology;
            CHECK_FALSE(parse_json_topology(json, &topology));
        }

        // Invalid key_hashes type.
        {
            auto json = R"({
                "schema_version": 1,
                "generation": 1,
                "shards": {
                    "shard1": {
                        "database": "mem0_shard1",
                        "servers": {"mem0wrap-invalid-server1": {}},
                        "key_hashes": {}
                    }
                }
            })";
            mem0wrap::TopologySnapshot topology;
            CHECK_FALSE(parse_json_topology(json, &topology));
        }

        // Invalid hash: missing tenant id.
        {
            auto json = R"({
                "schema_version": 1,
                "generation": 1,
                "shards": {
                    "shard1": {
                        "database": "mem0_shard1",
                        "servers": {"mem0wrap-invalid-server1": {}},
                        "key_hashes": [
                            "hmac-sha256:aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"
                        ]
                    }
                }
            })";
            mem0wrap::TopologySnapshot topology;
            CHECK_FALSE(parse_json_topology(json, &topology));
        }

        // Invalid tenant id.
        {
            auto json = R"({
                "schema_version": 1,
                "generation": 1,
                "shards": {
                    "shard1": {
                        "database": "mem0_shard1",
                        "servers": {"mem0wrap-invalid-server1": {}},
                        "key_hashes": [
                            "hmac-sha256:aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa-ab12cd34ef56_h78"
                        ]
                    }
                }
            })";
            mem0wrap::TopologySnapshot topology;
            CHECK_FALSE(parse_json_topology(json, &topology));
        }

        // Server object must remain empty.
        {
            auto json = std::string(R"({
                "schema_version": 1,
                "generation": 1,
                "shards": {
                    "shard1": {
                        "database": "mem0_shard1",
                        "servers": {"mem0wrap-invalid-server1": {"key_hashes": []}},
                        "key_hashes": [")") + HASH_A + R"("]
                    }
                }
            })";
            mem0wrap::TopologySnapshot topology;
            CHECK_FALSE(parse_json_topology(json.c_str(), &topology));
        }

        // Shard with no key hashes.
        {
            auto json = R"({
                "schema_version": 1,
                "generation": 1,
                "shards": {
                    "shard1": {
                        "database": "mem0_shard1",
                        "servers": {"mem0wrap-invalid-server1": {}},
                        "key_hashes": []
                    }
                }
            })";
            mem0wrap::TopologySnapshot topology;
            CHECK_FALSE(parse_json_topology(json, &topology));
        }

        // Invalid generation.
        {
            auto json = std::string(R"({
                "schema_version": 1,
                "generation": -1,
                "shards": {
                    "shard1": {
                        "database": "mem0_shard1",
                        "servers": {"mem0wrap-invalid-server1": {}},
                        "key_hashes": [")") + HASH_A + R"("]
                    }
                }
            })";
            mem0wrap::TopologySnapshot topology;
            CHECK_FALSE(parse_json_topology(json.c_str(), &topology));
        }
    });
}

SCENARIO("mem0wrap topology rejects invalid include-section definitions")
{
    run_unit_test([]() {
        create_server("mem0wrap-invalid-include-server1", 3323);

        auto config_text = std::string("[shard1]\n"
                                       "type=include\n"
                                       "servers=mem0wrap-invalid-include-server1\n"
                                       "key_hashes.mem0wrap-invalid-include-server1=")
            + HASH_A + "\n\n"
            + "[shard2]\n"
              "type=include\n"
              "servers=mem0wrap-invalid-include-server1\n"
              "database=mem0_shard2\n"
              "api_key_hashes="
            + HASH_B + "\n\n"
            + "[shard3]\n"
              "type=include\n"
              "servers=mem0wrap-invalid-include-server1\n"
              "database=mem0_shard3\n"
              "key_hashes="
              "hmac-sha256:cccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccc_bad\n";

        auto parsed = mxb::ini::parse_config_text_to_map(config_text);
        REQUIRE(parsed.errors.empty());

        config_clear_include_section_registry();
        ConfigSectionMap context;
        REQUIRE(config_add_to_context("mem0wrap-topology-test",
                                      ConfigSection::SourceType::MAIN,
                                      parsed.config,
                                      context));

        mxs::config::Specification spec("mem0wrap-test", mxs::config::Specification::ROUTER);
        auto param = make_param(&spec);
        mem0wrap::TopologySnapshot topology;

        CHECK_FALSE(param->from_string("shard1", &topology));
        CHECK_FALSE(param->from_string("shard2", &topology));
        CHECK_FALSE(param->from_string("shard3", &topology));
        CHECK_FALSE(param->from_string("missing-shard", &topology));
    });
}

SCENARIO("mem0wrap invalid runtime topology does not replace current snapshot")
{
    run_unit_test([]() {
        create_server("mem0wrap-runtime-server1", 3331);
        create_server("mem0wrap-runtime-server2", 3332);

        mem0wrap::Router::Config config("mem0wrap-runtime-service");

        JsonPtr params(json_object(), json_decref);
        auto valid = load_json(valid_json_topology("mem0wrap-runtime-server1", "mem0wrap-runtime-server2").c_str());
        json_object_set(params.get(), "topology", valid.get());
        REQUIRE(configure(&config, params.get()));

        auto before = config.topology().get_master_ref();
        REQUIRE(before->generation == 12);

        JsonPtr invalid_params(json_object(), json_decref);
        auto invalid = load_json((std::string(R"({
            "schema_version": 1,
            "generation": 13,
            "shards": {
                "shard1": {
                    "servers": {"mem0wrap-unknown-runtime-server": {}},
                    "key_hashes": [")")
            + HASH_D + R"("]
                }
            }
        })").c_str());
        json_object_set(invalid_params.get(), "topology", invalid.get());

        CHECK_FALSE(configure(&config, invalid_params.get()));
        auto after = config.topology().get_master_ref();
        CHECK(*after == *before);
    });
}

SCENARIO("mem0wrap topology mapping JSON describes current routing state")
{
    run_unit_test([]() {
        {
            mem0wrap::TopologySnapshot empty;
            JsonPtr mapping(mem0wrap::topology_mapping_to_json(empty), json_decref);

            REQUIRE(json_is_object(mapping.get()));
            CHECK(json_boolean_value(json_object_get(mapping.get(), "configured")) == 0);
            CHECK(json_integer_value(json_object_get(mapping.get(), "schema_version")) == 1);
            CHECK(json_integer_value(json_object_get(mapping.get(), "generation")) == 0);
            REQUIRE(json_is_array(json_object_get(mapping.get(), "shards")));
            CHECK(json_array_size(json_object_get(mapping.get(), "shards")) == 0);
        }

        auto* server1 = create_server("mem0wrap-mapping-server1", 3351);
        auto* server2 = create_server("mem0wrap-mapping-server2", 3352);

        mem0wrap::TopologySnapshot topology;
        auto json = valid_json_topology("mem0wrap-mapping-server1", "mem0wrap-mapping-server2");
        REQUIRE(parse_json_topology(json.c_str(), &topology));

        server1->set_status(SERVER_RUNNING | SERVER_MASTER);
        server2->set_status(SERVER_RUNNING | SERVER_SLAVE);

        JsonPtr mapping(mem0wrap::topology_mapping_to_json(topology), json_decref);
        REQUIRE(json_is_object(mapping.get()));
        CHECK(json_boolean_value(json_object_get(mapping.get(), "configured")) == 1);
        CHECK(json_integer_value(json_object_get(mapping.get(), "schema_version")) == 1);
        CHECK(json_integer_value(json_object_get(mapping.get(), "generation")) == 12);

        auto* shards = json_object_get(mapping.get(), "shards");
        REQUIRE(json_is_array(shards));
        REQUIRE(json_array_size(shards) == 1);

        auto* shard = json_array_get(shards, 0);
        CHECK(std::string(json_string_value(json_object_get(shard, "id"))) == "shard1");
        CHECK(std::string(json_string_value(json_object_get(shard, "database"))) == SHARD_DB);
        CHECK(std::string(json_string_value(json_object_get(shard, "routing_status"))) == "ok");
        CHECK(std::string(json_string_value(json_object_get(shard, "current_master")))
              == "mem0wrap-mapping-server1");

        auto* servers = json_object_get(shard, "servers");
        REQUIRE(json_is_array(servers));
        REQUIRE(json_array_size(servers) == 2);
        auto* first_server = json_array_get(servers, 0);
        CHECK(std::string(json_string_value(json_object_get(first_server, "name")))
              == "mem0wrap-mapping-server1");
        CHECK(std::string(json_string_value(json_object_get(first_server, "address"))) == "127.0.0.1");
        CHECK(json_integer_value(json_object_get(first_server, "port")) == 3351);
        CHECK(std::string(json_string_value(json_object_get(first_server, "state"))).find("Master")
              != std::string::npos);
        CHECK(json_boolean_value(json_object_get(first_server, "current_master")) == 1);
        CHECK(json_boolean_value(json_object_get(json_array_get(servers, 1), "current_master")) == 0);

        auto* routes = json_object_get(shard, "routes");
        REQUIRE(json_is_array(routes));
        REQUIRE(json_array_size(routes) == 2);
        auto* first_route = json_array_get(routes, 0);
        CHECK(std::string(json_string_value(json_object_get(first_route, "api_key_hash"))) == HASH_B);
        CHECK(std::string(json_string_value(json_object_get(first_route, "tenant_schema"))) == TENANT_SCHEMA_B);
        CHECK(std::string(json_string_value(json_object_get(first_route, "tenant_role"))) == TENANT_ROLE_B);
        CHECK(json_object_get(first_route, "api_key") == nullptr);

        server1->clear_status(SERVER_MASTER);
        mapping.reset(mem0wrap::topology_mapping_to_json(topology));
        shard = json_array_get(json_object_get(mapping.get(), "shards"), 0);
        CHECK(std::string(json_string_value(json_object_get(shard, "routing_status"))) == "no_running_master");
        CHECK(json_is_null(json_object_get(shard, "current_master")));

        server1->set_status(SERVER_MASTER);
        server2->set_status(SERVER_MASTER);
        mapping.reset(mem0wrap::topology_mapping_to_json(topology));
        shard = json_array_get(json_object_get(mapping.get(), "shards"), 0);
        CHECK(std::string(json_string_value(json_object_get(shard, "routing_status")))
              == "multiple_running_masters");
        CHECK(json_is_null(json_object_get(shard, "current_master")));
    });
}

SCENARIO("mem0wrap route selector uses current running master")
{
    run_unit_test([]() {
        auto* server1 = create_server("mem0wrap-route-server1", 3341);
        auto* server2 = create_server("mem0wrap-route-server2", 3342);

        mem0wrap::TopologySnapshot topology;
        auto json = valid_json_topology("mem0wrap-route-server1", "mem0wrap-route-server2");
        REQUIRE(parse_json_topology(json.c_str(), &topology));

        server1->set_status(SERVER_RUNNING | SERVER_MASTER);
        server2->set_status(SERVER_RUNNING | SERVER_SLAVE);

        auto decision = mem0wrap::select_route(topology, HASH_A);
        REQUIRE(decision.status == mem0wrap::RouteStatus::OK);
        CHECK(decision.shard_id == "shard1");
        CHECK(decision.server == server1);
        CHECK(decision.shard_database == SHARD_DB);
        CHECK(decision.tenant_schema == TENANT_SCHEMA_A);
        CHECK(decision.tenant_role == TENANT_ROLE_A);

        server1->clear_status(SERVER_MASTER);
        server1->set_status(SERVER_SLAVE);
        server2->clear_status(SERVER_SLAVE);
        server2->set_status(SERVER_MASTER);

        decision = mem0wrap::select_route(topology, HASH_A);
        REQUIRE(decision.status == mem0wrap::RouteStatus::OK);
        CHECK(decision.server == server2);
        CHECK(decision.shard_database == SHARD_DB);

        server2->clear_status(SERVER_RUNNING);
        decision = mem0wrap::select_route(topology, HASH_A);
        CHECK(decision.status == mem0wrap::RouteStatus::NO_RUNNING_MASTER);

        server1->set_status(SERVER_RUNNING | SERVER_MASTER);
        server2->set_status(SERVER_RUNNING | SERVER_MASTER);
        decision = mem0wrap::select_route(topology, HASH_A);
        CHECK(decision.status == mem0wrap::RouteStatus::MULTIPLE_RUNNING_MASTERS);

        decision = mem0wrap::select_route(topology, HASH_C);
        CHECK(decision.status == mem0wrap::RouteStatus::UNKNOWN_API_KEY);

        mem0wrap::TopologySnapshot inconsistent_topology;
        mem0wrap::ShardTopology unrelated_shard;
        unrelated_shard.id = "unrelated";
        inconsistent_topology.shards.emplace(unrelated_shard.id, std::move(unrelated_shard));
        inconsistent_topology.hash_to_route.emplace(
            HASH_A,
            mem0wrap::HashRoute {"missing-shard", TENANT_SCHEMA_A, TENANT_ROLE_A});
        decision = mem0wrap::select_route(inconsistent_topology, HASH_A);
        CHECK(decision.status == mem0wrap::RouteStatus::INVALID_TOPOLOGY);
        CHECK(decision.message.find("missing-shard") != std::string::npos);

        mem0wrap::TopologySnapshot empty_topology;
        decision = mem0wrap::select_route(empty_topology, HASH_A);
        CHECK(decision.status == mem0wrap::RouteStatus::TOPOLOGY_MISSING);
    });
}
