#pragma once

#include "mem0_protocol_info.hh"
#include "mem0wrap_topology.hh"

namespace mem0wrap
{
mem0::protocol::ResponseEnvelope make_mock_response(const mem0::protocol::RequestEnvelope& envelope,
                                                    const RouteDecision& decision);
}
