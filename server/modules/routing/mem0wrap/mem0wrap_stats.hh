#pragma once

#include <jansson.h>
#include <maxbase/stopwatch.hh>

#include <cstdint>
#include <map>
#include <mutex>
#include <string>
#include <string_view>

namespace mem0wrap
{
struct RequestStatKey
{
    std::string api_type;
    std::string tenant;
    std::string shard_id;

    bool operator<(const RequestStatKey& rhs) const;
};

struct RequestCounters
{
    uint64_t requests          {0};
    uint64_t successes         {0};
    uint64_t failures          {0};
    int64_t  total_duration_ms {0};
    int64_t  min_duration_ms   {0};
    int64_t  max_duration_ms   {0};
};

class RequestStats final
{
public:
    void    record(const RequestStatKey& key, uint16_t status, mxb::Duration duration);
    json_t* to_json() const;

private:
    using CounterMap = std::map<RequestStatKey, RequestCounters>;

    mutable std::mutex m_lock;      // Protects cumulative request counters.
    RequestCounters    m_total;
    CounterMap         m_by_key;
};

std::string    classify_api_type(std::string_view method, std::string_view path);
RequestStatKey make_request_stat_key(std::string_view method,
                                      std::string_view path,
                                      std::string_view tenant,
                                      std::string_view shard_id);
}
