#include "mem0clientconnection.hh"

#include "mem0_error.hh"
#include "mem0_http_response.hh"

#include "internal/otel.hh"

#include <maxscale/dcb.hh>
#include <maxscale/listener.hh>

#include <jansson.h>
#include <maxbase/format.hh>
#include <maxbase/log.hh>

#include <cinttypes>
#include <memory>

namespace
{
using JsonPtr = std::unique_ptr<json_t, decltype(&json_decref)>;

std::string json_string_field(json_t* object, const char* key)
{
    auto* value = json_object_get(object, key);
    return json_is_string(value) ? json_string_value(value) : "";
}

std::string truncate_summary(std::string summary)
{
    constexpr size_t MAX_SUMMARY_LENGTH = 256;

    for (auto& ch : summary)
    {
        if (ch == '\r' || ch == '\n' || ch == '\t')
        {
            ch = ' ';
        }
    }

    if (summary.size() > MAX_SUMMARY_LENGTH)
    {
        summary.resize(MAX_SUMMARY_LENGTH);
    }
    return summary;
}

std::string error_summary(std::string_view body)
{
    json_error_t error;
    JsonPtr root(json_loadb(body.data(), body.size(), 0, &error), json_decref);

    if (json_is_object(root.get()))
    {
        for (const auto* key : {"message", "detail", "error"})
        {
            auto value = json_string_field(root.get(), key);
            if (!value.empty())
            {
                return truncate_summary(std::move(value));
            }
        }
    }

    return truncate_summary(std::string(body));
}

void log_error_response(const mem0::protocol::ResponseEnvelope& response)
{
    if (response.status < 400)
    {
        return;
    }

    auto summary = error_summary(response.body);
    if (response.status >= 500)
    {
        MXB_ERROR("mem0protocol request failed: request_id=%" PRIu64 " status=%u error=%s",
                  response.request_id,
                  response.status,
                  summary.c_str());
    }
    else
    {
        MXB_WARNING("mem0protocol request failed: request_id=%" PRIu64 " status=%u error=%s",
                    response.request_id,
                    response.status,
                    summary.c_str());
    }
}

class Mem0ProtocolData final : public mxs::ProtocolData
{
public:
    bool will_respond(const GWBUF&) const override
    {
        return true;
    }

    bool can_recover_state() const override
    {
        return false;
    }

    bool is_trx_starting() const override
    {
        return false;
    }

    bool is_trx_active() const override
    {
        return false;
    }

    bool is_trx_read_only() const override
    {
        return false;
    }

    bool is_trx_ending() const override
    {
        return false;
    }

    bool is_autocommit() const override
    {
        return true;
    }

    size_t amend_memory_statistics(json_t*) const override
    {
        return 0;
    }

    size_t static_size() const override
    {
        return sizeof(*this);
    }

    size_t varying_size() const override
    {
        return 0;
    }
};
}

Mem0ClientConnection::Mem0ClientConnection(MXS_SESSION* session,
                                           mxs::Component* downstream,
                                           mem0::protocol::ParserLimits limits)
    : m_session(*session)
    , m_downstream(downstream)
    , m_limits(limits)
    , m_ssl_required(session->listener_data()->m_ssl.config().enabled)
{
    m_session.set_protocol_data(std::make_unique<Mem0ProtocolData>());
}

bool Mem0ClientConnection::init_connection()
{
    return true;
}

void Mem0ClientConnection::finish_connection()
{
    if (m_close_dcid != mxb::Worker::NO_CALL)
    {
        m_session.cancel_dcall(m_close_dcid);
        m_close_dcid = mxb::Worker::NO_CALL;
    }
}

