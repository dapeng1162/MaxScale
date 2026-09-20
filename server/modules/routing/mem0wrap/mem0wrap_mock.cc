#include "mem0wrap_mock.hh"

#include <jansson.h>

namespace mem0wrap
{
namespace
{
std::string dump_json(json_t* root)
{
    std::string rval;
    if (char* raw = json_dumps(root, JSON_COMPACT))
    {
        rval = raw;
        free(raw);
    }
    json_decref(root);
    return rval;
}

json_t* make_query_json(const std::map<std::string, std::string>& values)
{
    auto* root = json_object();
    for (const auto& [key, value] : values)
    {
        json_object_set_new(root, key.c_str(), json_string(value.c_str()));
    }
    return root;
}

json_t* make_route_json(const RouteDecision& decision)
{
    auto* root = json_object();
    json_object_set_new(root, "generation", json_integer(decision.generation));
    json_object_set_new(root, "shard_id", json_string(decision.shard_id.c_str()));
    json_object_set_new(root, "server", json_string(decision.server->name()));
    json_object_set_new(root, "shard_database", json_string(decision.shard_database.c_str()));
    json_object_set_new(root, "tenant_schema", json_string(decision.tenant_schema.c_str()));
    json_object_set_new(root, "tenant_role", json_string(decision.tenant_role.c_str()));
    return root;
}
}

mem0::protocol::ResponseEnvelope make_mock_response(const mem0::protocol::RequestEnvelope& envelope,
                                                    const RouteDecision& decision)
{
    auto* root = json_object();
    json_object_set_new(root, "router", json_string("mem0wrap"));
    json_object_set_new(root, "mode", json_string("mock"));
    json_object_set_new(root, "route", make_route_json(decision));
    json_object_set_new(root, "request_id", json_integer(envelope.request_id));
    json_object_set_new(root, "method", json_string(envelope.method.c_str()));
    json_object_set_new(root, "path", json_string(envelope.path.c_str()));
    json_object_set_new(root, "query", make_query_json(envelope.query_params));
    json_object_set_new(root, "body", json_string(envelope.body.c_str()));
    json_object_set_new(root, "api_key_hash_seen", json_boolean(!envelope.api_key_hash.empty()));

    mem0::protocol::ResponseEnvelope response;
    response.request_id = envelope.request_id;
    response.status = 200;
    response.headers.emplace("x-mem0wrap-mock", "true");
    response.body = dump_json(root);
    return response;
}
}
