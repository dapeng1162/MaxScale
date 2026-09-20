#pragma once

#include "shard_topology.hh"

#include <maxscale/target.hh>

#include <string>
#include <string_view>

namespace simple_sharding
{
enum class SelectionStatus
{
    OK,
    TOPOLOGY_MISSING,
    UNKNOWN_USER,
    INVALID_TOPOLOGY,
    NO_RUNNING_MASTER,
    MULTIPLE_RUNNING_MASTERS,
    DATABASE_MISMATCH,
    SERVER_NOT_IN_SERVICE,
};

struct SelectionResult
{
    SelectionStatus         status {SelectionStatus::TOPOLOGY_MISSING};
    mxs::shardtopology::RouteDecision route;
    mxs::Endpoint*          endpoint {nullptr};
    std::string             matched_hash;
    std::string             message;
};

SelectionResult select_endpoint(const mxs::shardtopology::TopologySnapshot& topology,
                                std::string_view tenant_id,
                                std::string_view default_database,
                                const mxs::Endpoints& endpoints);

const char* selection_status_string(SelectionStatus status);
}