bool Mem0ClientConnection::clientReply(GWBUF&& buffer, const mxs::ReplyRoute&, const mxs::Reply& reply)
{
    if (m_state == State::CLOSING)
    {
        return true;
    }

    if (auto error = reply.error())
    {
        auto request_id = m_current_request_id ? m_current_request_id : allocate_request_id();
        auto ok = send_error_response(request_id,
                                      500,
                                      mem0::protocol::error_body(mem0::protocol::ErrorCode::ROUTING_FAILED,
                                                                 error.message()));
        return ok;
    }

    auto response = mem0::protocol::get_response_info(buffer);
    if (!response || response->request_id() != m_current_request_id)
    {
        auto request_id = m_current_request_id ? m_current_request_id : allocate_request_id();
        return send_protocol_error(request_id,
                                   mem0::protocol::ErrorCode::INVALID_ROUTER_REPLY,
                                   "invalid internal response", 500);
    }

    auto keep_alive = m_keep_alive && !response->envelope().close_connection;
    log_error_response(response->envelope());
    finish_current_span(response->envelope().status);
    auto ok = write(mem0::protocol::build_http_response(response->envelope(), keep_alive));
    m_current_request_id = 0;

    if (!ok)
    {
        return false;
    }

    if (!keep_alive)
    {
        start_closing();
        return true;
    }

    m_state = State::READING_REQUEST;
    return process_next_request();
}

bool Mem0ClientConnection::safe_to_restart() const
{
    return m_state == State::READING_REQUEST;
}

size_t Mem0ClientConnection::sizeof_buffers() const
{
    return m_input.size();
}

void Mem0ClientConnection::ready_for_reading(DCB* dcb)
{
    mxb_assert(dcb == m_dcb);

    if (m_ssl_required && !ssl_is_ready())
    {
        return;
    }

    auto [ok, buffer] = m_dcb->read(0, 0);
    if (!ok)
    {
        m_session.kill();
        return;
    }

    if (buffer.length())
    {
        m_input.append(reinterpret_cast<const char*>(buffer.data()), buffer.length());
    }

    if (m_state == State::CLOSING)
    {
        return;
    }

    if (m_state == State::WAITING_ROUTER_RESPONSE)
    {
        return;
    }

    process_next_request();
}

void Mem0ClientConnection::error(DCB*, const char*)
{
    m_session.kill();
}

bool Mem0ClientConnection::start_session()
{
    if (m_session.is_alive())
    {
        return true;
    }

    mxb_assert(m_session.state() == MXS_SESSION::State::CREATED);
    return m_session.start();
}

bool Mem0ClientConnection::write(GWBUF&& buffer)
{
    return m_dcb->writeq_append(std::move(buffer));
}

bool Mem0ClientConnection::ssl_is_ready()
{
    auto state = m_dcb->ssl_state();
    if (state == DCB::SSLState::ESTABLISHED)
    {
        return true;
    }

    auto rv = state == DCB::SSLState::HANDSHAKE_UNKNOWN
        ? m_dcb->ssl_start_accept()
        : m_dcb->ssl_handshake();
    if (rv < 0)
    {
        m_session.kill();
    }

    return rv == 1;
}

uint64_t Mem0ClientConnection::allocate_request_id()
{
    return m_next_request_id++;
}

bool Mem0ClientConnection::send_error_response(uint64_t request_id, uint16_t status, std::string body)
{
    m_state = State::READING_REQUEST;

    mem0::protocol::ResponseEnvelope response;
    response.request_id = request_id;
    response.status = status;
    response.body = std::move(body);
    response.close_connection = true;

    log_error_response(response);
    finish_current_span(status, response.body);
    auto ok = write(mem0::protocol::build_http_response(response, false));
    if (ok)
    {
        start_closing();
    }
    return ok;
}

bool Mem0ClientConnection::send_protocol_error(uint64_t request_id,
                                               mem0::protocol::ErrorCode code,
                                               std::string_view message,
                                               uint16_t status)
{
    auto body = status == 401
        ? mem0::protocol::sdk_detail_body("Invalid API key")
        : mem0::protocol::error_body(code, message);
    return send_error_response(request_id, status, std::move(body));
}

bool Mem0ClientConnection::process_next_request()
{
    if (m_state != State::READING_REQUEST || m_input.empty())
    {
        return true;
    }

    auto parsed = mem0::protocol::parse_mem0_request(m_input, m_limits);
    return handle_parsed_request(parsed);
}

