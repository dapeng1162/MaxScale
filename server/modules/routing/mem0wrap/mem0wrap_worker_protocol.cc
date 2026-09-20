#include "mem0wrap_worker_protocol.hh"

#include <jansson.h>
#include <maxscale/secrets.hh>

#include <cstdlib>
#include <memory>
#include <utility>

namespace mem0wrap
{
namespace
{
using JsonPtr = std::unique_ptr<json_t, decltype(&json_decref)>;

void set_string(json_t* object, const char* key, std::string_view value)
{
    json_object_set_new(object, key, json_stringn_nocheck(value.data(), value.size()));
}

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

JsonPtr parse_json(std::string_view payload, std::string* error_out)
{
    json_error_t error;
    JsonPtr root(json_loadb(payload.data(), payload.size(), 0, &error), json_decref);

    if (!root && error_out)
    {
        *error_out = std::string("worker payload is not valid JSON: ") + error.text;
    }

    return root;
}

json_t* make_string_map(const std::map<std::string, std::string>& values)
{
    auto* object = json_object();
    for (const auto& [key, value] : values)
    {
        set_string(object, key.c_str(), value);
    }
    return object;
}

bool parse_headers(json_t* headers, std::map<std::string, std::string>* output, std::string* error_out)
{
    if (!headers)
    {
        return true;
    }

    if (!json_is_object(headers))
    {
        if (error_out)
        {
            *error_out = "worker response field 'headers' must be an object";
        }
        return false;
    }

    const char* key;
    json_t* value;
    json_object_foreach(headers, key, value)
    {
        if (!json_is_string(value))
        {
            if (error_out)
            {
                *error_out = "worker response headers must be strings";
            }
            return false;
        }

        output->emplace(key, json_string_value(value));
    }

    return true;
}

std::string optional_string(json_t* object, const char* key)
{
    auto* value = json_object_get(object, key);
    return json_is_string(value) ? json_string_value(value) : "";
}

WorkerProviderConfig make_provider_config(const Router::Config::Values& cnf)
{
    return WorkerProviderConfig(cnf);
}
}

WorkerProviderConfig::WorkerProviderConfig(const Router::Config::Values& cnf)
    : llm_base_url(cnf.llm_base_url)
    , llm_api_key(mxs::decrypt_password(cnf.llm_api_key))
    , llm_model(cnf.llm_model)
    , embedding_base_url(cnf.embedding_base_url)
    , embedding_api_key(mxs::decrypt_password(cnf.embedding_api_key))
    , embedding_model(cnf.embedding_model)
    , embedding_dimensions(cnf.embedding_dimensions)
    , enable_graph(cnf.enable_graph)
{
}

WorkerRequestContext::WorkerRequestContext(const RouteDecision& decision, const Router::Config::Values& cnf)
    : generation(decision.generation)
    , endpoint {decision.server->name(),
                decision.server->address(),
                static_cast<uint16_t>(decision.server->port()),
                decision.shard_database,
                cnf.backend_user,
                mxs::decrypt_password(cnf.backend_password)}
    , tenant {decision.shard_id, decision.tenant_schema, decision.tenant_role}
    , providers(make_provider_config(cnf))
{
}

std::string make_hello_payload(std::string_view mem0_source_dir)
{
    auto* root = json_object();
    set_string(root, "protocol", "mem0wrap-worker-v1");
    set_string(root, "mem0_source_dir", mem0_source_dir);
    return dump_json(root);
}

std::string make_context_payload(const WorkerRequestContext& context)
{
    auto* root = json_object();
    auto* endpoint = json_object();
    auto* tenant = json_object();
    auto* providers = json_object();

    json_object_set_new(root, "generation", json_integer(context.generation));
    set_string(endpoint, "server_name", context.endpoint.server_name);
    set_string(endpoint, "address", context.endpoint.address);
    json_object_set_new(endpoint, "port", json_integer(context.endpoint.port));
    set_string(endpoint, "database", context.endpoint.shard_database);
    set_string(endpoint, "backend_user", context.endpoint.backend_user);
    set_string(endpoint, "backend_password", context.endpoint.backend_password);
    set_string(tenant, "shard_id", context.tenant.shard_id);
    set_string(tenant, "schema", context.tenant.tenant_schema);
    set_string(tenant, "role", context.tenant.tenant_role);
    set_string(providers, "llm_base_url", context.providers.llm_base_url);
    set_string(providers, "llm_api_key", context.providers.llm_api_key);
    set_string(providers, "llm_model", context.providers.llm_model);
    set_string(providers, "embedding_base_url", context.providers.embedding_base_url);
    set_string(providers, "embedding_api_key", context.providers.embedding_api_key);
    set_string(providers, "embedding_model", context.providers.embedding_model);
    json_object_set_new(providers, "embedding_dimensions", json_integer(context.providers.embedding_dimensions));
    json_object_set_new(providers, "enable_graph", json_boolean(context.providers.enable_graph));
    json_object_set_new(root, "endpoint", endpoint);
    json_object_set_new(root, "tenant", tenant);
    json_object_set_new(root, "providers", providers);
    return dump_json(root);
}

std::string make_client_request_payload(const mem0::protocol::RequestEnvelope& envelope)
{
    auto* root = json_object();
    json_object_set_new(root, "request_id", json_integer(envelope.request_id));
    set_string(root, "method", envelope.method);
    set_string(root, "path", envelope.path);
    json_object_set_new(root, "query", make_string_map(envelope.query_params));
    json_object_set_new(root, "headers", make_string_map(envelope.headers));
    if (!envelope.trace_context.empty())
    {
        json_object_set_new(root, "trace_context", make_string_map(envelope.trace_context));
    }
    set_string(root, "body", envelope.body);
    json_object_set_new(root, "keep_alive", json_boolean(envelope.keep_alive));
    return dump_json(root);
}

std::string make_cancel_payload(std::string_view reason)
{
    auto* root = json_object();
    set_string(root, "reason", reason);
    return dump_json(root);
}

bool parse_worker_response(std::string_view payload,
                           mem0::protocol::ResponseEnvelope* response,
                           std::string* error_out)
{
    auto root = parse_json(payload, error_out);
    if (!root || !json_is_object(root.get()))
    {
        return false;
    }

    auto* status = json_object_get(root.get(), "status");
    if (!json_is_integer(status))
    {
        if (error_out)
        {
            *error_out = "worker response field 'status' must be an integer";
        }
        return false;
    }

    response->status = static_cast<uint16_t>(json_integer_value(status));
    response->body = optional_string(root.get(), "body");
    response->close_connection = json_is_true(json_object_get(root.get(), "close_connection"));
    return parse_headers(json_object_get(root.get(), "headers"), &response->headers, error_out);
}

bool parse_worker_message(std::string_view payload, std::string* message_out)
{
    std::string error;
    auto root = parse_json(payload, &error);
    if (!root || !json_is_object(root.get()))
    {
        if (message_out)
        {
            *message_out = error.empty() ? std::string(payload) : error;
        }
        return false;
    }

    auto message = optional_string(root.get(), "message");
    if (message.empty())
    {
        message = optional_string(root.get(), "error");
    }

    if (message_out)
    {
        *message_out = message.empty() ? std::string(payload) : std::move(message);
    }
    return true;
}

const char* worker_frame_type_name(WorkerFrameType type)
{
    return worker_frame_type_name(static_cast<uint16_t>(type));
}

const char* worker_frame_type_name(uint16_t type)
{
    switch (static_cast<WorkerFrameType>(type))
    {
    case WorkerFrameType::HELLO:
        return "HELLO";

    case WorkerFrameType::READY:
        return "READY";

    case WorkerFrameType::SET_CONTEXT:
        return "SET_CONTEXT";

    case WorkerFrameType::CONTEXT_READY:
        return "CONTEXT_READY";

    case WorkerFrameType::CONTEXT_ERROR:
        return "CONTEXT_ERROR";

    case WorkerFrameType::CLIENT_REQUEST:
        return "CLIENT_REQUEST";

    case WorkerFrameType::CLIENT_RESPONSE:
        return "CLIENT_RESPONSE";

    case WorkerFrameType::CANCEL_REQUEST:
        return "CANCEL_REQUEST";

    case WorkerFrameType::FATAL:
        return "FATAL";

    case WorkerFrameType::LOG:
        return "LOG";
    }

    return "UNKNOWN";
}
}
