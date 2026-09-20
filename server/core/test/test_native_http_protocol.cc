#include <native_http/native_http.hh>

#include <catch2/catch_test_macros.hpp>

namespace
{
std::string as_string(GWBUF&& buffer)
{
    return std::string(reinterpret_cast<const char*>(buffer.data()), buffer.length());
}
}

SCENARIO("native_http request protocol info carries structured request data")
{
    mxs::native_http::RequestData request;
    request.request_id = 42;
    request.method = mxs::native_http::Method::POST;
    request.path = "/debug/sql";
    request.query_params["trace"] = "1";
    REQUIRE(request.body.load_string(R"({"sql":"select 1"})"));
    request.keep_alive = true;

    auto packet = mxs::native_http::create_request_packet(std::move(request));
    auto info = mxs::native_http::get_request_info(packet);

    REQUIRE(info);
    CHECK(info->request_id() == 42);
    CHECK(info->method() == mxs::native_http::Method::POST);
    CHECK(info->path() == "/debug/sql");
    REQUIRE(info->query_params().contains("trace"));
    CHECK(info->query_params().at("trace") == "1");
    CHECK(info->body().get_string("sql") == "select 1");
    CHECK(info->keep_alive());
}

SCENARIO("native_http request parser percent-decodes query params")
{
    auto parsed = mxs::native_http::parse_http_request(
        "DELETE /v1/memories/?user_id=user%40email.com&app_id=%2A HTTP/1.1\r\n"
        "Host: localhost\r\n"
        "Connection: close\r\n"
        "\r\n");

    REQUIRE(parsed.status == mxs::native_http::ParseStatus::COMPLETE);
    REQUIRE(parsed.request);
    CHECK(parsed.request->path == "/v1/memories/");
    REQUIRE(parsed.request->query_params.contains("user_id"));
    REQUIRE(parsed.request->query_params.contains("app_id"));
    CHECK(parsed.request->query_params.at("user_id") == "user@email.com");
    CHECK(parsed.request->query_params.at("app_id") == "*");
}

SCENARIO("native_http request data builder parses JSON bodies when requested by the caller")
{
    mxs::native_http::RequestData request;
    std::string error;

    REQUIRE(mxs::native_http::build_request_data(1,
                                                 mxs::native_http::Method::POST,
                                                 "/any/path",
                                                 {},
                                                 {},
                                                 R"({"messages":[{"role":"user","content":"hello"}]})",
                                                 true,
                                                 mxs::native_http::RequestBodyType::JSON_OBJECT,
                                                 &request,
                                                 &error));
    CHECK(error.empty());
    CHECK(request.body.type() == mxb::Json::Type::OBJECT);
    CHECK(request.body.get_array_elems("messages").size() == 1);
}

SCENARIO("native_http request data builder rejects malformed JSON bodies")
{
    mxs::native_http::RequestData request;
    std::string error;

    CHECK_FALSE(mxs::native_http::build_request_data(1,
                                                     mxs::native_http::Method::POST,
                                                     "/any/path",
                                                     {},
                                                     {},
                                                     "{",
                                                     true,
                                                     mxs::native_http::RequestBodyType::JSON_OBJECT,
                                                     &request,
                                                     &error));
    CHECK(error == "request body must be valid JSON");

    CHECK_FALSE(mxs::native_http::build_request_data(2,
                                                     mxs::native_http::Method::POST,
                                                     "/any/path",
                                                     {},
                                                     {},
                                                     R"(["select 1"])",
                                                     true,
                                                     mxs::native_http::RequestBodyType::JSON_OBJECT,
                                                     &request,
                                                     &error));
    CHECK(error == "request body must be a JSON object");
}

SCENARIO("native_http request data builder rejects unexpected bodies")
{
    mxs::native_http::RequestData request;
    std::string error;

    CHECK_FALSE(mxs::native_http::build_request_data(1,
                                                     mxs::native_http::Method::GET,
                                                     "/ping",
                                                     {},
                                                     {},
                                                     "unexpected",
                                                     true,
                                                     mxs::native_http::RequestBodyType::NONE,
                                                     &request,
                                                     &error));
    CHECK(error == "request body is not supported");
}

SCENARIO("native_http response protocol info carries the structured response")
{
    mxs::native_http::ResponseData response;
    response.request_id = 7;
    response.status = 200;
    response.body = R"({"status":"ok"})";
    response.content_type = "application/json";

    auto packet = mxs::native_http::create_response_packet(response);
    auto info = mxs::native_http::get_response_info(packet);

    REQUIRE(info);
    CHECK(info->request_id() == 7);
    CHECK(info->status() == 200);
    CHECK(info->body() == R"({"status":"ok"})");
    CHECK(info->content_type() == "application/json");
}

SCENARIO("native_http response builder emits HTTP/1.1 responses")
{
    auto response = as_string(mxs::native_http::build_http_response(
        {7, 200, R"({"status":"ok"})", "application/json"},
        true));

    CHECK(response.find("HTTP/1.1 200 OK\r\n") == 0);
    CHECK(response.find("Connection: keep-alive\r\n") != std::string::npos);
}
