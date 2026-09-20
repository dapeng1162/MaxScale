#pragma once

#include "shard_topology.hh"

namespace mem0wrap
{
using HashRoute = mxs::shardtopology::HashRoute;
using ShardTopology = mxs::shardtopology::ShardTopology;
using TopologySnapshot = mxs::shardtopology::TopologySnapshot;
using TopologyParam = mxs::shardtopology::TopologyParam;
using RouteStatus = mxs::shardtopology::RouteStatus;
using RouteDecision = mxs::shardtopology::RouteDecision;

using mxs::shardtopology::database_from_api_key_hash;
using mxs::shardtopology::is_valid_api_key_hash;
using mxs::shardtopology::operator==;
using mxs::shardtopology::route_status_string;
using mxs::shardtopology::select_route;
using mxs::shardtopology::tenant_role_from_api_key_hash;
using mxs::shardtopology::tenant_schema_from_api_key_hash;
using mxs::shardtopology::topology_mapping_to_json;
using mxs::shardtopology::topology_to_json;
using mxs::shardtopology::topology_to_string;
}
