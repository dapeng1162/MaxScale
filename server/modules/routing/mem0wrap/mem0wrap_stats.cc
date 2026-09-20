#include "mem0wrap_stats.hh"

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <limits>
#include <string>
#include <tuple>
#include <vector>

namespace mem0wrap
{
namespace
{
constexpr std::string_view UNKNOWN = "unknown";

struct ExactRoute
{
    std::string_view method;
    std::string_view path;
    std::string_view api_type;
};

std::string normalize_method(std::string_view method)
{
    std::string rval(method);
    std::transform(rval.begin(), rval.end(), rval.begin(), [](unsigned char ch) {
        return static_cast<char>(std::toupper(ch));
    });
    return rval;
}

std::string normalize_path(std::string_view path)
{
    std::string rval(path);
    if (rval.empty() || rval.front() != '/')
    {
        rval.insert(rval.begin(), '/');
    }
    if (rval.back() != '/')
    {
        rval.push_back('/');
    }
    return rval;
}

std::string exact_api_type(std::string_view method, std::string_view path)
{
    static constexpr std::array routes {
        ExactRoute {"GET", "/v1/ping/", "ping"},
        ExactRoute {"POST", "/v1/memories/", "add"},
        ExactRoute {"POST", "/v3/memories/add/", "add"},
        ExactRoute {"POST", "/v2/memories/", "list"},
        ExactRoute {"GET", "/v1/memories/", "list"},
        ExactRoute {"GET", "/v3/memories/", "list"},
        ExactRoute {"POST", "/v3/memories/", "list"},
        ExactRoute {"POST", "/v1/memories/search/", "search"},
        ExactRoute {"POST", "/v2/memories/search/", "search"},
        ExactRoute {"POST", "/v3/memories/search/", "search"},
        ExactRoute {"POST", "/v1/search/", "search"},
        ExactRoute {"POST", "/search/", "search"},
        ExactRoute {"DELETE", "/v1/memories/", "delete"},
        ExactRoute {"GET", "/v1/entities/", "entities"},
    };

    for (const auto& route : routes)
    {
        if (route.method == method && route.path == path)
        {
            return std::string(route.api_type);
        }
    }
    return {};
}

std::vector<std::string_view> path_segments(std::string_view path)
{
    std::vector<std::string_view> segments;
    size_t pos = 0;
    while (pos < path.size())
    {
        auto next = path.find('/', pos);
        auto segment = path.substr(pos, next == std::string_view::npos ? std::string_view::npos : next - pos);
        if (!segment.empty())
        {
            segments.push_back(segment);
        }
        if (next == std::string_view::npos)
        {
            break;
        }
        pos = next + 1;
    }
    return segments;
}

bool is_memories_version(std::string_view value)
{
    return value == "v1" || value == "v3";
}

bool is_memory_id_route(const std::vector<std::string_view>& segments)
{
    return segments.size() == 3 && is_memories_version(segments[0]) && segments[1] == "memories";
}

bool is_memory_history_route(std::string_view method, const std::vector<std::string_view>& segments)
{
    return method == "GET" && segments.size() == 4 && is_memories_version(segments[0])
           && segments[1] == "memories" && segments[3] == "history";
}

bool is_entity_route(std::string_view method, const std::vector<std::string_view>& segments)
{
    return method == "DELETE" && segments.size() == 4 && segments[0] == "v2" && segments[1] == "entities";
}

std::string memory_id_api_type(std::string_view method)
{
    if (method == "GET")
    {
        return "get";
    }
    if (method == "PUT")
    {
        return "update";
    }
    if (method == "DELETE")
    {
        return "delete";
    }
    return std::string(UNKNOWN);
}

std::string known_or_unknown(std::string_view value)
{
    return value.empty() ? std::string(UNKNOWN) : std::string(value);
}

int64_t duration_ms(mxb::Duration duration)
{
    auto millis = std::chrono::duration_cast<std::chrono::milliseconds>(duration).count();
    return std::max<int64_t>(0, millis);
}

void record_counter(RequestCounters* counters, uint16_t status, int64_t elapsed_ms)
{
    bool first = counters->requests == 0;
    ++counters->requests;
    if (status < 400)
    {
        ++counters->successes;
    }
    else
    {
        ++counters->failures;
    }
    counters->total_duration_ms += elapsed_ms;
    counters->min_duration_ms = first ? elapsed_ms : std::min(counters->min_duration_ms, elapsed_ms);
    counters->max_duration_ms = first ? elapsed_ms : std::max(counters->max_duration_ms, elapsed_ms);
}

json_int_t json_counter_value(uint64_t value)
{
    auto limit = static_cast<uint64_t>(std::numeric_limits<json_int_t>::max());
    return static_cast<json_int_t>(std::min(value, limit));
}

json_t* counters_to_json(const RequestCounters& counters)
{
    auto* root = json_object();
    json_object_set_new(root, "requests", json_integer(json_counter_value(counters.requests)));
    json_object_set_new(root, "successes", json_integer(json_counter_value(counters.successes)));
    json_object_set_new(root, "failures", json_integer(json_counter_value(counters.failures)));
    json_object_set_new(root, "total_duration_ms", json_integer(counters.total_duration_ms));
    json_object_set_new(root, "avg_duration_ms",
                        json_real(counters.requests ? static_cast<double>(counters.total_duration_ms)
                                  / counters.requests : 0.0));
    json_object_set_new(root, "min_duration_ms", json_integer(counters.min_duration_ms));
    json_object_set_new(root, "max_duration_ms", json_integer(counters.max_duration_ms));
    return root;
}
}

bool RequestStatKey::operator<(const RequestStatKey& rhs) const
{
    return std::tie(api_type, tenant, shard_id) < std::tie(rhs.api_type, rhs.tenant, rhs.shard_id);
}

void RequestStats::record(const RequestStatKey& key, uint16_t status, mxb::Duration duration)
{
    auto elapsed_ms = duration_ms(duration);
    std::lock_guard<std::mutex> guard(m_lock);
    record_counter(&m_total, status, elapsed_ms);
    record_counter(&m_by_key[key], status, elapsed_ms);
}

json_t* RequestStats::to_json() const
{
    std::lock_guard<std::mutex> guard(m_lock);

    auto* root = json_object();
    auto* dimensions = json_array();
    for (const auto& [key, counters] : m_by_key)
    {
        auto* item = counters_to_json(counters);
        json_object_set_new(item, "api_type", json_string(key.api_type.c_str()));
        json_object_set_new(item, "tenant", json_string(key.tenant.c_str()));
        json_object_set_new(item, "shard_id", json_string(key.shard_id.c_str()));
        json_array_append_new(dimensions, item);
    }

    json_object_set_new(root, "total", counters_to_json(m_total));
    json_object_set_new(root, "dimensions", dimensions);
    return root;
}

std::string classify_api_type(std::string_view method, std::string_view path)
{
    auto normalized_method = normalize_method(method);
    auto normalized_path = normalize_path(path);
    if (auto api_type = exact_api_type(normalized_method, normalized_path); !api_type.empty())
    {
        return api_type;
    }

    auto segments = path_segments(normalized_path);
    if (is_memory_history_route(normalized_method, segments))
    {
        return "history";
    }
    if (is_memory_id_route(segments))
    {
        return memory_id_api_type(normalized_method);
    }
    if (is_entity_route(normalized_method, segments))
    {
        return "entities";
    }
    return std::string(UNKNOWN);
}

RequestStatKey make_request_stat_key(std::string_view method,
                                      std::string_view path,
                                      std::string_view tenant,
                                      std::string_view shard_id)
{
    return {classify_api_type(method, path), known_or_unknown(tenant), known_or_unknown(shard_id)};
}
}