bool Mem0ClientConnection::handle_parsed_request(const mem0::protocol::ParseResult& parsed)
{
    switch (parsed.status)
    {
    case mem0::protocol::http::ParseStatus::INCOMPLETE:
        return true;

    case mem0::protocol::http::ParseStatus::ERROR:
        return send_protocol_error(allocate_request_id(), parsed.error_code, parsed.error, parsed.http_status);

    case mem0::protocol::http::ParseStatus::COMPLETE:
        break;
    }

    mxb_assert(parsed.request.has_value());
    m_keep_alive = parsed.request->request.keep_alive;
    m_input.erase(0, parsed.bytes_consumed);
    auto request_id = allocate_request_id();

    if (!route_request(request_id, *parsed.request))
    {
        return send_protocol_error(request_id,
                                   mem0::protocol::ErrorCode::ROUTING_FAILED,
                                   "routing failed",
                                   500);
    }

    return true;
}

bool Mem0ClientConnection::route_request(uint64_t request_id, const mem0::protocol::ParsedMem0Request& request)
{
    if (!api_key_hash_matches_session(request.api_key_hash))
    {
        return send_protocol_error(request_id,
                                   mem0::protocol::ErrorCode::API_KEY_CHANGED,
                                   "api key hash changed during keep-alive session", 401);
    }

    if (!start_session())
    {
        return false;
    }

    m_current_request_id = request_id;
    m_state = State::WAITING_ROUTER_RESPONSE;

    auto envelope = mem0::protocol::build_envelope(m_current_request_id, request);
    m_current_span = maxscale::otel::start_span(
        mxb::cat("mem0protocol.server ", envelope.method, " ", envelope.path),
        envelope.trace_context,
        {
            {"http.request.method", envelope.method},
            {"url.path", envelope.path},
        });
    m_current_span->set_attribute("mem0.request_id", static_cast<int64_t>(m_current_request_id));
    envelope.trace_context = maxscale::otel::span_context(m_current_span, envelope.trace_context);

    auto packet = mem0::protocol::create_request_packet(std::move(envelope));
    return m_downstream->routeQuery(std::move(packet));
}

bool Mem0ClientConnection::api_key_hash_matches_session(std::string_view api_key_hash)
{
    if (!m_session_api_key_hash)
    {
        m_session_api_key_hash = std::string(api_key_hash);
        return true;
    }

    return *m_session_api_key_hash == api_key_hash;
}

void Mem0ClientConnection::finish_current_span(uint16_t status, std::string_view error)
{
    if (!m_current_span)
    {
        return;
    }

    m_current_span->set_attribute("http.response.status_code", static_cast<int64_t>(status));
    if (status >= 400)
    {
        m_current_span->set_status_error(error);
    }
    else
    {
        m_current_span->set_status_ok();
    }
    m_current_span->end();
    m_current_span.reset();
}

void Mem0ClientConnection::start_closing()
{
    if (m_state != State::CLOSING)
    {
        m_state = State::CLOSING;
        m_dcb->set_reads_enabled(false);
        if (!try_close_dcb())
        {
            schedule_close_check();
        }
    }
}

void Mem0ClientConnection::schedule_close_check()
{
    if (m_close_dcid == mxb::Worker::NO_CALL)
    {
        auto close_check = [this]() {
            m_close_dcid = mxb::Worker::NO_CALL;

            if (m_state != State::CLOSING || m_session.is_stopping())
            {
                return false;
            }

            if (!try_close_dcb())
            {
                schedule_close_check();
            }

            return false;
        };

        m_close_dcid = m_session.dcall(std::chrono::milliseconds(1), std::move(close_check));
    }
}

bool Mem0ClientConnection::try_close_dcb()
{
    if (m_dcb->writeq_empty() && m_dcb->is_open())
    {
        ClientDCB::close(m_dcb);
        return true;
    }

    return false;
}
