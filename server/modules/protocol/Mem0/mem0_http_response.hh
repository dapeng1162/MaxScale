#pragma once

#include "mem0_protocol_info.hh"

#include <maxscale/buffer.hh>

namespace mem0::protocol
{
GWBUF build_http_response(const ResponseEnvelope& response, bool keep_alive);
}
