#include "mem0wrap_session.hh"

#include "mem0_protocol_info.hh"
#include "mem0wrap_router.hh"
#include "mem0wrap_topology.hh"

#include "internal/otel.hh"

#include <jansson.h>
#include <maxbase/format.hh>
#include <maxbase/worker.hh>
#include <maxscale/session.hh>

#include <cstdlib>

namespace mem0wrap
{
namespace
{
mem0::protocol::ResponseEnvelope make_error_response(uint64_t request_id, uint16_t status, std::string body)
{
    mem0::protocol::ResponseEnvelope response;
    response.request_id = request_id;
    response.status = status;
    response.body = std::move(body);
    response.close_connection = true;
    return response;
}

std::string json_error_body(std::string_view error, std::string_view message)
{
    auto* root = json_object();
    json_object_set_new(root, "error", json_stringn_nocheck(error.data(), error.size()));
    json_object_set_new(root, "message", json_stringn_nocheck(message.data(), message.size()));

    std::string rval = R"({"error":"mem0wrap_error","message":"failed to serialize error response"})";
    if (char* raw = json_dumps(root, JSON_COMPACT))
    {
        rval = raw;
        free(raw);
    }
    json_decref(root);
    return rval;
}

mem0::protocol::ResponseEnvelope make_route_error_response(uint64_t request_id, const RouteDecision& decision)
{
    auto status = decision.status == RouteStatus::UNKNOWN_API_KEY ? 401 : 503;
    auto body = decision.status == RouteStatus::UNKNOWN_API_KEY
        ? std::string(R"({"detail":"Invalid API key"})")
        : json_error_body(route_status_string(decision.status), decision.message);
    return make_error_response(request_id, status, std::move(body));
}

mem0::protocol::ResponseEnvelope make_backend_submit_error(uint64_t request_id, const std::string& message)
{
    return make_error_response(request_id, 503, json_error_body("backend_submit_failed", message));
}

WorkerRequestContext make_worker_context(const RouteDecision& decision, const Router::Config::Values& cnf)
{
    return WorkerRequestContext(decision, cnf);
}

std::shared_ptr<maxscale::otel::Span> start_route_span(const mem0::protocol::RequestInfo& request)
{
    const auto& envelope = request.envelope();
    return maxscale::otel::start_span(
        mxb::cat("mem0wrap.route ", envelope.method, " ", envelope.path),
        envelope.trace_context,
        {
            {"mem0.request.path", envelope.path},
            {"mem0.request.method", envelope.method},
        });
}

void finish_span(maxscale::otel::Span& span, uint16_t status, std::string_view error = {})
{
    span.set_attribute("http.response.status_code", static_cast<int64_t>(status));
    if (status >= 400)
    {
        span.set_status_error(error);
    }
    else
    {
        span.set_status_ok();
    }
    span.end();
}

}

Session::Session(MXS_SESSION* session, Router& router)
    : mxs::RouterSession(session)
    , m_router(router)
{
}

Session::~Session()
{
    if (m_inflight_handle)
    {
        m_inflight_handle->cancel("mem0wrap frontend session closed");
    }
}

bool Session::routeQuery(GWBUF&& packet)
{
    auto started = mxb::Clock::now();
    auto request = mem0::protocol::get_request_info(packet);
    if (!request)
    {
        auto response = make_error_response(0, 500, R"({"error":"invalid mem0 request envelope"})");
        record_request_stat({make_request_stat_key("", "", "", ""), started}, response.status);
        send_response(std::move(response));
        return true;
    }

    auto route_span = start_route_span(*request);
    route_span->set_attribute("mem0.request_id", static_cast<int64_t>(request->request_id()));

    auto decision = route_request(*request, *route_span);
    auto stats = make_stat_context(*request, decision, started);
    if (reject_if_unroutable(*request, decision, route_span, stats))
    {
        return true;
    }

    submit_request(*request, decision, stats, std::move(route_span));
    return true;
}

RouteDecision Session::route_request(const mem0::protocol::RequestInfo& request,
                                     maxscale::otel::Span& route_span) const
{
    auto topology = m_router.topology().get_ref();
    auto decision = select_route(*topology, request.envelope().api_key_hash);
    route_span.set_attribute("mem0.topology.generation", static_cast<int64_t>(decision.generation));
    if (decision.status == RouteStatus::OK)
    {
        route_span.set_attribute("mem0.shard.id", decision.shard_id);
        route_span.set_attribute("mem0.db.name", decision.shard_database);
        route_span.set_attribute("mem0.tenant.schema", decision.tenant_schema);
        route_span.set_attribute("server.address", decision.server->address());
        route_span.set_attribute("server.port", static_cast<int64_t>(decision.server->port()));
    }
    return decision;
}

bool Session::reject_if_unroutable(const mem0::protocol::RequestInfo& request,
                                   const RouteDecision& decision,
                                   const RouteSpan& route_span,
                                   const RequestStatContext& stats)
{
    if (decision.status == RouteStatus::OK)
    {
        return false;
    }

    auto response = make_route_error_response(request.request_id(), decision);
    reject_request(stats, route_span, std::move(response), decision.message);
    return true;
}

void Session::submit_request(const mem0::protocol::RequestInfo& request,
                             const RouteDecision& decision,
                             const RequestStatContext& stats,
                             RouteSpan route_span)
{
    auto pool_request = make_backend_pool_request(request, decision, route_span);
    std::shared_ptr<BackendPoolRequestHandle> handle;
    std::string error;

    auto accepted = m_router.backend_pool().submit(std::move(pool_request), &handle, &error);
    if (!accepted)
    {
        reject_request(stats, route_span, make_backend_submit_error(request.request_id(), error), error);
    }
    else
    {
        m_inflight_stats = stats;
        m_inflight_span = std::move(route_span);
        m_inflight_handle = std::move(handle);
    }
}

BackendPoolRequest Session::make_backend_pool_request(const mem0::protocol::RequestInfo& request,
                                                      const RouteDecision& decision,
                                                      const RouteSpan& route_span)
{
    auto cnf = m_router.config().get_ref();
    auto envelope = request.envelope();
    envelope.trace_context = maxscale::otel::span_context(route_span, request.envelope().trace_context);

    BackendPoolRequestBuilder builder;
    return builder.with_worker_python(cnf->worker_python)
        .with_worker_script(m_router.worker_script_path())
        .with_mem0_source_dir(m_router.mem0_source_dir())
        .with_context(make_worker_context(decision, *cnf))
        .with_envelope(std::move(envelope))
        .with_limits(BackendPoolLimits(*cnf))
        .with_completion(make_completion_handler())
        .build();
}

BackendPoolRequest::CompletionHandler Session::make_completion_handler()
{
    auto* origin_worker = mxb::Worker::get_current();
    auto weak_self = std::weak_ptr<mxs::Routable>(weak_from_this());
    return [weak_self, origin_worker](mem0::protocol::ResponseEnvelope&& response) mutable {
        if (!origin_worker)
        {
            return;
        }

        auto shared_response = std::make_shared<mem0::protocol::ResponseEnvelope>(std::move(response));
        origin_worker->execute([weak_self, shared_response]() mutable {
            if (auto self = std::dynamic_pointer_cast<Session>(weak_self.lock()))
            {
                self->complete_response(std::move(*shared_response));
            }
        }, mxb::Worker::EXECUTE_QUEUED);
    };
}

Session::RequestStatContext Session::make_stat_context(const mem0::protocol::RequestInfo& request,
                                                       const RouteDecision& decision,
                                                       mxb::TimePoint started) const
{
    const auto& envelope = request.envelope();
    return {make_request_stat_key(envelope.method, envelope.path, decision.tenant_schema, decision.shard_id),
            started};
}

void Session::reject_request(const RequestStatContext& stats,
                             const RouteSpan& route_span,
                             mem0::protocol::ResponseEnvelope&& response,
                             std::string_view error)
{
    finish_span(*route_span, response.status, error);
    record_request_stat(stats, response.status);
    send_response(std::move(response));
}

void Session::record_request_stat(const RequestStatContext& stats, uint16_t status)
{
    m_router.request_stats().record(stats.key, status, mxb::Clock::now() - stats.started);
}

void Session::record_inflight_stat(uint16_t status)
{
    if (m_inflight_stats)
    {
        record_request_stat(*m_inflight_stats, status);
        m_inflight_stats.reset();
    }
}

void Session::send_response(mem0::protocol::ResponseEnvelope&& response)
{
    set_response(mem0::protocol::create_response_packet(std::move(response)));
}

void Session::complete_response(mem0::protocol::ResponseEnvelope&& response)
{
    if (m_inflight_handle)
    {
        m_inflight_handle->release();
        m_inflight_handle.reset();
    }

    record_inflight_stat(response.status);
    finish_inflight_span(response.status, response.body);
    send_response(std::move(response));
    flush_async_response();
}

void Session::finish_inflight_span(uint16_t status, std::string_view error)
{
    if (!m_inflight_span)
    {
        return;
    }

    finish_span(*m_inflight_span, status, error);
    m_inflight_span.reset();
}

void Session::flush_async_response()
{
    if (session_has_response(m_pSession))
    {
        lcall([]() {
            return true;
        });
    }
}
}
