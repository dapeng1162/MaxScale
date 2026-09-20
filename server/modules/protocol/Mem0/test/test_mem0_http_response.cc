#include "mem0_http_response.hh"

#include <catch2/catch_test_macros.hpp>

#include <string>

namespace
{
std::string as_string(GWBUF&& buffer)
{
    return std::string(reinterpret_cast<const char*>(buffer.data()), buffer.length());
}

std::string body_of(const std::string& response)
{
    auto pos = response.find("\r\n\r\n");
    return pos == std::string::npos ? std::string() : response.substr(pos + 4);
}
}

SCENARIO("mem0protocol response builder renders unauthorized and custom headers")
{
    mem0::protocol::ResponseEnvelope response;
    response.request_id = 42;
    response.status = 401;
    response.headers.emplace("x-test", "true");
    response.body = R"({"detail":"Invalid API key"})";

    auto raw = as_string(mem0::protocol::build_http_response(response, false));

    CHECK(raw.find("HTTP/1.1 401 Unauthorized\r\n") == 0);
    CHECK(raw.find("Content-Type: application/json\r\n") != std::string::npos);
    CHECK(raw.find("x-test: true\r\n") != std::string::npos);
    CHECK(raw.find("Connection: close\r\n") != std::string::npos);
    CHECK(body_of(raw).find(R"("request_id":42)") != std::string::npos);
}

SCENARIO("mem0protocol response builder honors keep-alive")
{
    mem0::protocol::ResponseEnvelope response;
    response.status = 200;
    response.body = R"({"ok":true})";

    auto raw = as_string(mem0::protocol::build_http_response(response, true));

    CHECK(raw.find("HTTP/1.1 200 OK\r\n") == 0);
    CHECK(raw.find("Connection: keep-alive\r\n") != std::string::npos);
    CHECK(body_of(raw) == R"({"ok":true})");
    CHECK(body_of(raw).find("request_id") == std::string::npos);
}

SCENARIO("mem0protocol response builder wraps non-json error bodies")
{
    mem0::protocol::ResponseEnvelope response;
    response.request_id = 9;
    response.status = 500;
    response.body = "plain failure";

    auto raw = as_string(mem0::protocol::build_http_response(response, false));
    auto body = body_of(raw);

    CHECK(raw.find("HTTP/1.1 500 Internal Server Error\r\n") == 0);
    CHECK(body.find(R"("error":"mem0_error")") != std::string::npos);
    CHECK(body.find(R"("message":"plain failure")") != std::string::npos);
    CHECK(body.find(R"("request_id":9)") != std::string::npos);
}
