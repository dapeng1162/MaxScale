#pragma once

#include "mem0wrap_backend.hh"

#include <maxbase/worker.hh>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <set>
#include <string>
#include <string_view>
#include <unordered_map>

namespace maxscale::otel
{
class Span;
}

namespace mem0wrap
{
class BackendPool;

struct BackendPoolRequestControl
{
    BackendPool*      pool {nullptr};
    uint64_t          request_id {0};
    std::atomic<bool> cancelled {false};
    std::atomic<bool> done {false};
};

struct BackendPoolLimits
{
    BackendPoolLimits() = default;
    explicit BackendPoolLimits(const Router::Config::Values& cnf);

    size_t               max_backends_per_endpoint {50};
    size_t               max_backends {200};
    std::chrono::seconds idle_timeout {std::chrono::seconds(300)};
    std::chrono::seconds request_timeout {std::chrono::seconds(120)};
};

struct BackendPoolRequest
{
    using CompletionHandler = std::function<void(mem0::protocol::ResponseEnvelope&&)>;

    std::string                                   worker_python;
    std::string                                   worker_script;
    std::string                                   mem0_source_dir;
    WorkerRequestContext                          context;
    mem0::protocol::RequestEnvelope               envelope;
    BackendPoolLimits                             limits;
    CompletionHandler                             completion;
    std::shared_ptr<BackendPoolRequestControl>    control; // Shared cancel/done state.
};

class BackendPoolRequestBuilder final
{
public:
    BackendPoolRequestBuilder& with_worker_python(std::string value);
    BackendPoolRequestBuilder& with_worker_script(std::string value);
    BackendPoolRequestBuilder& with_mem0_source_dir(std::string value);
    BackendPoolRequestBuilder& with_context(WorkerRequestContext value);
    BackendPoolRequestBuilder& with_envelope(mem0::protocol::RequestEnvelope value);
    BackendPoolRequestBuilder& with_limits(BackendPoolLimits value);
    BackendPoolRequestBuilder& with_completion(BackendPoolRequest::CompletionHandler value);

    BackendPoolRequest build();

private:
    BackendPoolRequest m_request;
};

struct BackendPoolStats
{
    bool                 worker_running {false};
    int32_t              worker_id {-1};
    size_t               pending_submits {0};
    size_t               active_requests {0};
    size_t               total_backends {0};
    size_t               idle_backends {0};
    size_t               max_backends_per_endpoint {50};
    size_t               max_backends {200};
    std::chrono::seconds idle_timeout {std::chrono::seconds(300)};
    std::chrono::seconds request_timeout {std::chrono::seconds(120)};
    uint64_t             backend_starts {0};
    uint64_t             backend_failures {0};
    uint64_t             backend_recycles {0};
    uint64_t             backend_cancellations {0};
    uint64_t             backend_health_failures {0};
    uint64_t             pending_submit_rejects {0};
};

class BackendPoolRequestHandle final
{
public:
    explicit BackendPoolRequestHandle(std::shared_ptr<BackendPoolRequestControl> control = {});
    ~BackendPoolRequestHandle();

    BackendPoolRequestHandle(const BackendPoolRequestHandle&) = delete;
    BackendPoolRequestHandle& operator=(const BackendPoolRequestHandle&) = delete;

    void release();
    void cancel(std::string_view reason);
    bool active() const;

private:
    std::shared_ptr<BackendPoolRequestControl> m_control;
};

class BackendPool final
{
public:
    explicit BackendPool(std::string name, std::unique_ptr<BackendFactory> factory = nullptr);
    ~BackendPool();

    BackendPool(const BackendPool&) = delete;
    BackendPool& operator=(const BackendPool&) = delete;

    bool start();
    void stop();
    bool submit(BackendPoolRequest request, std::string* error_out = nullptr);
    bool submit(BackendPoolRequest request,
                std::shared_ptr<BackendPoolRequestHandle>* handle_out,
                std::string* error_out = nullptr);

    BackendPoolStats stats() const;

private:
    friend class BackendPoolRequestHandle;

    struct EndpointKey
    {
        std::string address;
        uint16_t    port {0};
    };

    struct EndpointKeyHash
    {
        size_t operator()(const EndpointKey& key) const noexcept
        {
            auto hash = std::hash<std::string> {}(key.address);
            auto port = std::hash<uint16_t> {}(key.port);
            return hash ^ (port + 0x9e3779b9 + (hash << 6) + (hash >> 2));
        }
    };

    struct EndpointKeyEqual
    {
        bool operator()(const EndpointKey& lhs, const EndpointKey& rhs) const
        {
            return lhs.address == rhs.address && lhs.port == rhs.port;
        }
    };

    struct EndpointState
    {
        size_t             backend_count {0}; // Backends currently assigned to this endpoint.
        std::deque<size_t> idle_slots;        // May contain stale ids; validated when popped.
    };

    struct IdleEntry
    {
        mxb::TimePoint last_used {};
        size_t         slot_id {0};
    };

    struct IdleEntryLess
    {
        bool operator()(const IdleEntry& lhs, const IdleEntry& rhs) const
        {
            if (lhs.last_used < rhs.last_used)
            {
                return true;
            }
            if (rhs.last_used < lhs.last_used)
            {
                return false;
            }
            return lhs.slot_id < rhs.slot_id;
        }
    };

