#pragma once

#include "mem0_protocol_info.hh"
#include "mem0wrap_router.hh"

#include <maxscale/server.hh>

#include <cstdint>
#include <map>
#include <string>
#include <string_view>

namespace mem0wrap
{
enum class WorkerFrameType : uint16_t
{
    HELLO = 1,
    READY,
    SET_CONTEXT,
    CONTEXT_READY,
    CONTEXT_ERROR,
    CLIENT_REQUEST,
    CLIENT_RESPONSE,
    CANCEL_REQUEST,
    FATAL,
    LOG,
};

struct WorkerEndpoint
{
    std::string server_name;
    std::string address;
    uint16_t    port {0};
    std::string shard_database;
    std::string backend_user;
    std::string backend_password;
};

struct WorkerTenant
{
    std::string shard_id;
    std::string tenant_schema;
    std::string tenant_role;
};

struct WorkerProviderConfig
{
    WorkerProviderConfig() = default;
    explicit WorkerProviderConfig(const Router::Config::Values& cnf);

    std::string llm_base_url;
    std::string llm_api_key;
    std::string llm_model;
    std::string embedding_base_url;
    std::string embedding_api_key;
    std::string embedding_model;
    int64_t     embedding_dimensions {1536};
    bool        enable_graph {false};
};

struct WorkerRequestContext
{
    WorkerRequestContext() = default;
    WorkerRequestContext(const RouteDecision& decision, const Router::Config::Values& cnf);

    uint64_t             generation {0};
    WorkerEndpoint       endpoint;
    WorkerTenant         tenant;
    WorkerProviderConfig providers;
};

std::string make_hello_payload(std::string_view mem0_source_dir);
std::string make_context_payload(const WorkerRequestContext& context);
std::string make_client_request_payload(const mem0::protocol::RequestEnvelope& envelope);
std::string make_cancel_payload(std::string_view reason);

bool parse_worker_response(std::string_view payload,
                           mem0::protocol::ResponseEnvelope* response,
                           std::string* error_out = nullptr);
bool parse_worker_message(std::string_view payload, std::string* message_out);

const char* worker_frame_type_name(WorkerFrameType type);
const char* worker_frame_type_name(uint16_t type);
}
