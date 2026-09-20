#include "mem0_http_parser.hh"

#include <catch2/catch_test_macros.hpp>

using mem0::protocol::ErrorCode;
using mem0::protocol::ParserLimits;
using mem0::protocol::http::ParseStatus;
using mem0::protocol::parse_mem0_request;

namespace
{
ParserLimits limits()
{
    ParserLimits rval;
    rval.max_header_size = 256;
    rval.max_body_size = 128;
    rval.max_api_key_hash_len = 128;
    return rval;
}

const std::string VALID_HASH =
    "hmac-sha256:0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef-ab12cd34ef56gh78";
}

SCENARIO("mem0protocol parser builds an authenticated request envelope")
{
    auto raw = std::string(
        "POST /v1/memories/?user_id=u1 HTTP/1.1\r\n"
        "Host: localhost\r\n"
        "Authorization: Token ") + VALID_HASH + "\r\n"
        "traceparent: 00-4bf92f3577b34da6a3ce929d0e0e4736-00f067aa0ba902b7-01\r\n"
        "tracestate: test=1\r\n"
        "baggage: tenant=alpha\r\n"
        "Content-Type: application/json\r\n"
        "Content-Length: 15\r\n"
        "\r\n"
        "{\"messages\":[]}";

    auto parse_limits = limits();
    parse_limits.max_header_size = 512;
    auto parsed = parse_mem0_request(raw, parse_limits);

    REQUIRE(parsed.status == ParseStatus::COMPLETE);
    REQUIRE(parsed.request.has_value());
    CHECK(parsed.request->api_key_hash == VALID_HASH);
    CHECK(parsed.request->request.method == "POST");
    CHECK(parsed.request->request.path == "/v1/memories/");
    CHECK(parsed.request->request.query_params.at("user_id") == "u1");
    CHECK(parsed.request->request.body == R"({"messages":[]})");
    CHECK(parsed.request->request.headers.count("authorization") == 0);
    CHECK(parsed.request->request.headers.at("traceparent")
          == "00-4bf92f3577b34da6a3ce929d0e0e4736-00f067aa0ba902b7-01");
    auto envelope = mem0::protocol::build_envelope(7, *parsed.request);
    CHECK(envelope.trace_context.at("traceparent")
          == "00-4bf92f3577b34da6a3ce929d0e0e4736-00f067aa0ba902b7-01");
    CHECK(envelope.trace_context.at("tracestate") == "test=1");
    CHECK(envelope.trace_context.at("baggage") == "tenant=alpha");
}

