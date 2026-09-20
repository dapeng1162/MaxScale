#include "shard_topology.hh"

#include <maxbase/string.hh>

#include "internal/config.hh"

#include <algorithm>
#include <cstdlib>
#include <memory>
#include <set>

namespace maxscale::shardtopology
{
namespace
{
constexpr std::string_view API_KEY_HASH_PREFIX = "hmac-sha256:";
constexpr size_t API_KEY_HASH_HEX_LENGTH = 64;
constexpr char TENANT_ID_SEPARATOR = '-';
constexpr size_t TENANT_ID_LENGTH = 16;
constexpr std::string_view TENANT_SCHEMA_PREFIX = "user_";
constexpr std::string_view TENANT_ROLE_PREFIX = "mem0_tenant_";

using JsonPtr = std::unique_ptr<json_t, decltype(&json_decref)>;

void set_error(std::string* out, std::string message)
{
    if (out)
    {
        *out = std::move(message);
    }
}

bool is_lower_hex(char ch)
{
    return (ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f');
}

bool is_tenant_id_char(char ch)
{
    return (ch >= '0' && ch <= '9')
           || (ch >= 'A' && ch <= 'Z')
           || (ch >= 'a' && ch <= 'z');
}

std::string_view tenant_id_from_api_key_hash(std::string_view value)
{
    return value.substr(API_KEY_HASH_PREFIX.size() + API_KEY_HASH_HEX_LENGTH + 1);
}

std::vector<std::string> split_csv(std::string_view value)
{
    auto values = mxb::strtok(std::string(value), ",");
    for (auto& item : values)
    {
        mxb::trim(item);
    }
    return values;
}

bool is_empty_object(const json_t* object)
{
    return json_is_object(object) && json_object_size(object) == 0;
}

bool validate_fields(const json_t* object,
                     const std::set<std::string>& allowed,
                     const std::string& context,
                     std::string* message)
{
    const char* key;
    json_t* value;
    json_object_foreach(const_cast<json_t*>(object), key, value)
    {
        if (!allowed.count(key))
        {
            set_error(message, context + " contains unknown field '" + key + "'");
            return false;
        }
    }

    return true;
}

bool shard_has_server(const ShardTopology& shard, const std::string& name)
{
    return std::find(shard.server_names.begin(), shard.server_names.end(), name) != shard.server_names.end();
}

bool append_server(ShardTopology* shard, const std::string& name, std::string* message)
{
    if (name.empty())
    {
        set_error(message, "topology shard '" + shard->id + "' contains an empty server name");
        return false;
    }

    if (shard_has_server(*shard, name))
    {
        set_error(message, "topology shard '" + shard->id + "' contains duplicate server '" + name + "'");
        return false;
    }

    auto* server = SERVER::find_by_unique_name(name);
    if (!server)
    {
        set_error(message, "topology shard '" + shard->id + "' references unknown server '" + name + "'");
        return false;
    }

    shard->server_names.push_back(name);
    shard->servers.push_back(server);
    return true;
}

bool append_hash(TopologySnapshot* topology, ShardTopology* shard, const std::string& hash, std::string* message)
{
    if (!is_valid_api_key_hash(hash))
    {
        set_error(message, "topology shard '" + shard->id + "' contains invalid key hash");
        return false;
    }

    auto inserted = topology->hash_to_route.emplace(
        hash,
        HashRoute {shard->id, tenant_schema_from_api_key_hash(hash), tenant_role_from_api_key_hash(hash)});
    if (!inserted.second)
    {
        set_error(message, "topology contains duplicate key hash");
        return false;
    }

    shard->key_hashes.push_back(hash);
    return true;
}

bool validate_completed_shard(const ShardTopology& shard, std::string* message)
{
    if (shard.servers.empty())
    {
        set_error(message, "topology shard '" + shard.id + "' must define at least one server");
        return false;
    }

    if (shard.key_hashes.empty())
    {
        set_error(message, "topology shard '" + shard.id + "' must define at least one key hash");
        return false;
    }

    return true;
}

bool append_shard(TopologySnapshot* topology, ShardTopology shard, std::string* message)
{
    if (!validate_completed_shard(shard, message))
    {
        return false;
    }

    auto inserted = topology->shards.emplace(shard.id, std::move(shard));
    if (!inserted.second)
    {
        set_error(message, "topology contains duplicate shard '" + inserted.first->first + "'");
        return false;
    }

    return true;
}

bool validate_include_fields(const std::string& shard_id,
                             const mxs::ConfigParameters& params,
                             std::string* message)
{
    static const std::set<std::string> allowed {"type", "servers", "database", "key_hashes"};

    for (const auto& [key, value] : params)
    {
        static_cast<void>(value);
        if (!allowed.count(key))
        {
            set_error(message, "include section '" + shard_id + "' contains unknown field '" + key + "'");
            return false;
        }
    }

    return true;
}

bool parse_include_key_hashes(const mxs::ConfigParameters& params,
                              TopologySnapshot* topology,
                              ShardTopology* shard,
                              std::string* message)
{
    for (const auto& hash : split_csv(params.get_string("key_hashes")))
    {
        if (!append_hash(topology, shard, hash, message))
        {
            return false;
        }
    }

    return true;
}

bool parse_include_shard(const std::string& shard_id,
                         const mxs::ConfigParameters& params,
                         TopologySnapshot* topology,
                         std::string* message)
{
    if (params.get_string("type") != "include")
    {
        set_error(message, "topology section '" + shard_id + "' is not an include section");
        return false;
    }

    if (!validate_include_fields(shard_id, params, message))
    {
        return false;
    }

    ShardTopology shard;
    shard.id = shard_id;
    shard.database = params.get_string("database");

    if (shard.database.empty())
    {
        set_error(message, "topology shard '" + shard_id + "' field 'database' is required");
        return false;
    }

    for (const auto& server : split_csv(params.get_string("servers")))
    {
        if (!append_server(&shard, server, message))
        {
            return false;
        }
    }

    return parse_include_key_hashes(params, topology, &shard, message)
           && append_shard(topology, std::move(shard), message);
}

bool parse_include_topology(const std::string& value, TopologySnapshot* topology, std::string* message)
{
    auto shard_ids = split_csv(value);
    if (shard_ids.empty())
    {
        set_error(message, "topology must reference at least one shard section");
        return false;
    }

    for (const auto& shard_id : shard_ids)
    {
        mxs::ConfigParameters params;
        if (shard_id.empty())
        {
            set_error(message, "topology contains an empty shard section name");
            return false;
        }

        if (!config_get_include_section_params(shard_id, &params))
        {
            set_error(message, "topology references missing include section '" + shard_id + "'");
            return false;
        }

        if (!parse_include_shard(shard_id, params, topology, message))
        {
            return false;
        }
    }

    return true;
}

bool parse_required_uint64_field(const json_t* object,
                                 const char* field,
                                 uint64_t* value,
                                 std::string* message)
{
    auto* json_value = json_object_get(object, field);
    if (!json_value || !json_is_integer(json_value) || json_integer_value(json_value) < 0)
    {
        set_error(message, std::string("topology field '") + field + "' must be a non-negative integer");
        return false;
    }

    *value = static_cast<uint64_t>(json_integer_value(json_value));
    return true;
}

bool parse_servers_object(json_t* servers, ShardTopology* shard, std::string* message)
{
    if (!json_is_object(servers) || json_object_size(servers) == 0)
    {
        set_error(message, "topology shard '" + shard->id + "' field 'servers' must be a non-empty object");
        return false;
    }

    const char* server_name;
    json_t* server_config;
    json_object_foreach(servers, server_name, server_config)
    {
        if (!is_empty_object(server_config))
        {
            set_error(message, "topology server '" + std::string(server_name) + "' must use an empty object");
            return false;
        }

        if (!append_server(shard, server_name, message))
        {
            return false;
        }
    }

    return true;
}

bool parse_json_key_hashes(json_t* key_hashes,
                           TopologySnapshot* topology,
                           ShardTopology* shard,
                           std::string* message)
{
    if (!json_is_array(key_hashes))
    {
        set_error(message, "topology shard '" + shard->id + "' field 'key_hashes' must be an array");
        return false;
    }

    size_t index;
    json_t* entry;
    json_array_foreach(key_hashes, index, entry)
    {
        static_cast<void>(index);
        if (!json_is_string(entry))
        {
            set_error(message, "topology shard '" + shard->id + "' field 'key_hashes' must contain strings");
            return false;
        }

        if (!append_hash(topology, shard, json_string_value(entry), message))
        {
            return false;
        }
    }

    return true;
}

bool parse_json_database(json_t* database, ShardTopology* shard, std::string* message)
{
    if (!json_is_string(database) || json_string_value(database)[0] == '\0')
    {
        set_error(message, "topology shard '" + shard->id + "' field 'database' must be a non-empty string");
        return false;
    }

    shard->database = json_string_value(database);
    return true;
}

bool parse_json_shard(const std::string& shard_id,
                      json_t* shard_json,
                      TopologySnapshot* topology,
                      std::string* message)
{
    static const std::set<std::string> allowed {"servers", "database", "key_hashes"};

    if (shard_id.empty())
    {
        set_error(message, "topology contains an empty shard id");
        return false;
    }

    if (!json_is_object(shard_json))
    {
        set_error(message, "topology shard '" + shard_id + "' must be an object");
        return false;
    }

    if (!validate_fields(shard_json, allowed, "topology shard '" + shard_id + "'", message))
    {
        return false;
    }

    ShardTopology shard;
    shard.id = shard_id;

    auto* servers = json_object_get(shard_json, "servers");
    auto* database = json_object_get(shard_json, "database");
    auto* key_hashes = json_object_get(shard_json, "key_hashes");
    return (database
            ? parse_json_database(database, &shard, message)
            : (set_error(message, "topology shard '" + shard_id + "' field 'database' is required"), false))
           && parse_servers_object(servers, &shard, message)
           && (key_hashes
               ? parse_json_key_hashes(key_hashes, topology, &shard, message)
               : (set_error(message, "topology shard '" + shard_id + "' field 'key_hashes' is required"), false))
           && append_shard(topology, std::move(shard), message);
}

bool parse_json_shards(json_t* shards, TopologySnapshot* topology, std::string* message)
{
    if (!json_is_object(shards))
    {
        set_error(message, "topology field 'shards' must be an object");
        return false;
    }

    const char* shard_id;
    json_t* shard_json;
    json_object_foreach(shards, shard_id, shard_json)
    {
        if (!parse_json_shard(shard_id, shard_json, topology, message))
        {
            return false;
        }
    }

    if (topology->shards.empty())
    {
        set_error(message, "topology must define at least one shard");
        return false;
    }

    return true;
}

bool parse_json_topology(json_t* json, TopologySnapshot* topology, std::string* message)
{
    static const std::set<std::string> allowed {"schema_version", "generation", "shards"};

    if (json_is_null(json))
    {
        *topology = {};
        return true;
    }

    if (!json_is_object(json))
    {
        set_error(message, "topology must be an object");
        return false;
    }

    if (!validate_fields(json, allowed, "topology", message))
    {
        return false;
    }

    uint64_t schema_version = 0;
    if (!parse_required_uint64_field(json, "schema_version", &schema_version, message))
    {
        return false;
    }

    if (schema_version != 1)
    {
        set_error(message, "topology schema_version must be 1");
        return false;
    }

    topology->schema_version = schema_version;

    if (!parse_required_uint64_field(json, "generation", &topology->generation, message))
    {
        return false;
    }

    auto* shards = json_object_get(json, "shards");
    return parse_json_shards(shards, topology, message);
}

json_t* make_servers_json(const ShardTopology& shard)
{
    auto* servers = json_object();
    for (const auto& server_name : shard.server_names)
    {
        json_object_set_new(servers, server_name.c_str(), json_object());
    }
    return servers;
}

json_t* make_key_hashes_json(const ShardTopology& shard)
{
    auto* key_hashes = json_array();
    for (const auto& hash : shard.key_hashes)
    {
        json_array_append_new(key_hashes, json_string(hash.c_str()));
    }
    return key_hashes;
}

struct RoutingInfo
{
    const char*   status {nullptr};
    const SERVER* current_master {nullptr};    // Unambiguous running master used for routing.
};

bool is_running_master(const SERVER* server)
{
    return server && status_is_master(server->status());
}

RoutingInfo routing_info(const ShardTopology& shard)
{
    const SERVER* current_master = nullptr;
    int           running_masters = 0;

    for (const auto* server : shard.servers)
    {
        if (is_running_master(server))
        {
            current_master = server;
            ++running_masters;
        }
    }

    if (running_masters == 1)
    {
        return {"ok", current_master};
    }
    else if (running_masters == 0)
    {
        return {"no_running_master", nullptr};
    }

    return {"multiple_running_masters", nullptr};
}

json_t* mapping_server_to_json(const SERVER* server, const SERVER* current_master)
{
    auto* server_json = json_object();

    json_object_set_new(server_json, "name", json_string(server->name()));
    json_object_set_new(server_json, "address", json_string(server->address()));
    json_object_set_new(server_json, "port", json_integer(server->port()));
    json_object_set_new(server_json, "state", json_string(server->status_string().c_str()));
    json_object_set_new(server_json, "current_master", json_boolean(server == current_master));
    return server_json;
}

json_t* mapping_servers_to_json(const ShardTopology& shard, const SERVER* current_master)
{
    auto* servers = json_array();

    for (const auto* server : shard.servers)
    {
        json_array_append_new(servers, mapping_server_to_json(server, current_master));
    }

    return servers;
}

json_t* mapping_routes_to_json(const TopologySnapshot& topology, const ShardTopology& shard)
{
    auto* routes = json_array();

    for (const auto& hash : shard.key_hashes)
    {
        const auto& route = topology.hash_to_route.at(hash);
        auto* route_json = json_object();

        json_object_set_new(route_json, "api_key_hash", json_string(hash.c_str()));
        json_object_set_new(route_json, "tenant_schema", json_string(route.tenant_schema.c_str()));
        json_object_set_new(route_json, "tenant_role", json_string(route.tenant_role.c_str()));
        json_array_append_new(routes, route_json);
    }

    return routes;
}

json_t* mapping_shard_to_json(const TopologySnapshot& topology, const ShardTopology& shard)
{
    auto info = routing_info(shard);
    auto* shard_json = json_object();

    json_object_set_new(shard_json, "id", json_string(shard.id.c_str()));
    json_object_set_new(shard_json, "database", json_string(shard.database.c_str()));
    json_object_set_new(shard_json, "routing_status", json_string(info.status));
    json_object_set_new(shard_json,
                        "current_master",
                        info.current_master ? json_string(info.current_master->name()) : json_null());
    json_object_set_new(shard_json, "servers", mapping_servers_to_json(shard, info.current_master));
    json_object_set_new(shard_json, "routes", mapping_routes_to_json(topology, shard));
    return shard_json;
}
}

bool operator==(const HashRoute& lhs, const HashRoute& rhs)
{
    return lhs.shard_id == rhs.shard_id
           && lhs.tenant_schema == rhs.tenant_schema
           && lhs.tenant_role == rhs.tenant_role;
}

bool operator==(const ShardTopology& lhs, const ShardTopology& rhs)
{
    return lhs.id == rhs.id
           && lhs.database == rhs.database
           && lhs.server_names == rhs.server_names
           && lhs.key_hashes == rhs.key_hashes;
}

bool operator==(const TopologySnapshot& lhs, const TopologySnapshot& rhs)
{
    return lhs.schema_version == rhs.schema_version
           && lhs.generation == rhs.generation
           && lhs.shards == rhs.shards
           && lhs.hash_to_route == rhs.hash_to_route;
}

bool is_valid_api_key_hash(std::string_view value)
{
    const auto tenant_id_offset = API_KEY_HASH_PREFIX.size() + API_KEY_HASH_HEX_LENGTH + 1;
    return value.size() == tenant_id_offset + TENANT_ID_LENGTH
           && value.rfind(API_KEY_HASH_PREFIX, 0) == 0
           && value[API_KEY_HASH_PREFIX.size() + API_KEY_HASH_HEX_LENGTH] == TENANT_ID_SEPARATOR
           && std::all_of(value.begin() + API_KEY_HASH_PREFIX.size(),
                          value.begin() + API_KEY_HASH_PREFIX.size() + API_KEY_HASH_HEX_LENGTH,
                          is_lower_hex)
           && std::all_of(value.begin() + tenant_id_offset, value.end(), is_tenant_id_char);
}

std::string tenant_schema_from_api_key_hash(std::string_view value)
{
    return is_valid_api_key_hash(value)
        ? std::string(TENANT_SCHEMA_PREFIX) + std::string(tenant_id_from_api_key_hash(value))
        : std::string {};
}

std::string tenant_role_from_api_key_hash(std::string_view value)
{
    return is_valid_api_key_hash(value)
        ? std::string(TENANT_ROLE_PREFIX) + std::string(tenant_id_from_api_key_hash(value))
        : std::string {};
}

std::string database_from_api_key_hash(std::string_view value)
{
    return tenant_schema_from_api_key_hash(value);
}

json_t* topology_to_json(const TopologySnapshot& topology)
{
    if (topology.empty())
    {
        return json_null();
    }

    auto* root = json_object();
    auto* shards = json_object();

    json_object_set_new(root, "schema_version", json_integer(topology.schema_version));
    json_object_set_new(root, "generation", json_integer(topology.generation));
    json_object_set_new(root, "shards", shards);

    for (const auto& [shard_id, shard] : topology.shards)
    {
        auto* shard_json = json_object();
        json_object_set_new(shard_json, "database", json_string(shard.database.c_str()));
        json_object_set_new(shard_json, "servers", make_servers_json(shard));
        json_object_set_new(shard_json, "key_hashes", make_key_hashes_json(shard));
        json_object_set_new(shards, shard_id.c_str(), shard_json);
    }

    return root;
}

json_t* topology_mapping_to_json(const TopologySnapshot& topology)
{
    auto* root = json_object();
    auto* shards = json_array();

    json_object_set_new(root, "configured", json_boolean(!topology.empty()));
    json_object_set_new(root, "schema_version", json_integer(topology.schema_version));
    json_object_set_new(root, "generation", json_integer(topology.generation));
    json_object_set_new(root, "shards", shards);

    for (const auto& [shard_id, shard] : topology.shards)
    {
        static_cast<void>(shard_id);
        json_array_append_new(shards, mapping_shard_to_json(topology, shard));
    }

    return root;
}

std::string topology_to_string(const TopologySnapshot& topology)
{
    if (topology.empty())
    {
        return {};
    }

    JsonPtr json(topology_to_json(topology), json_decref);
    std::string rval;
    if (char* raw = json_dumps(json.get(), JSON_COMPACT))
    {
        rval = raw;
        free(raw);
    }
    return rval;
}

TopologyParam::TopologyParam(mxs::config::Specification* spec,
                             const char* name,
                             const char* description,
                             Modifiable modifiable)
    : ConcreteParam<TopologyParam, TopologySnapshot>(spec, name, description, modifiable, Param::OPTIONAL, {})
{
}

std::string TopologyParam::type() const
{
    return "object";
}

std::string TopologyParam::to_string(const value_type& value) const
{
    return topology_to_string(value);
}

bool TopologyParam::from_string(const std::string& value_as_string,
                                value_type* value,
                                std::string* message) const
{
    auto trimmed = mxb::trimmed_copy(value_as_string);
    if (trimmed.empty())
    {
        set_error(message, "topology must not be empty");
        return false;
    }

    TopologySnapshot parsed;
    bool ok = false;

    if (trimmed.front() == '{')
    {
        json_error_t error;
        JsonPtr json(json_loads(trimmed.c_str(), 0, &error), json_decref);
        if (!json)
        {
            set_error(message, std::string("topology JSON is invalid: ") + error.text);
            return false;
        }
        ok = parse_json_topology(json.get(), &parsed, message);
    }
    else
    {
        ok = parse_include_topology(trimmed, &parsed, message);
    }

    if (ok)
    {
        *value = std::move(parsed);
    }

    return ok;
}

json_t* TopologyParam::to_json(const value_type& value) const
{
    return topology_to_json(value);
}

bool TopologyParam::from_json(const json_t* json,
                              value_type* value,
                              std::string* message) const
{
    TopologySnapshot parsed;
    auto ok = parse_json_topology(const_cast<json_t*>(json), &parsed, message);
    if (ok)
    {
        *value = std::move(parsed);
    }
    return ok;
}

RouteDecision select_route(const TopologySnapshot& topology, std::string_view api_key_hash)
{
    RouteDecision decision;
    decision.generation = topology.generation;

    if (topology.empty())
    {
        decision.status = RouteStatus::TOPOLOGY_MISSING;
        decision.message = "mem0wrap topology is not configured";
        return decision;
    }

    auto route_it = topology.hash_to_route.find(std::string(api_key_hash));
    if (route_it == topology.hash_to_route.end())
    {
        decision.status = RouteStatus::UNKNOWN_API_KEY;
        decision.message = "api_key_hash is not configured";
        return decision;
    }

    auto shard_it = topology.shards.find(route_it->second.shard_id);
    if (shard_it == topology.shards.end())
    {
        decision.status = RouteStatus::INVALID_TOPOLOGY;
        decision.message = "api_key_hash references missing shard '" + route_it->second.shard_id + "'";
        return decision;
    }

    decision.shard_id = shard_it->first;
    decision.shard_database = shard_it->second.database;
    decision.tenant_schema = route_it->second.tenant_schema;
    decision.tenant_role = route_it->second.tenant_role;
    for (auto* server : shard_it->second.servers)
    {
        if (server->is_running() && server->is_master())
        {
            if (decision.server)
            {
                decision.status = RouteStatus::MULTIPLE_RUNNING_MASTERS;
                decision.server = nullptr;
                decision.message = "shard has multiple running master servers";
                return decision;
            }

            decision.server = server;
        }
    }

    if (!decision.server)
    {
        decision.status = RouteStatus::NO_RUNNING_MASTER;
        decision.message = "shard has no running master server";
        return decision;
    }

    decision.status = RouteStatus::OK;
    return decision;
}

const char* route_status_string(RouteStatus status)
{
    switch (status)
    {
    case RouteStatus::OK:
        return "ok";

    case RouteStatus::TOPOLOGY_MISSING:
        return "topology_missing";

    case RouteStatus::UNKNOWN_API_KEY:
        return "unknown_api_key";

    case RouteStatus::INVALID_TOPOLOGY:
        return "invalid_topology";

    case RouteStatus::NO_RUNNING_MASTER:
        return "no_running_master";

    case RouteStatus::MULTIPLE_RUNNING_MASTERS:
        return "multiple_running_masters";
    }

    return "unknown";
}
}
