#pragma once

#include <jansson.h>
#include <maxscale/config2.hh>
#include <maxscale/server.hh>

#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace maxscale::shardtopology
{
struct HashRoute
{
    std::string shard_id;
    std::string tenant_schema;
    std::string tenant_role;
};

struct ShardTopology
{
    std::string              id;
    std::string              database;
    std::vector<SERVER*>     servers;
    std::vector<std::string> server_names;
    std::vector<std::string> key_hashes;
};

struct TopologySnapshot
{
    uint64_t                              schema_version {1};
    uint64_t                              generation {0};
    std::map<std::string, ShardTopology> shards;
    std::map<std::string, HashRoute>      hash_to_route;

    bool empty() const
    {
        return shards.empty();
    }
};

bool operator==(const HashRoute& lhs, const HashRoute& rhs);
bool operator==(const ShardTopology& lhs, const ShardTopology& rhs);
bool operator==(const TopologySnapshot& lhs, const TopologySnapshot& rhs);

bool        is_valid_api_key_hash(std::string_view value);
std::string tenant_schema_from_api_key_hash(std::string_view value);
std::string tenant_role_from_api_key_hash(std::string_view value);
std::string database_from_api_key_hash(std::string_view value);
json_t*     topology_to_json(const TopologySnapshot& topology);
json_t*     topology_mapping_to_json(const TopologySnapshot& topology);
std::string topology_to_string(const TopologySnapshot& topology);

class TopologyParam final : public mxs::config::ConcreteParam<TopologyParam, TopologySnapshot>
{
public:
    TopologyParam(mxs::config::Specification* spec,
                  const char* name,
                  const char* description,
                  Modifiable modifiable = Modifiable::AT_RUNTIME);

    std::string type() const override;
    std::string to_string(const value_type& value) const;
    bool        from_string(const std::string& value_as_string,
                            value_type* value,
                            std::string* message = nullptr) const;

    json_t* to_json(const value_type& value) const;
    bool    from_json(const json_t* json,
                      value_type* value,
                      std::string* message = nullptr) const;
};

enum class RouteStatus
{
    OK,
    TOPOLOGY_MISSING,
    UNKNOWN_API_KEY,
    INVALID_TOPOLOGY,
    NO_RUNNING_MASTER,
    MULTIPLE_RUNNING_MASTERS,
};

struct RouteDecision
{
    RouteStatus status {RouteStatus::TOPOLOGY_MISSING};
    uint64_t    generation {0};
    std::string shard_id;
    SERVER*     server {nullptr};
    std::string shard_database;
    std::string tenant_schema;
    std::string tenant_role;
    std::string message;
};

RouteDecision select_route(const TopologySnapshot& topology, std::string_view api_key_hash);
const char*   route_status_string(RouteStatus status);
}