    struct ActiveRequest
    {
        uint64_t                                    request_id {0};
        BackendPoolRequest::CompletionHandler       completion;
        std::shared_ptr<maxscale::otel::Span>       span;       // Backend pool tracing span.
        std::shared_ptr<BackendPoolRequestControl>  control;    // Shared cancel/done state.
        mxb::Worker::DCId                           timeout_dcid {mxb::Worker::NO_CALL};
        bool                                        completed {false};
        bool                                        counted {false}; // Included in m_active_requests.
    };

    struct BackendSlot
    {
        size_t                         id {0};
        EndpointKey                    key;
        std::unique_ptr<BackendClient> backend;
        std::shared_ptr<ActiveRequest> active;       // Completion state owned until backend returns.
        mxb::TimePoint                 last_used {}; // Last idle timestamp for recycling.
        bool                           failed {false};
    };

    using BackendMap = std::unordered_map<size_t, BackendSlot>;
    using EndpointMap = std::unordered_map<EndpointKey, EndpointState, EndpointKeyHash, EndpointKeyEqual>;
    using IdleIndex = std::set<IdleEntry, IdleEntryLess>;

    void handle_submit(BackendPoolRequest request);
    bool try_start_request(BackendPoolRequest& request);
    bool start_on_slot(BackendSlot* slot, BackendPoolRequest& request);
    bool create_backend_for(BackendPoolRequest& request);
    BackendSlot* find_idle_backend(const EndpointKey& key);
    BackendSlot* find_oldest_idle_other(const EndpointKey& key);
    BackendSlot* find_slot(size_t slot_id);
    EndpointKey endpoint_key(const WorkerRequestContext& context) const;
    size_t count_endpoint_backends(const EndpointKey& key) const;
    bool can_create_backend(const EndpointKey& key, const BackendPoolLimits& limits) const;
    bool evict_idle_backend(const EndpointKey& key);
    bool remove_backend(size_t slot_id);
    bool reusable_idle_slot(const BackendSlot& slot) const;
    bool remove_if_unhealthy(BackendSlot* slot);
    void add_idle_slot(BackendSlot& slot);
    void remove_idle_slot(const BackendSlot& slot);
    void finish_request(size_t slot_id,
                        const std::shared_ptr<ActiveRequest>& active,
                        mem0::protocol::ResponseEnvelope&& response,
                        bool backend_failed);
    void schedule_request_timeout(size_t slot_id, const std::shared_ptr<ActiveRequest>& active);
    void cancel_request_timeout(const std::shared_ptr<ActiveRequest>& active);
    void handle_request_timeout(size_t slot_id, const std::shared_ptr<ActiveRequest>& active);
    void cancel_request(const std::shared_ptr<BackendPoolRequestControl>& control, std::string_view reason);
    void cancel_active_request(size_t slot_id,
                               const std::shared_ptr<ActiveRequest>& active,
                               std::string_view reason);
    void fail_request(BackendPoolRequest request, uint16_t status, std::string_view code, std::string_view message);
    void fail_active(const std::shared_ptr<ActiveRequest>& active,
                     uint16_t status,
                     std::string_view code,
                     std::string_view message);
    void mark_backend_failed(size_t slot_id);
    void remove_failed_backends();
    void reclaim_idle_backends();
    void schedule_reclaim();
    bool reclaim_dcall(mxb::Worker::Callable::Action action);
    void shutdown_pool();
    bool reserve_submit_slot(const BackendPoolLimits& limits);
    void release_submit_slot();
    void publish_limits(const BackendPoolLimits& limits);
    void publish_stats();
    void set_error(std::string* error_out, std::string_view message) const;

    static bool same_key(const EndpointKey& lhs, const EndpointKey& rhs);
    static size_t pending_submit_limit(const BackendPoolLimits& limits);

    std::string                     m_name;
    mxb::Worker                    m_worker;
    mxb::Worker::Callable          m_callable;      // Owns pool delayed calls on m_worker.
    std::unique_ptr<BackendFactory> m_factory;
    BackendMap                     m_backends;
    EndpointMap                    m_endpoints;
    IdleIndex                      m_idle_backends;
    BackendPoolLimits              m_limits;
    mxb::Worker::DCId              m_reclaim_dcid {mxb::Worker::NO_CALL};
    size_t                         m_next_backend_id {1};
    size_t                         m_active_requests {0};
    std::atomic<bool>              m_accepting {false}; // Submit gate during shutdown.
    std::atomic<bool>              m_started {false};   // Worker lifecycle state.
    std::atomic<bool>              m_stat_worker_running {false};
    std::atomic<int32_t>           m_stat_worker_id {-1};
    std::atomic<size_t>            m_pending_submits {0}; // Posted work waiting on pool worker handling.
    std::atomic<size_t>            m_stat_active_requests {0};
    std::atomic<size_t>            m_stat_total_backends {0};
    std::atomic<size_t>            m_stat_idle_backends {0};
    std::atomic<size_t>            m_stat_max_backends_per_endpoint {50};
    std::atomic<size_t>            m_stat_max_backends {200};
    std::atomic<int64_t>           m_stat_idle_timeout_seconds {300};
    std::atomic<int64_t>           m_stat_request_timeout_seconds {120};
    std::atomic<uint64_t>          m_stat_backend_starts {0};
    std::atomic<uint64_t>          m_stat_backend_failures {0};
    std::atomic<uint64_t>          m_stat_backend_recycles {0};
    std::atomic<uint64_t>          m_stat_backend_cancellations {0};
    std::atomic<uint64_t>          m_stat_backend_health_failures {0};
    std::atomic<uint64_t>          m_stat_pending_submit_rejects {0};
};
}