SCENARIO("mem0protocol parser rejects invalid api key hashes")
{
    SECTION("missing authorization")
    {
        auto parsed = parse_mem0_request("GET /v1/ping/ HTTP/1.1\r\nHost: localhost\r\n\r\n", limits());
        CHECK(parsed.status == ParseStatus::ERROR);
        CHECK(parsed.http_status == 401);
        CHECK(parsed.error_code == ErrorCode::INVALID_API_KEY);
    }

    SECTION("wrong scheme")
    {
        auto raw = std::string(
            "GET /v1/ping/ HTTP/1.1\r\n"
            "Host: localhost\r\n"
            "Authorization: Bearer ") + VALID_HASH + "\r\n"
            "\r\n";
        auto parsed = parse_mem0_request(raw, limits());
        CHECK(parsed.status == ParseStatus::ERROR);
        CHECK(parsed.http_status == 401);
    }

    SECTION("empty token")
    {
        auto raw = std::string(
            "GET /v1/ping/ HTTP/1.1\r\n"
            "Host: localhost\r\n"
            "Authorization: Token \r\n"
            "\r\n");
        auto parsed = parse_mem0_request(raw, limits());
        CHECK(parsed.status == ParseStatus::ERROR);
        CHECK(parsed.http_status == 401);
    }

    SECTION("raw key")
    {
        auto raw = std::string(
            "GET /v1/ping/ HTTP/1.1\r\n"
            "Host: localhost\r\n"
            "Authorization: Token test-key\r\n"
            "\r\n");
        auto parsed = parse_mem0_request(raw, limits());
        CHECK(parsed.status == ParseStatus::ERROR);
        CHECK(parsed.http_status == 401);
    }

    SECTION("non-hex hash")
    {
        auto raw = std::string(
            "GET /v1/ping/ HTTP/1.1\r\n"
            "Host: localhost\r\n"
            "Authorization: Token hmac-sha256:0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdeg-ab12cd34ef56gh78\r\n"
            "\r\n");
        auto parsed = parse_mem0_request(raw, limits());
        CHECK(parsed.status == ParseStatus::ERROR);
        CHECK(parsed.http_status == 401);
    }

    SECTION("uppercase hash")
    {
        auto raw = std::string(
            "GET /v1/ping/ HTTP/1.1\r\n"
            "Host: localhost\r\n"
            "Authorization: Token hmac-sha256:0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdeF-ab12cd34ef56gh78\r\n"
            "\r\n");
        auto parsed = parse_mem0_request(raw, limits());
        CHECK(parsed.status == ParseStatus::ERROR);
        CHECK(parsed.http_status == 401);
    }

    SECTION("missing database id")
    {
        auto raw = std::string(
            "GET /v1/ping/ HTTP/1.1\r\n"
            "Host: localhost\r\n"
            "Authorization: Token hmac-sha256:0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef\r\n"
            "\r\n");
        auto parsed = parse_mem0_request(raw, limits());
        CHECK(parsed.status == ParseStatus::ERROR);
        CHECK(parsed.http_status == 401);
    }

    SECTION("invalid database id")
    {
        auto raw = std::string(
            "GET /v1/ping/ HTTP/1.1\r\n"
            "Host: localhost\r\n"
            "Authorization: Token hmac-sha256:0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef-ab12cd34ef56_h78\r\n"
            "\r\n");
        auto parsed = parse_mem0_request(raw, limits());
        CHECK(parsed.status == ParseStatus::ERROR);
        CHECK(parsed.http_status == 401);
    }

    SECTION("too long token")
    {
        auto raw = std::string(
            "GET /v1/ping/ HTTP/1.1\r\n"
            "Host: localhost\r\n"
            "Authorization: Token ") + VALID_HASH + "0\r\n"
            "\r\n";
        auto parsed = parse_mem0_request(raw, limits());
        CHECK(parsed.status == ParseStatus::ERROR);
        CHECK(parsed.http_status == 401);
    }
}

SCENARIO("mem0protocol parser validates body shape and limits")
{
    SECTION("GET with body is rejected")
    {
        auto raw = std::string(
            "GET /v1/ping/ HTTP/1.1\r\n"
            "Host: localhost\r\n"
            "Authorization: Token ") + VALID_HASH + "\r\n"
            "Content-Length: 2\r\n"
            "\r\n"
            "{}";
        auto parsed = parse_mem0_request(raw, limits());
        CHECK(parsed.status == ParseStatus::ERROR);
        CHECK(parsed.error_code == ErrorCode::INVALID_REQUEST_BODY);
    }

    SECTION("POST array body is rejected")
    {
        auto raw = std::string(
            "POST /v1/memories/ HTTP/1.1\r\n"
            "Host: localhost\r\n"
            "Authorization: Token ") + VALID_HASH + "\r\n"
            "Content-Length: 2\r\n"
            "\r\n"
            "[]";
        auto parsed = parse_mem0_request(raw, limits());
        CHECK(parsed.status == ParseStatus::ERROR);
        CHECK(parsed.error_code == ErrorCode::INVALID_REQUEST_BODY);
    }

    SECTION("oversized header is rejected")
    {
        auto raw = std::string(
            "GET /v1/ping/ HTTP/1.1\r\n"
            "Host: localhost\r\n"
            "X-Large: ");
        raw.append(300, 'x');
        auto parsed = parse_mem0_request(raw, limits());
        CHECK(parsed.status == ParseStatus::ERROR);
        CHECK(parsed.error == "headers too large");
    }
}
