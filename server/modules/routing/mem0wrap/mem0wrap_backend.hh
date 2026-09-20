#pragma once

#include "mem0wrap_worker_protocol.hh"

#include "internal/ipc.hh"

#include <maxbase/worker.hh>

#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <sys/types.h>

namespace maxscale::otel
{
class Span;
}

namespace mem0wrap
{
class BackendClient
{
public:
    using ResponseHandler = std::function<void(mem0::protocol::ResponseEnvelope&&, bool backend_failed)>;
    using FailureHandler = std::function<void()>;

    virtual ~BackendClient() = default;

    virtual bool submit(WorkerRequestContext context,
                        mem0::protocol::RequestEnvelope envelope,
                        ResponseHandler handler,
                        std::string* error_out = nullptr) = 0;

    virtual bool matches_endpoint(const WorkerRequestContext& context) const = 0;
    virtual bool idle() const = 0;
    virtual bool healthy() const = 0;
    virtual void cancel(std::string_view reason) = 0;
    virtual void set_failure_handler(FailureHandler handler) = 0;
};

class BackendFactory
{
public:
    virtual ~BackendFactory() = default;

    virtual std::unique_ptr<BackendClient> create(std::string python,
                                                  std::string script,
                                                  std::string mem0_source_dir) = 0;
};

class Backend final : public BackendClient
{
public:
    using ResponseHandler = BackendClient::ResponseHandler;
    using FailureHandler = BackendClient::FailureHandler;

    Backend(std::string python, std::string script, std::string mem0_source_dir);
    ~Backend();

    Backend(const Backend&) = delete;
    Backend& operator=(const Backend&) = delete;

    bool submit(WorkerRequestContext context,
                mem0::protocol::RequestEnvelope envelope,
                ResponseHandler handler,
                std::string* error_out = nullptr) override;

    bool matches_endpoint(const WorkerRequestContext& context) const override;
    bool idle() const override;
    bool healthy() const override;
    void cancel(std::string_view reason) override;
    void set_failure_handler(FailureHandler handler) override;

private:
    struct ActiveRequest
    {
        WorkerRequestContext                  context;
        mem0::protocol::RequestEnvelope       envelope;
        ResponseHandler                       handler;
        std::shared_ptr<maxscale::otel::Span> span;       // IPC client tracing span.
    };

    bool start(std::string* error_out);
    bool queue_frame(WorkerFrameType type,
                     uint64_t request_id,
                     std::string_view payload,
                     std::string* error_out = nullptr);
    void stop();
    void reap_child(bool terminate);
    void on_frame(maxscale::ipc::Frame&& frame);
    void on_closed();
    void on_error(std::string_view error);
    void handle_ready();
    void handle_context_ready(const maxscale::ipc::Frame& frame);
    void handle_context_error(const maxscale::ipc::Frame& frame);
    void handle_client_response(maxscale::ipc::Frame&& frame);
    bool active_request_matches(const maxscale::ipc::Frame& frame) const;
    void handle_worker_failure(std::string_view message);
    bool start_active(std::string* error_out = nullptr);
    void finish_active(mem0::protocol::ResponseEnvelope&& response, bool backend_failed);
    bool endpoint_initialized() const;
    void notify_failure();

    std::string                               m_python;
    std::string                               m_script;
    std::string                               m_mem0_source_dir;
    std::unique_ptr<maxscale::ipc::Channel>   m_channel;
    std::optional<ActiveRequest>              m_active;
    FailureHandler                            m_failure_handler;
    std::optional<WorkerEndpoint>             m_endpoint;          // Cached address:port binding.
    pid_t                                     m_pid {-1};          // Child worker process id.
    bool                                      m_ready {false};     // True after worker READY.
    bool                                      m_waiting_context {false};
    bool                                      m_waiting_response {false};
};

std::unique_ptr<BackendFactory> create_backend_factory();
}
