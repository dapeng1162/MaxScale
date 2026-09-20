#include "mem0wrap_mock.hh"

#include "../../../../core/internal/servermanager.hh"
#include "../../../../core/test/test_utils.hh"

#include <catch2/catch_test_macros.hpp>
#include <maxscale/cn_strings.hh>

namespace
{
SERVER* create_server(const char* name)
{
    mxs::ConfigParameters params;
    params.set(CN_ADDRESS, "127.0.0.1");
    params.set(CN_PORT, "3306");
    auto* server = ServerManager::create_server(name, params);
    server->clear_status(SERVER_NEED_DNS);
    return server;
}
}

SCENARIO("mem0wrap mock response echoes request shape without raw api key")
{
    run_unit_test([]() {
        auto* server = create_server("mem0wrap-mock-server");

        mem0::protocol::RequestEnvelope request;
        request.request_id = 3;
        request.method = "POST";
        request.path = "/v1/memories/";
        request.query_params.emplace("user_id", "u1");
        request.body = R"({"messages":[]})";
        request.api_key_hash =
            "hmac-sha256:0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef-ab12cd34ef56gh78";

        mem0wrap::RouteDecision decision;
        decision.status = mem0wrap::RouteStatus::OK;
        decision.generation = 12;
        decision.shard_id = "shard1";
        decision.server = server;
        decision.shard_database = "mem0_shard1";
        decision.tenant_schema = "user_ab12cd34ef56gh78";
        decision.tenant_role = "mem0_tenant_ab12cd34ef56gh78";

        auto response = mem0wrap::make_mock_response(request, decision);

        CHECK(response.request_id == 3);
        CHECK(response.status == 200);
        CHECK(response.headers.at("x-mem0wrap-mock") == "true");
        CHECK(response.body.find(R"("router":"mem0wrap")") != std::string::npos);
        CHECK(response.body.find(R"("api_key_hash_seen":true)") != std::string::npos);
        CHECK(response.body.find(R"("generation":12)") != std::string::npos);
        CHECK(response.body.find(R"("shard_id":"shard1")") != std::string::npos);
        CHECK(response.body.find(R"("server":"mem0wrap-mock-server")") != std::string::npos);
        CHECK(response.body.find(R"("shard_database":"mem0_shard1")") != std::string::npos);
        CHECK(response.body.find(R"("tenant_schema":"user_ab12cd34ef56gh78")") != std::string::npos);
        CHECK(response.body.find(R"("tenant_role":"mem0_tenant_ab12cd34ef56gh78")") != std::string::npos);
        CHECK(response.body.find(request.api_key_hash) == std::string::npos);
    });
}
