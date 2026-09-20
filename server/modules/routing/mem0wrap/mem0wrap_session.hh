#pragma once

#include "mem0_protocol_info.hh"
#include "mem0wrap_backend_pool.hh"
#include "mem0wrap_stats.hh"

#include <maxscale/router.hh>

#include <cstdint>
#include <memory>
#include <optional>
#include <string_view>

namespace maxscale::otel
{
class Span;
}

namespace mem0wrap
{
class Router;

class Session final : public mxs::RouterSession
{
public:
    Session(MXS_SESSION* session, Router& router);
    ~Session() override;

    bool routeQuery(GWBUF&& packet) override;

private:
    using RouteSpan = std::shared_ptr<maxscale::otel::Span>;

    struct RequestStatContext
    {
        RequestStatKey key;
        mxb::TimePoint started;
    };

    RouteDecision route_request(const mem0::protocol::RequestInfo& request, maxscale::otel::Span& route_span) const;
    bool reject_if_unroutable(const mem0::protocol::RequestInfo& request,
                              const RouteDecision& decision,
                              const RouteSpan& route_span,
                              const RequestStatContext& stats);
    void submit_request(const mem0::protocol::RequestInfo& request,
                        const RouteDecision& decision,
                        const RequestStatContext& stats,
                        RouteSpan route_span);
    BackendPoolRequest make_backend_pool_request(const mem0::protocol::RequestInfo& request,
                                                 const RouteDecision& decision,
                                                 const RouteSpan& route_span);
    BackendPoolRequest::CompletionHandler make_completion_handler();
    RequestStatContext make_stat_context(const mem0::protocol::RequestInfo& request,
                                         const RouteDecision& decision,
                                         mxb::TimePoint started) const;
    void reject_request(const RequestStatContext& stats,
                        const RouteSpan& route_span,
                        mem0::protocol::ResponseEnvelope&& response,
                        std::string_view error = {});
    void record_request_stat(const RequestStatContext& stats, uint16_t status);
    void record_inflight_stat(uint16_t status);
    void send_response(mem0::protocol::ResponseEnvelope&& response);
    void complete_response(mem0::protocol::ResponseEnvelope&& response);
    void flush_async_response();
    void finish_inflight_span(uint16_t status, std::string_view error = {});

    Router&                                    m_router;
    std::shared_ptr<maxscale::otel::Span>      m_inflight_span;    // Active route tracing span.
    std::shared_ptr<BackendPoolRequestHandle>  m_inflight_handle;  // Cancels active pool request on close.
    std::optional<RequestStatContext>          m_inflight_stats;   // Stats context owned by active request.
};
}
