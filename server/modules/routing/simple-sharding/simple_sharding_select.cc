#include "simple_sharding_select.hh"

#include <maxscale/server.hh>

#include <utility>

namespace simple_sharding
{
namespace
{
bool hash_matches_tenant(std::string_view hash, std::string_view tenant_id)
{
    if (tenant_id.empty() || hash.size() <= tenant_id.size())
    {
        return false;
    }

    auto separator = hash.size() - tenant_id.size() - 1;
    return hash[separator] == '-' && hash.substr(separator + 1) == tenant_id;
}

SelectionResult result(SelectionStatus status, std::string message)
{
    SelectionResult rval;
    rval.status = status;
    rval.message = std::move(message);
    return rval;
}

SelectionStatus from_route_status(mxs::shardtopology::RouteStatus status)
{
    switch (status)
    {
    case mxs::shardtopology::RouteStatus::OK:
        return SelectionStatus::OK;

    case mxs::shardtopology::RouteStatus::TOPOLOGY_MISSING:
        return SelectionStatus::TOPOLOGY_MISSING;

    case mxs::shardtopology::RouteStatus::UNKNOWN_API_KEY:
        return SelectionStatus::UNKNOWN_USER;

    case mxs::shardtopology::RouteStatus::INVALID_TOPOLOGY:
        return SelectionStatus::INVALID_TOPOLOGY;

    case mxs::shardtopology::RouteStatus::NO_RUNNING_MASTER:
        return SelectionStatus::NO_RUNNING_MASTER;

    case mxs::shardtopology::RouteStatus::MULTIPLE_RUNNING_MASTERS:
        return SelectionStatus::MULTIPLE_RUNNING_MASTERS;
    }

    return SelectionStatus::INVALID_TOPOLOGY;
}

mxs::Endpoint* find_endpoint(const mxs::Endpoints& endpoints, const SERVER* server)
{
    for (auto* endpoint : endpoints)
    {
        if (endpoint && endpoint->target() == server)
        {
            return endpoint;
        }
    }

    return nullptr;
}
}

SelectionResult select_endpoint(const mxs::shardtopology::TopologySnapshot& topology,
                                std::string_view tenant_id,
                                std::string_view default_database,
                                const mxs::Endpoints& endpoints)
{
    if (topology.empty())
    {
        return result(SelectionStatus::TOPOLOGY_MISSING, "topology is not configured");
    }

    std::string matched_hash;
    for (const auto& [hash, route] : topology.hash_to_route)
    {
        static_cast<void>(route);
        if (hash_matches_tenant(hash, tenant_id))
        {
            if (!matched_hash.empty())
            {
                return result(SelectionStatus::INVALID_TOPOLOGY,
                              "topology contains multiple key hashes for tenant '" + std::string(tenant_id)
                              + "'");
            }

            matched_hash = hash;
        }
    }

    if (matched_hash.empty())
    {
        return result(SelectionStatus::UNKNOWN_USER,
                      "tenant '" + std::string(tenant_id) + "' is not configured in topology");
    }

    auto decision = mxs::shardtopology::select_route(topology, matched_hash);
    if (decision.status != mxs::shardtopology::RouteStatus::OK)
    {
        auto status = from_route_status(decision.status);
        return result(status, decision.message);
    }

    if (decision.shard_database != default_database)
    {
        return result(SelectionStatus::DATABASE_MISMATCH,
                      "client database '" + std::string(default_database)
                      + "' does not match shard database '" + decision.shard_database + "'");
    }

    auto* endpoint = find_endpoint(endpoints, decision.server);
    if (!endpoint)
    {
        return result(SelectionStatus::SERVER_NOT_IN_SERVICE,
                      "selected server '" + std::string(decision.server->name())
                      + "' is not a service target");
    }

    SelectionResult rval;
    rval.status = SelectionStatus::OK;
    rval.route = std::move(decision);
    rval.endpoint = endpoint;
    rval.matched_hash = std::move(matched_hash);
    return rval;
}

const char* selection_status_string(SelectionStatus status)
{
    switch (status)
    {
    case SelectionStatus::OK:
        return "ok";

    case SelectionStatus::TOPOLOGY_MISSING:
        return "topology_missing";

    case SelectionStatus::UNKNOWN_USER:
        return "unknown_user";

    case SelectionStatus::INVALID_TOPOLOGY:
        return "invalid_topology";

    case SelectionStatus::NO_RUNNING_MASTER:
        return "no_running_master";

    case SelectionStatus::MULTIPLE_RUNNING_MASTERS:
        return "multiple_running_masters";

    case SelectionStatus::DATABASE_MISMATCH:
        return "database_mismatch";

    case SelectionStatus::SERVER_NOT_IN_SERVICE:
        return "server_not_in_service";
    }

    return "unknown";
}
}
