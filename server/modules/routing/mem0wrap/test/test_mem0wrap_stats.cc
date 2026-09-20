#include "mem0wrap_stats.hh"

#include <catch2/catch_test_macros.hpp>

#include <memory>

using namespace std::chrono_literals;

namespace
{
using JsonPtr = std::unique_ptr<json_t, decltype(&json_decref)>;

json_t* field(json_t* object, const char* name)
{
    auto* value = json_object_get(object, name);
    REQUIRE(value);
    return value;
}

int64_t integer_field(json_t* object, const char* name)
{
    auto* value = field(object, name);
    REQUIRE(json_is_integer(value));
    return json_integer_value(value);
}

double number_field(json_t* object, const char* name)
{
    auto* value = field(object, name);
    REQUIRE(json_is_number(value));
    return json_number_value(value);
}

std::string string_field(json_t* object, const char* name)
{
    auto* value = field(object, name);
    REQUIRE(json_is_string(value));
    return json_string_value(value);
}

json_t* find_dimension(json_t* dimensions, const char* api_type)
{
    size_t index;
    json_t* value;
    json_array_foreach(dimensions, index, value)
    {
        if (string_field(value, "api_type") == api_type)
        {
            return value;
        }
    }
    return nullptr;
}
}

SCENARIO("mem0wrap request stats classify mem0 API types")
{
    using mem0wrap::classify_api_type;

    CHECK(classify_api_type("GET", "/v1/ping/") == "ping");
    CHECK(classify_api_type("post", "/v1/memories") == "add");
    CHECK(classify_api_type("POST", "/v2/memories/search/") == "search");
    CHECK(classify_api_type("GET", "/v3/memories/") == "list");
    CHECK(classify_api_type("GET", "/v1/memories/mem-1/") == "get");
    CHECK(classify_api_type("PUT", "/v1/memories/mem-1/") == "update");
    CHECK(classify_api_type("DELETE", "/v1/memories/mem-1/") == "delete");
    CHECK(classify_api_type("GET", "/v3/memories/mem-1/history/") == "history");
    CHECK(classify_api_type("GET", "/v1/entities/") == "entities");
    CHECK(classify_api_type("DELETE", "/v2/entities/person/alice/") == "entities");
    CHECK(classify_api_type("POST", "/v1/memories/reset/") == "unknown");
}

SCENARIO("mem0wrap request stats render empty diagnostics")
{
    mem0wrap::RequestStats stats;
    JsonPtr root(stats.to_json(), json_decref);

    auto* total = field(root.get(), "total");
    CHECK(integer_field(total, "requests") == 0);
    CHECK(integer_field(total, "successes") == 0);
    CHECK(integer_field(total, "failures") == 0);
    CHECK(integer_field(total, "total_duration_ms") == 0);
    CHECK(number_field(total, "avg_duration_ms") == 0.0);
    CHECK(integer_field(total, "min_duration_ms") == 0);
    CHECK(integer_field(total, "max_duration_ms") == 0);

    auto* dimensions = field(root.get(), "dimensions");
    REQUIRE(json_is_array(dimensions));
    CHECK(json_array_size(dimensions) == 0);
}

SCENARIO("mem0wrap request stats aggregate totals and dimensions")
{
    mem0wrap::RequestStats stats;
    auto add_key = mem0wrap::make_request_stat_key("POST", "/v1/memories/", "tenant1", "shard1");
    auto search_key = mem0wrap::make_request_stat_key("POST", "/v1/search/", "tenant1", "shard1");

    stats.record(add_key, 200, 5ms);
    stats.record(add_key, 503, 15ms);
    stats.record(search_key, 201, 1ms);

    JsonPtr root(stats.to_json(), json_decref);
    auto* total = field(root.get(), "total");
    CHECK(integer_field(total, "requests") == 3);
    CHECK(integer_field(total, "successes") == 2);
    CHECK(integer_field(total, "failures") == 1);
    CHECK(integer_field(total, "total_duration_ms") == 21);
    CHECK(number_field(total, "avg_duration_ms") == 7.0);
    CHECK(integer_field(total, "min_duration_ms") == 1);
    CHECK(integer_field(total, "max_duration_ms") == 15);

    auto* dimensions = field(root.get(), "dimensions");
    REQUIRE(json_is_array(dimensions));
    REQUIRE(json_array_size(dimensions) == 2);

    auto* add = find_dimension(dimensions, "add");
    REQUIRE(add);
    CHECK(string_field(add, "tenant") == "tenant1");
    CHECK(string_field(add, "shard_id") == "shard1");
    CHECK(integer_field(add, "requests") == 2);
    CHECK(integer_field(add, "successes") == 1);
    CHECK(integer_field(add, "failures") == 1);
    CHECK(integer_field(add, "total_duration_ms") == 20);
    CHECK(number_field(add, "avg_duration_ms") == 10.0);
    CHECK(integer_field(add, "min_duration_ms") == 5);
    CHECK(integer_field(add, "max_duration_ms") == 15);

    auto* search = find_dimension(dimensions, "search");
    REQUIRE(search);
    CHECK(integer_field(search, "requests") == 1);
    CHECK(integer_field(search, "successes") == 1);
    CHECK(integer_field(search, "failures") == 0);
}

SCENARIO("mem0wrap request stats normalize missing dimensions")
{
    auto key = mem0wrap::make_request_stat_key("GET", "/not-supported/", "", "");
    CHECK(key.api_type == "unknown");
    CHECK(key.tenant == "unknown");
    CHECK(key.shard_id == "unknown");
}
