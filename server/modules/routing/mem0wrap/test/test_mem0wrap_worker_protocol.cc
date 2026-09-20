#include "mem0wrap_worker_protocol.hh"

#include <catch2/catch_test_macros.hpp>

SCENARIO("mem0wrap worker protocol encodes context and request payloads")
{
    mem0wrap::WorkerRequestContext context;
    context.generation = 22;
    context.endpoint.server_name = "server1";
    context.endpoint.address = "127.0.0.1";
    context.endpoint.port = 5432;
    context.endpoint.shard_database = "mem0_shard1";
    context.endpoint.backend_user = "mem0_broker";
    context.endpoint.backend_password = "secret";
    context.tenant.shard_id = "shard1";
    context.tenant.tenant_schema = "user_ab12cd34ef56gh78";
    context.tenant.tenant_role = "mem0_tenant_ab12cd34ef56gh78";
    context.providers.llm_model = "gpt-test";
    context.providers.embedding_model = "embedding-test";
    context.providers.embedding_dimensions = 768;
    context.providers.enable_graph = true;

    auto payload = mem0wrap::make_context_payload(context);
    CHECK(payload.find(R"("generation":22)") != std::string::npos);
    CHECK(payload.find(R"("database":"mem0_shard1")") != std::string::npos);
    CHECK(payload.find(R"("schema":"user_ab12cd34ef56gh78")") != std::string::npos);
    CHECK(payload.find(R"("role":"mem0_tenant_ab12cd34ef56gh78")") != std::string::npos);
    CHECK(payload.find(R"("enable_graph":true)") != std::string::npos);

    mem0::protocol::RequestEnvelope request;
    request.request_id = 7;
    request.method = "POST";
    request.path = "/v1/memories/";
    request.query_params.emplace("user_id", "u1");
    request.headers.emplace("content-type", "application/json");
    request.trace_context.emplace("traceparent",
                                  "00-4bf92f3577b34da6a3ce929d0e0e4736-00f067aa0ba902b7-01");
    request.trace_context.emplace("baggage", "tenant=alpha");
    request.body = R"({"messages":[]})";
    request.keep_alive = true;

    auto cancel_payload = mem0wrap::make_cancel_payload("client closed");
    CHECK(cancel_payload.find(R"("reason":"client closed")") != std::string::npos);

    auto request_payload = mem0wrap::make_client_request_payload(request);
    CHECK(request_payload.find(R"("request_id":7)") != std::string::npos);
    CHECK(request_payload.find(R"("path":"/v1/memories/")") != std::string::npos);
    CHECK(request_payload.find(R"("trace_context":{"baggage":"tenant=alpha","traceparent":"00-4bf92f3577b34da6a3ce929d0e0e4736-00f067aa0ba902b7-01"})")
          != std::string::npos);
    CHECK(request_payload.find(R"("body":"{\"messages\":[]}")") != std::string::npos);
}

SCENARIO("mem0wrap worker protocol parses response payloads")
{
    auto payload = R"({
        "status": 201,
        "headers": {"content-type": "application/json"},
        "body": "{\"ok\":true}",
        "close_connection": false
    })";

    mem0::protocol::ResponseEnvelope response;
    std::string error;
    REQUIRE(mem0wrap::parse_worker_response(payload, &response, &error));
    CHECK(response.status == 201);
    CHECK(response.headers.at("content-type") == "application/json");
    CHECK(response.body == R"({"ok":true})");
    CHECK_FALSE(response.close_connection);

    CHECK(mem0wrap::worker_frame_type_name(mem0wrap::WorkerFrameType::CLIENT_RESPONSE)
          == std::string("CLIENT_RESPONSE"));
}
