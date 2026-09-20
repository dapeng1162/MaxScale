#include "mem0wrap_backend.hh"

#include "internal/otel.hh"

#include <jansson.h>
#include <maxbase/string.hh>

#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <signal.h>
#include <spawn.h>
#include <string_view>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

extern char** environ;

namespace mem0wrap
{
namespace
{
constexpr int WORKER_IPC_FD = 3;

void set_error(std::string* output, std::string_view message)
{
    if (output)
    {
        output->assign(message.data(), message.size());
    }
}

void close_fd(int& fd)
{
    if (fd != -1)
    {
        ::close(fd);
        fd = -1;
    }
}

std::string frame_payload_string(const maxscale::ipc::Frame& frame)
{
    return std::string(reinterpret_cast<const char*>(frame.payload.data()), frame.payload.size());
}

std::string errno_message(std::string_view prefix, int error)
{
    return std::string(prefix) + ": " + mxb_strerror(error);
}

std::string worker_message(std::string_view payload)
{
    std::string message;
    parse_worker_message(payload, &message);
    return message;
}

std::string json_error_body(std::string_view code, std::string_view message)
{
    auto* root = json_object();
    json_object_set_new(root, "error", json_stringn_nocheck(code.data(), code.size()));
    json_object_set_new(root, "message", json_stringn_nocheck(message.data(), message.size()));

    std::string rval;
    if (char* raw = json_dumps(root, JSON_COMPACT))
    {
        rval = raw;
        free(raw);
    }
    json_decref(root);
    return rval;
}

mem0::protocol::ResponseEnvelope make_backend_error(uint64_t request_id,
                                                    uint16_t status,
                                                    std::string_view message)
{
    mem0::protocol::ResponseEnvelope response;
    response.request_id = request_id;
    response.status = status;
    response.headers.emplace("content-type", "application/json");
    response.body = json_error_body("mem0wrap_backend_error", message);
    response.close_connection = true;
    return response;
}

bool same_endpoint(const WorkerEndpoint& lhs, const WorkerEndpoint& rhs)
{
    return lhs.address == rhs.address && lhs.port == rhs.port;
}

std::vector<char*> make_argv(const std::string& python,
                             const std::string& script,
                             const std::string& mem0_source_dir)
{
    static_cast<void>(python);
    return {
        const_cast<char*>(python.c_str()),
        const_cast<char*>(script.c_str()),
        const_cast<char*>("--ipc-fd"),
        const_cast<char*>("3"),
        const_cast<char*>("--mem0-source"),
        const_cast<char*>(mem0_source_dir.c_str()),
        nullptr
    };
}

class RealBackendFactory final : public BackendFactory
{
public:
    std::unique_ptr<BackendClient> create(std::string python,
                                          std::string script,
                                          std::string mem0_source_dir) override
    {
        return std::make_unique<Backend>(std::move(python), std::move(script), std::move(mem0_source_dir));
    }
};
}

Backend::Backend(std::string python, std::string script, std::string mem0_source_dir)
    : m_python(std::move(python))
    , m_script(std::move(script))
    , m_mem0_source_dir(std::move(mem0_source_dir))
{
}

Backend::~Backend()
{
    stop();
}

bool Backend::submit(WorkerRequestContext context,
                     mem0::protocol::RequestEnvelope envelope,
                     ResponseHandler handler,
                     std::string* error_out)
{
    if (!idle())
    {
        set_error(error_out, "mem0wrap backend already has an active request");
        return false;
    }

    if (endpoint_initialized() && !matches_endpoint(context))
    {
        set_error(error_out, "mem0wrap backend is already bound to another active endpoint");
        return false;
    }

    if (!m_channel && !start(error_out))
    {
        return false;
    }

    if (!m_endpoint)
    {
        m_endpoint = context.endpoint;
    }

    auto span = maxscale::otel::start_span(
        "mem0wrap.ipc.client",
        envelope.trace_context,
        {
            {"server.address", context.endpoint.address},
            {"mem0.shard.id", context.tenant.shard_id},
            {"mem0.db.name", context.endpoint.shard_database},
        });
    span->set_attribute("server.port", static_cast<int64_t>(context.endpoint.port));
    span->set_attribute("mem0.request_id", static_cast<int64_t>(envelope.request_id));
    envelope.trace_context = maxscale::otel::span_context(span, envelope.trace_context);

    m_active = ActiveRequest {std::move(context), std::move(envelope), std::move(handler), std::move(span)};
    return start_active(error_out);
}

bool Backend::matches_endpoint(const WorkerRequestContext& context) const
{
    return !m_endpoint || same_endpoint(*m_endpoint, context.endpoint);
}

bool Backend::idle() const
{
    return !m_active && !m_waiting_context && !m_waiting_response;
}

bool Backend::healthy() const
{
    return !m_channel || (m_pid != -1 && !m_channel->closed());
}

void Backend::cancel(std::string_view reason)
{
    if (m_active && m_channel && !m_channel->closed())
    {
        static_cast<void>(queue_frame(WorkerFrameType::CANCEL_REQUEST,
                                      m_active->envelope.request_id,
                                      make_cancel_payload(reason)));
    }

    stop();
    m_active.reset();
}

void Backend::set_failure_handler(FailureHandler handler)
{
    m_failure_handler = std::move(handler);
}

bool Backend::start(std::string* error_out)
{
    auto socket = maxscale::ipc::create_socketpair(error_out);
    if (!socket.valid())
    {
        return false;
    }

    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    posix_spawn_file_actions_adddup2(&actions, socket.child, WORKER_IPC_FD);
    posix_spawn_file_actions_addclose(&actions, socket.parent);

    auto argv = make_argv(m_python, m_script, m_mem0_source_dir);
    auto rc = posix_spawnp(&m_pid, m_python.c_str(), &actions, nullptr, argv.data(), environ);
    posix_spawn_file_actions_destroy(&actions);
    close_fd(socket.child);

    if (rc != 0)
    {
        close_fd(socket.parent);
        set_error(error_out, errno_message("Failed to start mem0wrap worker", rc));
        return false;
    }

    maxscale::ipc::Channel::Callbacks callbacks;
    callbacks.on_frame = [this](maxscale::ipc::Frame&& frame) {
        on_frame(std::move(frame));
    };
    callbacks.on_closed = [this]() {
        on_closed();
    };
    callbacks.on_error = [this](std::string_view error) {
        on_error(error);
    };

    m_channel = std::make_unique<maxscale::ipc::Channel>(socket.parent, std::move(callbacks));
    auto* worker = mxb::Worker::get_current();
    if (!worker || !m_channel->add_to_worker(worker))
    {
        set_error(error_out, "Failed to attach mem0wrap worker IPC channel to current worker");
        stop();
        return false;
    }

    return queue_frame(WorkerFrameType::HELLO, 0, make_hello_payload(m_mem0_source_dir), error_out);
}

bool Backend::queue_frame(WorkerFrameType type,
                          uint64_t request_id,
                          std::string_view payload,
                          std::string* error_out)
{
    return m_channel
           && m_channel->queue_frame(static_cast<uint16_t>(type), 0, request_id, payload, error_out);
}

void Backend::stop()
{
    if (m_channel)
    {
        m_channel->close();
        m_channel.reset();
    }

    reap_child(true);
    m_ready = false;
    m_waiting_context = false;
    m_waiting_response = false;
}

void Backend::reap_child(bool terminate)
{
    if (m_pid == -1)
    {
        return;
    }

    if (terminate)
    {
        ::kill(m_pid, SIGTERM);
    }

    int status = 0;
    if (::waitpid(m_pid, &status, WNOHANG) == 0 && terminate)
    {
        ::kill(m_pid, SIGKILL);
        static_cast<void>(::waitpid(m_pid, &status, 0));
    }

    m_pid = -1;
}

void Backend::on_frame(maxscale::ipc::Frame&& frame)
{
    switch (static_cast<WorkerFrameType>(frame.type))
    {
    case WorkerFrameType::READY:
        handle_ready();
        break;

    case WorkerFrameType::CONTEXT_READY:
        handle_context_ready(frame);
        break;

    case WorkerFrameType::CONTEXT_ERROR:
        handle_context_error(frame);
        break;

    case WorkerFrameType::CLIENT_RESPONSE:
        handle_client_response(std::move(frame));
        break;

    case WorkerFrameType::FATAL:
        handle_worker_failure(worker_message(frame_payload_string(frame)));
        break;

    case WorkerFrameType::LOG:
    case WorkerFrameType::HELLO:
    case WorkerFrameType::SET_CONTEXT:
    case WorkerFrameType::CLIENT_REQUEST:
    case WorkerFrameType::CANCEL_REQUEST:
        break;
    }
}

void Backend::on_closed()
{
    handle_worker_failure("mem0wrap worker process closed the IPC channel");
}

void Backend::on_error(std::string_view error)
{
    handle_worker_failure(error);
}

void Backend::handle_ready()
{
    m_ready = true;
    static_cast<void>(start_active());
}

void Backend::handle_context_ready(const maxscale::ipc::Frame& frame)
{
    if (!active_request_matches(frame))
    {
        handle_worker_failure("mem0wrap worker protocol error: context ready request id mismatch");
        return;
    }

    std::string error;
    auto payload = make_client_request_payload(m_active->envelope);
    m_waiting_context = false;
    m_waiting_response = queue_frame(WorkerFrameType::CLIENT_REQUEST,
                                     m_active->envelope.request_id,
                                     payload,
                                     &error);
    if (!m_waiting_response)
    {
        handle_worker_failure(error);
    }
}

void Backend::handle_context_error(const maxscale::ipc::Frame& frame)
{
    if (!active_request_matches(frame))
    {
        handle_worker_failure("mem0wrap worker protocol error: context error request id mismatch");
        return;
    }

    auto message = worker_message(frame_payload_string(frame));
    finish_active(make_backend_error(m_active->envelope.request_id, 503, message), false);
}

void Backend::handle_client_response(maxscale::ipc::Frame&& frame)
{
    if (!active_request_matches(frame))
    {
        handle_worker_failure("mem0wrap worker protocol error: client response request id mismatch");
        return;
    }

    mem0::protocol::ResponseEnvelope response;
    std::string error;
    response.request_id = frame.request_id;

    if (!parse_worker_response(frame_payload_string(frame), &response, &error))
    {
        response = make_backend_error(frame.request_id, 502, error);
    }

    finish_active(std::move(response), false);
}

bool Backend::active_request_matches(const maxscale::ipc::Frame& frame) const
{
    return m_active && frame.request_id == m_active->envelope.request_id;
}

void Backend::handle_worker_failure(std::string_view message)
{
    auto had_active = m_active.has_value();
    auto request_id = m_active ? m_active->envelope.request_id : 0;
    stop();
    if (m_active)
    {
        finish_active(make_backend_error(request_id, 503, message), true);
    }
    if (!had_active)
    {
        notify_failure();
    }
}

bool Backend::start_active(std::string* error_out)
{
    if (!m_active || !m_ready || m_waiting_context || m_waiting_response)
    {
        return true;
    }

    std::string error;
    m_waiting_context = queue_frame(WorkerFrameType::SET_CONTEXT,
                                    m_active->envelope.request_id,
                                    make_context_payload(m_active->context),
                                    &error);
    if (!m_waiting_context)
    {
        set_error(error_out, error);
        handle_worker_failure(error);
        return true;
    }

    return true;
}

void Backend::finish_active(mem0::protocol::ResponseEnvelope&& response, bool backend_failed)
{
    m_waiting_context = false;
    m_waiting_response = false;

    if (m_active)
    {
        if (m_active->span)
        {
            m_active->span->set_attribute("http.response.status_code", static_cast<int64_t>(response.status));
            if (backend_failed || response.status >= 400)
            {
                m_active->span->set_status_error(response.body);
            }
            else
            {
                m_active->span->set_status_ok();
            }
            m_active->span->end();
        }

        auto handler = std::move(m_active->handler);
        m_active.reset();
        handler(std::move(response), backend_failed);
    }
}

bool Backend::endpoint_initialized() const
{
    return m_endpoint.has_value();
}

void Backend::notify_failure()
{
    if (m_failure_handler)
    {
        m_failure_handler();
    }
}

std::unique_ptr<BackendFactory> create_backend_factory()
{
    return std::make_unique<RealBackendFactory>();
}
}
