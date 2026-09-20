#include "mem0_protocol_info.hh"

namespace mem0::protocol
{
namespace
{
size_t map_size(const std::map<std::string, std::string>& values)
{
    size_t rval = 0;
    for (const auto& [key, value] : values)
    {
        rval += key.size() + value.size();
    }
    return rval;
}
}

size_t RequestInfo::size() const
{
    return sizeof(*this)
           + m_envelope.method.size()
           + m_envelope.path.size()
           + map_size(m_envelope.query_params)
           + map_size(m_envelope.headers)
           + map_size(m_envelope.trace_context)
           + m_envelope.body.size()
           + m_envelope.api_key_hash.size();
}

size_t ResponseInfo::size() const
{
    return sizeof(*this)
           + map_size(m_envelope.headers)
           + m_envelope.body.size();
}

GWBUF create_request_packet(RequestEnvelope envelope)
{
    GWBUF packet(1);
    packet.data()[0] = 0;
    packet.set_protocol_info(std::make_shared<RequestInfo>(std::move(envelope)));
    return packet;
}

GWBUF create_response_packet(ResponseEnvelope envelope)
{
    GWBUF packet(1);
    packet.data()[0] = 0;
    packet.set_protocol_info(std::make_shared<ResponseInfo>(std::move(envelope)));
    return packet;
}

std::shared_ptr<RequestInfo> get_request_info(const GWBUF& packet)
{
    return std::dynamic_pointer_cast<RequestInfo>(packet.get_protocol_info());
}

std::shared_ptr<ResponseInfo> get_response_info(const GWBUF& packet)
{
    return std::dynamic_pointer_cast<ResponseInfo>(packet.get_protocol_info());
}
}
