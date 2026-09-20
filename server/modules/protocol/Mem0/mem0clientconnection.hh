#pragma once

#include "mem0_http_parser.hh"

#include <maxbase/worker.hh>
#include <maxscale/protocol2.hh>
#include <maxscale/session.hh>

#include <memory>
#include <optional>
#include <string>

namespace maxscale::otel
{
class Span;
}

class Mem0ClientConnection final : public mxs::ClientConnectionBase
{
public:
    Mem0ClientConnection(MXS_SESSION* session,
                         mxs::Component* downstream,
                         mem0::protocol::ParserLimits limits);

    bool   init_connection() override;
    void   finish_connection() override;
    bool   clientReply(GWBUF&& buffer, const mxs::ReplyRoute& down, const mxs::Reply& reply) override;
    bool   safe_to_restart() const override;
    size_t sizeof_buffers() const override;

    void ready_for_reading(DCB* dcb) override;
    void error(DCB* dcb, const char* errmsg) override;

private:
    enum class State
    {
        READING_REQUEST,
        WAITING_ROUTER_RESPONSE,
        CLOSING,
    };

    bool start_session();
    bool write(GWBUF&& buffer);
    bool ssl_is_ready();
    uint64_t allocate_request_id();
    bool send_error_response(uint64_t request_id, uint16_t status, std::string body);
    bool send_protocol_error(uint64_t request_id,
                             mem0::protocol::ErrorCode code,
                             std::string_view message,
                             uint16_t status);
    bool process_next_request();
    bool handle_parsed_request(const mem0::protocol::ParseResult& parsed);
    bool route_request(uint64_t request_id, const mem0::protocol::ParsedMem0Request& request);
    bool api_key_hash_matches_session(std::string_view api_key_hash);
    void finish_current_span(uint16_t status, std::string_view error = {});
    void start_closing();
    void schedule_close_check();
    bool try_close_dcb();

    MXS_SESSION&                          m_session;
    mxs::Component*                       m_downstream {nullptr};
    mem0::protocol::ParserLimits          m_limits;
    std::string                           m_input;
    std::optional<std::string>            m_session_api_key_hash;
    std::shared_ptr<maxscale::otel::Span> m_current_span;       // Active request tracing span.
    uint64_t                              m_next_request_id {1};
    uint64_t                              m_current_request_id {0};
    State                                 m_state {State::READING_REQUEST};
    bool                                  m_ssl_required {false};
    bool                                  m_keep_alive {false};
    mxb::Worker::DCId                     m_close_dcid {mxb::Worker::NO_CALL};
};
