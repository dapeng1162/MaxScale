#pragma once

#include <maxscale/buffer.hh>

#include <map>
#include <memory>
#include <string>
#include <utility>

namespace mem0::protocol
{
struct RequestEnvelope
{
    uint64_t                           request_id {0};
    std::string                        method;
    std::string                        path;
    std::map<std::string, std::string> query_params;
    std::map<std::string, std::string> headers;
    std::map<std::string, std::string> trace_context;
    std::string                        body;
    std::string                        api_key_hash;
    bool                               keep_alive {false};
};

struct ResponseEnvelope
{
    uint64_t                           request_id {0};
    uint16_t                           status {200};
    std::map<std::string, std::string> headers;
    std::string                        body;
    bool                               close_connection {false};
};

class RequestInfo final : public GWBUF::ProtocolInfo
{
public:
    explicit RequestInfo(RequestEnvelope envelope)
        : m_envelope(std::move(envelope))
    {
    }

    size_t size() const override;

    uint64_t request_id() const
    {
        return m_envelope.request_id;
    }

    const RequestEnvelope& envelope() const
    {
        return m_envelope;
    }

private:
    RequestEnvelope m_envelope;
};

class ResponseInfo final : public GWBUF::ProtocolInfo
{
public:
    explicit ResponseInfo(ResponseEnvelope envelope)
        : m_envelope(std::move(envelope))
    {
    }

    size_t size() const override;

    uint64_t request_id() const
    {
        return m_envelope.request_id;
    }

    const ResponseEnvelope& envelope() const
    {
        return m_envelope;
    }

private:
    ResponseEnvelope m_envelope;
};

GWBUF create_request_packet(RequestEnvelope envelope);
GWBUF create_response_packet(ResponseEnvelope envelope);

std::shared_ptr<RequestInfo> get_request_info(const GWBUF& packet);
std::shared_ptr<ResponseInfo> get_response_info(const GWBUF& packet);
}
