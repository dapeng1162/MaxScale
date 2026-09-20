#include "mem0_protocol_info.hh"

#include <catch2/catch_test_macros.hpp>

SCENARIO("mem0protocol envelope packet preserves request data")
{
    mem0::protocol::RequestEnvelope envelope;
    envelope.request_id = 7;
    envelope.method = "POST";
    envelope.path = "/v1/memories/";
    envelope.query_params.emplace("user_id", "u1");
    envelope.headers.emplace("content-type", "application/json");
    envelope.trace_context.emplace("traceparent",
                                   "00-4bf92f3577b34da6a3ce929d0e0e4736-00f067aa0ba902b7-01");
    envelope.body = R"({"messages":[]})";
    envelope.api_key_hash =
        "hmac-sha256:0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef-ab12cd34ef56gh78";
    envelope.keep_alive = true;

    auto packet = mem0::protocol::create_request_packet(std::move(envelope));
    auto info = mem0::protocol::get_request_info(packet);

    REQUIRE(info);
    CHECK(info->request_id() == 7);
    CHECK(info->envelope().method == "POST");
    CHECK(info->envelope().path == "/v1/memories/");
    CHECK(info->envelope().query_params.at("user_id") == "u1");
    CHECK(info->envelope().headers.at("content-type") == "application/json");
    CHECK(info->envelope().trace_context.at("traceparent")
          == "00-4bf92f3577b34da6a3ce929d0e0e4736-00f067aa0ba902b7-01");
    CHECK(info->envelope().body == R"({"messages":[]})");
    CHECK(info->envelope().api_key_hash
          == "hmac-sha256:0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef-ab12cd34ef56gh78");
    CHECK(info->envelope().keep_alive);
}

SCENARIO("mem0protocol response packet preserves response data")
{
    mem0::protocol::ResponseEnvelope envelope;
    envelope.request_id = 11;
    envelope.status = 202;
    envelope.headers.emplace("x-test", "true");
    envelope.body = R"({"ok":true})";
    envelope.close_connection = true;

    auto packet = mem0::protocol::create_response_packet(std::move(envelope));
    auto info = mem0::protocol::get_response_info(packet);

    REQUIRE(info);
    CHECK(info->request_id() == 11);
    CHECK(info->envelope().status == 202);
    CHECK(info->envelope().headers.at("x-test") == "true");
    CHECK(info->envelope().body == R"({"ok":true})");
    CHECK(info->envelope().close_connection);
}
