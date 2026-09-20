#include "mem0wrap_backend_pool.hh"

#include "internal/otel.hh"

#include <jansson.h>
#include <maxbase/assert.hh>
#include <maxbase/format.hh>
#include <maxbase/string.hh>

#include <algorithm>
#include <cstdlib>
#include <utility>

using namespace std::chrono_literals;

namespace mem0wrap
{
namespace
{
void set_json_string(json_t* object, const char* key, std::string_view value)
{
    json_object_set_new(object, key, json_stringn_nocheck(value.data(), value.size()));
}

std::string json_error_body(std::string_view code, std::string_view message)
{
    auto* root = json_object();
    set_json_string(root, "error", code);
    set_json_string(root, "message", message);

    std::string rval = R"({"error":"mem0wrap_backend_pool_error"})";
    if (char* raw = json_dumps(root, JSON_COMPACT))
    {
        rval = raw;
        free(raw);
    }
    json_decref(root);
    return rval;
}

mem0::protocol::ResponseEnvelope make_pool_error(uint64_t request_id,
                                                 uint16_t status,
                                                 std::string_view code,
                                                 std::string_view message)
{
    mem0::protocol::ResponseEnvelope response;
    response.request_id = request_id;
    response.status = status;
    response.headers.emplace("content-type", "application/json");
    response.body = json_error_body(code, message);
    response.close_connection = true;
    return response;
}

std::string worker_name(std::string_view service)
{
    auto name = std::string("mem0wrap-pool-") + std::string(service);
    return name.size() > 63 ? name.substr(0, 63) : name;
}
}

BackendPoolLimits::BackendPoolLimits(const Router::Config::Values& cnf)
    : max_backends_per_endpoint(static_cast<size_t>(cnf.backend_pool_max_backends_per_endpoint))
    , max_backends(static_cast<size_t>(cnf.backend_pool_max_backends))
    , idle_timeout(cnf.backend_pool_idle_timeout)
    , request_timeout(cnf.backend_request_timeout)
{
}

BackendPoolRequestBuilder& BackendPoolRequestBuilder::with_worker_python(std::string value)
{
    m_request.worker_python = std::move(value);
    return *this;
}

BackendPoolRequestBuilder& BackendPoolRequestBuilder::with_worker_script(std::string value)
{
    m_request.worker_script = std::move(value);
    return *this;
}

BackendPoolRequestBuilder& BackendPoolRequestBuilder::with_mem0_source_dir(std::string value)
{
    m_request.mem0_source_dir = std::move(value);
    return *this;
}

BackendPoolRequestBuilder& BackendPoolRequestBuilder::with_context(WorkerRequestContext value)
{
    m_request.context = std::move(value);
    return *this;
}

BackendPoolRequestBuilder& BackendPoolRequestBuilder::with_envelope(mem0::protocol::RequestEnvelope value)
{
    m_request.envelope = std::move(value);
    return *this;
}

BackendPoolRequestBuilder& BackendPoolRequestBuilder::with_limits(BackendPoolLimits value)
{
    m_request.limits = std::move(value);
    return *this;
}

BackendPoolRequestBuilder& BackendPoolRequestBuilder::with_completion(BackendPoolRequest::CompletionHandler value)
{
    m_request.completion = std::move(value);
    return *this;
}

BackendPoolRequest BackendPoolRequestBuilder::build()
{
    return std::move(m_request);
}

BackendPoolRequestHandle::BackendPoolRequestHandle(std::shared_ptr<BackendPoolRequestControl> control)
    : m_control(std::move(control))
{
}

BackendPoolRequestHandle::~BackendPoolRequestHandle()
{
    cancel("mem0wrap backend request handle destroyed");
}

void BackendPoolRequestHandle::release()
{
    if (m_control)
    {
        m_control->done.store(true, std::memory_order_release);
        m_control.reset();
    }
}

void BackendPoolRequestHandle::cancel(std::string_view reason)
{
    auto control = std::exchange(m_control, {});
    if (!control)
    {
        return;
    }

    bool expected = false;
    if (control->done.compare_exchange_strong(expected, true,
                                              std::memory_order_acq_rel,
                                              std::memory_order_acquire))
    {
        control->cancelled.store(true, std::memory_order_release);
        if (control->pool)
        {
            control->pool->cancel_request(control, reason);
        }
    }
}

bool BackendPoolRequestHandle::active() const
{
    return m_control && !m_control->done.load(std::memory_order_acquire);
}

BackendPool::BackendPool(std::string name, std::unique_ptr<BackendFactory> factory)
    : m_name(std::move(name))
    , m_callable(&m_worker)
    , m_factory(factory ? std::move(factory) : create_backend_factory())
{
}

BackendPool::~BackendPool()
{
    stop();
}

bool BackendPool::start()
{
    if (m_started.load(std::memory_order_acquire))
    {
        return true;
    }

    auto ok = m_worker.start(worker_name(m_name));
    m_started.store(ok, std::memory_order_release);
    m_accepting.store(ok, std::memory_order_release);
    m_stat_worker_running.store(ok, std::memory_order_relaxed);
    m_stat_worker_id.store(ok ? m_worker.id() : -1, std::memory_order_relaxed);
    return ok;
}

void BackendPool::stop()
{
    if (!m_started.exchange(false, std::memory_order_acq_rel))
    {
        return;
    }

    m_accepting.store(false, std::memory_order_release);
    static_cast<void>(m_worker.call([this]() {
        shutdown_pool();
    }));
    m_worker.shutdown();
    m_worker.join();
    m_stat_worker_running.store(false, std::memory_order_relaxed);
}

bool BackendPool::submit(BackendPoolRequest request, std::string* error_out)
{
    return submit(std::move(request), nullptr, error_out);
}

bool BackendPool::submit(BackendPoolRequest request,
                         std::shared_ptr<BackendPoolRequestHandle>* handle_out,
                         std::string* error_out)
{
    if (!m_accepting.load(std::memory_order_acquire))
    {
        set_error(error_out, "mem0wrap backend pool is not running");
        return false;
    }

    auto control = std::make_shared<BackendPoolRequestControl>();
    control->pool = this;
    control->request_id = request.envelope.request_id;
    request.control = control;

    auto shared = std::make_shared<BackendPoolRequest>(std::move(request));
    if (!reserve_submit_slot(shared->limits))
    {
        control->done.store(true, std::memory_order_release);
        set_error(error_out, "mem0wrap backend pool submit admission limit reached");
        return false;
    }

    auto posted = m_worker.execute([this, shared]() {
        struct SubmitSlot
        {
            BackendPool* pool {nullptr};

            ~SubmitSlot()
            {
                pool->release_submit_slot();
            }
        } slot {this};

        handle_submit(std::move(*shared));
    }, mxb::Worker::EXECUTE_QUEUED);

    if (!posted)
    {
        shared->control->done.store(true, std::memory_order_release);
        release_submit_slot();
        set_error(error_out, "failed to post request to mem0wrap backend pool worker");
    }
    else if (handle_out)
    {
        *handle_out = std::make_shared<BackendPoolRequestHandle>(shared->control);
    }
    return posted;
}

BackendPoolStats BackendPool::stats() const
{
    BackendPoolStats rval;
    rval.worker_running = m_stat_worker_running.load(std::memory_order_relaxed);
    rval.worker_id = m_stat_worker_id.load(std::memory_order_relaxed);
    rval.pending_submits = m_pending_submits.load(std::memory_order_relaxed);
    rval.active_requests = m_stat_active_requests.load(std::memory_order_relaxed);
    rval.total_backends = m_stat_total_backends.load(std::memory_order_relaxed);
    rval.idle_backends = m_stat_idle_backends.load(std::memory_order_relaxed);
    rval.max_backends_per_endpoint = m_stat_max_backends_per_endpoint.load(std::memory_order_relaxed);
    rval.max_backends = m_stat_max_backends.load(std::memory_order_relaxed);
    rval.idle_timeout = std::chrono::seconds(m_stat_idle_timeout_seconds.load(std::memory_order_relaxed));
    rval.request_timeout = std::chrono::seconds(m_stat_request_timeout_seconds.load(std::memory_order_relaxed));
    rval.backend_starts = m_stat_backend_starts.load(std::memory_order_relaxed);
    rval.backend_failures = m_stat_backend_failures.load(std::memory_order_relaxed);
    rval.backend_recycles = m_stat_backend_recycles.load(std::memory_order_relaxed);
    rval.backend_cancellations = m_stat_backend_cancellations.load(std::memory_order_relaxed);
    rval.backend_health_failures = m_stat_backend_health_failures.load(std::memory_order_relaxed);
    rval.pending_submit_rejects = m_stat_pending_submit_rejects.load(std::memory_order_relaxed);
    return rval;
}

void BackendPool::handle_submit(BackendPoolRequest request)
{
    publish_limits(request.limits);
    request.limits = m_limits;

    if (request.control && request.control->cancelled.load(std::memory_order_acquire))
    {
        fail_request(std::move(request),
                     503,
                     "backend_request_cancelled",
                     "mem0wrap backend request was cancelled");
        publish_stats();
        return;
    }

    if (try_start_request(request))
    {
        publish_stats();
        return;
    }

    fail_request(std::move(request), 503, "backend_pool_full", "mem0wrap backend pool is full");
    publish_stats();
}

bool BackendPool::try_start_request(BackendPoolRequest& request)
{
    auto key = endpoint_key(request.context);

    if (auto* slot = find_idle_backend(key))
    {
        return start_on_slot(slot, request);
    }

    if (can_create_backend(key, request.limits))
    {
        return create_backend_for(request);
    }

    if (evict_idle_backend(key) && can_create_backend(key, request.limits))
    {
        return create_backend_for(request);
    }

    return false;
}

bool BackendPool::start_on_slot(BackendSlot* slot, BackendPoolRequest& request)
{
    remove_idle_slot(*slot);

    auto active = std::make_shared<ActiveRequest>();
    active->request_id = request.envelope.request_id;
    active->completion = std::move(request.completion);
    active->control = request.control;
    active->span = maxscale::otel::start_span(
        "mem0wrap.backend_pool",
        request.envelope.trace_context,
        {
            {"mem0.backend.endpoint", request.context.endpoint.address},
            {"mem0.shard.id", request.context.tenant.shard_id},
            {"mem0.db.name", request.context.endpoint.shard_database},
        });
    active->span->set_attribute("mem0.request_id", static_cast<int64_t>(active->request_id));
    request.envelope.trace_context = maxscale::otel::span_context(active->span, request.envelope.trace_context);
    slot->active = active;
    active->counted = true;
    ++m_active_requests;

    auto slot_id = slot->id;
    if (active->control && active->control->cancelled.load(std::memory_order_acquire))
    {
        cancel_active_request(slot_id, active, "mem0wrap backend request was cancelled");
        publish_stats();
        return true;
    }

    auto handler = [this, slot_id, active](mem0::protocol::ResponseEnvelope&& response, bool failed) {
        finish_request(slot_id, active, std::move(response), failed);
    };

    std::string error;
    if (slot->backend->submit(std::move(request.context), std::move(request.envelope), std::move(handler), &error))
    {
        if (!active->completed)
        {
            schedule_request_timeout(slot_id, active);
        }
        publish_stats();
        return true;
    }

    slot->active.reset();
    active->counted = false;
    --m_active_requests;
    fail_active(active, 503, "backend_submit_failed", error);
    slot->failed = true;
    m_stat_backend_failures.fetch_add(1, std::memory_order_relaxed);
    remove_failed_backends();
    publish_stats();
    return true;
}

bool BackendPool::create_backend_for(BackendPoolRequest& request)
{
    auto key = endpoint_key(request.context);
    auto slot_id = m_next_backend_id++;
    auto backend = m_factory->create(std::move(request.worker_python),
                                     std::move(request.worker_script),
                                     std::move(request.mem0_source_dir));
    auto failure_handler = [this, slot_id]() {
        mark_backend_failed(slot_id);
    };

    backend->set_failure_handler(std::move(failure_handler));
    auto endpoint_key = key;
    auto& endpoint = m_endpoints[endpoint_key];
    ++endpoint.backend_count;

    auto [it, inserted] = m_backends.emplace(
        slot_id, BackendSlot {slot_id, std::move(key), std::move(backend), nullptr, mxb::Clock::now(), false});
    mxb_assert(inserted);
    m_stat_backend_starts.fetch_add(1, std::memory_order_relaxed);
    return start_on_slot(&it->second, request);
}

BackendPool::BackendSlot* BackendPool::find_idle_backend(const EndpointKey& key)
{
    auto endpoint_it = m_endpoints.find(key);
    if (endpoint_it == m_endpoints.end())
    {
        return nullptr;
    }

    auto& idle_slots = endpoint_it->second.idle_slots;
    while (!idle_slots.empty())
    {
        auto slot_id = idle_slots.front();
        idle_slots.pop_front();

        auto* slot = find_slot(slot_id);
        if (slot && same_key(slot->key, key) && remove_if_unhealthy(slot))
        {
            continue;
        }

        if (slot && same_key(slot->key, key) && reusable_idle_slot(*slot)
            && m_idle_backends.count({slot->last_used, slot->id}) != 0)
        {
            return slot;
        }
    }

    return nullptr;
}

BackendPool::BackendSlot* BackendPool::find_oldest_idle_other(const EndpointKey& key)
{
    for (auto it = m_idle_backends.begin(); it != m_idle_backends.end(); )
    {
        auto* slot = find_slot(it->slot_id);
        if (slot && remove_if_unhealthy(slot))
        {
            it = m_idle_backends.begin();
            continue;
        }

        if (!slot || !reusable_idle_slot(*slot) || slot->last_used < it->last_used || it->last_used < slot->last_used)
        {
            it = m_idle_backends.erase(it);
            continue;
        }

        if (!same_key(slot->key, key))
        {
            return slot;
        }

        ++it;
    }

    return nullptr;
}

BackendPool::BackendSlot* BackendPool::find_slot(size_t slot_id)
{
    auto it = m_backends.find(slot_id);
    return it == m_backends.end() ? nullptr : &it->second;
}

BackendPool::EndpointKey BackendPool::endpoint_key(const WorkerRequestContext& context) const
{
    return {context.endpoint.address, context.endpoint.port};
}

size_t BackendPool::count_endpoint_backends(const EndpointKey& key) const
{
    auto endpoint_it = m_endpoints.find(key);
    return endpoint_it == m_endpoints.end() ? 0 : endpoint_it->second.backend_count;
}

bool BackendPool::can_create_backend(const EndpointKey& key, const BackendPoolLimits& limits) const
{
    return m_backends.size() < limits.max_backends
           && count_endpoint_backends(key) < limits.max_backends_per_endpoint;
}

bool BackendPool::evict_idle_backend(const EndpointKey& key)
{
    auto* slot = find_oldest_idle_other(key);
    if (!slot)
    {
        return false;
    }

    auto slot_id = slot->id;
    if (remove_backend(slot_id))
    {
        m_stat_backend_recycles.fetch_add(1, std::memory_order_relaxed);
        return true;
    }

    return false;
}

bool BackendPool::remove_backend(size_t slot_id)
{
    auto it = m_backends.find(slot_id);
    if (it == m_backends.end())
    {
        return false;
    }

    auto& slot = it->second;
    remove_idle_slot(slot);

    auto endpoint_it = m_endpoints.find(slot.key);
    if (endpoint_it != m_endpoints.end())
    {
        mxb_assert(endpoint_it->second.backend_count > 0);
        --endpoint_it->second.backend_count;
        if (endpoint_it->second.backend_count == 0)
        {
            m_endpoints.erase(endpoint_it);
        }
    }

    m_backends.erase(it);
    return true;
}

bool BackendPool::reusable_idle_slot(const BackendSlot& slot) const
{
    return !slot.failed && !slot.active && slot.backend->idle() && slot.backend->healthy();
}

bool BackendPool::remove_if_unhealthy(BackendSlot* slot)
{
    if (!slot || slot->backend->healthy())
    {
        return false;
    }

    auto slot_id = slot->id;
    slot->failed = true;
    m_stat_backend_health_failures.fetch_add(1, std::memory_order_relaxed);
    remove_backend(slot_id);
    return true;
}

void BackendPool::add_idle_slot(BackendSlot& slot)
{
    mxb_assert(reusable_idle_slot(slot));
    m_idle_backends.insert({slot.last_used, slot.id});

    auto endpoint_it = m_endpoints.find(slot.key);
    mxb_assert(endpoint_it != m_endpoints.end());
    endpoint_it->second.idle_slots.push_back(slot.id);
}

void BackendPool::remove_idle_slot(const BackendSlot& slot)
{
    m_idle_backends.erase({slot.last_used, slot.id});
}

void BackendPool::finish_request(size_t slot_id,
                                 const std::shared_ptr<ActiveRequest>& active,
                                 mem0::protocol::ResponseEnvelope&& response,
                                 bool backend_failed)
{
    if (!active || active->completed)
    {
        return;
    }

    cancel_request_timeout(active);
    active->completed = true;
    if (active->counted)
    {
        active->counted = false;
        mxb_assert(m_active_requests > 0);
        --m_active_requests;
    }

    if (active->control)
    {
        active->control->done.store(true, std::memory_order_release);
    }

    if (active->control && active->control->cancelled.load(std::memory_order_acquire) && !backend_failed)
    {
        response = make_pool_error(active->request_id,
                                   503,
                                   "backend_request_cancelled",
                                   "mem0wrap backend request was cancelled");
        backend_failed = true;
    }

    if (active->span)
    {
        active->span->set_attribute("http.response.status_code", static_cast<int64_t>(response.status));
        if (response.status >= 400)
        {
            active->span->set_status_error(response.body);
        }
        else
        {
            active->span->set_status_ok();
        }
        active->span->end();
        active->span.reset();
    }

    auto completion = std::move(active->completion);
    if (completion)
    {
        completion(std::move(response));
    }

    bool slot_failed = backend_failed;
    if (auto* slot = find_slot(slot_id))
    {
        slot->active.reset();
        slot->last_used = mxb::Clock::now();
        slot_failed = slot->failed || backend_failed;
        slot->failed = slot_failed;
        if (!slot_failed)
        {
            add_idle_slot(*slot);
        }
    }

    if (slot_failed)
    {
        if (backend_failed)
        {
            m_stat_backend_failures.fetch_add(1, std::memory_order_relaxed);
        }
        m_worker.lcall([this]() {
            remove_failed_backends();
            publish_stats();
        });
        publish_stats();
        return;
    }

    reclaim_idle_backends();
    schedule_reclaim();
    publish_stats();
}

void BackendPool::schedule_request_timeout(size_t slot_id, const std::shared_ptr<ActiveRequest>& active)
{
    if (m_limits.request_timeout.count() <= 0)
    {
        return;
    }

    auto delay = std::chrono::duration_cast<std::chrono::milliseconds>(m_limits.request_timeout);
    active->timeout_dcid = m_callable.dcall(delay, [this, slot_id, active](mxb::Worker::Callable::Action action) {
        if (action == mxb::Worker::Callable::EXECUTE)
        {
            active->timeout_dcid = mxb::Worker::NO_CALL;
            handle_request_timeout(slot_id, active);
        }
        return false;
    });
}

void BackendPool::cancel_request_timeout(const std::shared_ptr<ActiveRequest>& active)
{
    if (active && active->timeout_dcid != mxb::Worker::NO_CALL)
    {
        m_callable.cancel_dcall(active->timeout_dcid, false);
        active->timeout_dcid = mxb::Worker::NO_CALL;
    }
}

void BackendPool::handle_request_timeout(size_t slot_id, const std::shared_ptr<ActiveRequest>& active)
{
    if (!active || active->completed)
    {
        return;
    }

    auto response = make_pool_error(active->request_id,
                                    504,
                                    "backend_request_timeout",
                                    "mem0wrap backend request timed out");
    finish_request(slot_id, active, std::move(response), true);
}

void BackendPool::cancel_request(const std::shared_ptr<BackendPoolRequestControl>& control,
                                 std::string_view reason)
{
    if (!control || !m_started.load(std::memory_order_acquire))
    {
        return;
    }

    auto message = std::string(reason);
    static_cast<void>(m_worker.execute([this, control, message = std::move(message)]() {
        for (auto& [slot_id, slot] : m_backends)
        {
            if (slot.active && slot.active->control == control)
            {
                cancel_active_request(slot_id, slot.active, message);
                publish_stats();
                return;
            }
        }
    }, mxb::Worker::EXECUTE_QUEUED));
}

void BackendPool::cancel_active_request(size_t slot_id,
                                        const std::shared_ptr<ActiveRequest>& active,
                                        std::string_view reason)
{
    if (!active || active->completed)
    {
        return;
    }

    if (auto* slot = find_slot(slot_id))
    {
        slot->failed = true;
        slot->backend->cancel(reason);
    }

    m_stat_backend_cancellations.fetch_add(1, std::memory_order_relaxed);
    auto response = make_pool_error(active->request_id,
                                    503,
                                    "backend_request_cancelled",
                                    reason.empty() ? "mem0wrap backend request was cancelled" : reason);
    finish_request(slot_id, active, std::move(response), true);
}

void BackendPool::fail_request(BackendPoolRequest request,
                               uint16_t status,
                               std::string_view code,
                               std::string_view message)
{
    auto span = maxscale::otel::start_span("mem0wrap.backend_pool", request.envelope.trace_context);
    span->set_attribute("mem0.request_id", static_cast<int64_t>(request.envelope.request_id));
    span->set_attribute("http.response.status_code", static_cast<int64_t>(status));
    span->set_status_error(message);
    span->end();

    if (request.control)
    {
        request.control->done.store(true, std::memory_order_release);
    }

    auto response = make_pool_error(request.envelope.request_id, status, code, message);
    if (request.completion)
    {
        request.completion(std::move(response));
    }
}

void BackendPool::fail_active(const std::shared_ptr<ActiveRequest>& active,
                              uint16_t status,
                              std::string_view code,
                              std::string_view message)
{
    if (!active || active->completed)
    {
        return;
    }

    cancel_request_timeout(active);
    active->completed = true;
    if (active->counted)
    {
        active->counted = false;
        mxb_assert(m_active_requests > 0);
        --m_active_requests;
    }

    if (active->control)
    {
        active->control->done.store(true, std::memory_order_release);
    }

    if (active->span)
    {
        active->span->set_attribute("http.response.status_code", static_cast<int64_t>(status));
        if (!code.empty())
        {
            active->span->set_status_error(message);
        }
        active->span->end();
        active->span.reset();
    }

    if (!code.empty())
    {
        auto response = make_pool_error(active->request_id, status, code, message);
        auto completion = std::move(active->completion);
        if (completion)
        {
            completion(std::move(response));
        }
    }
}

void BackendPool::mark_backend_failed(size_t slot_id)
{
    if (auto* slot = find_slot(slot_id))
    {
        remove_idle_slot(*slot);
        slot->failed = true;
        m_stat_backend_failures.fetch_add(1, std::memory_order_relaxed);
        m_worker.lcall([this]() {
            remove_failed_backends();
            publish_stats();
        });
    }
}

void BackendPool::remove_failed_backends()
{
    for (auto it = m_backends.begin(); it != m_backends.end(); )
    {
        auto& slot = it->second;
        if (slot.failed && (!slot.active || slot.active->completed))
        {
            auto slot_id = it->first;
            ++it;
            remove_backend(slot_id);
        }
        else
        {
            ++it;
        }
    }
}

void BackendPool::reclaim_idle_backends()
{
    size_t recycled = 0;
    if (m_limits.idle_timeout.count() > 0)
    {
        auto now = mxb::Clock::now();
        auto timeout = m_limits.idle_timeout;
        while (!m_idle_backends.empty())
        {
            auto entry = *m_idle_backends.begin();
            auto* slot = find_slot(entry.slot_id);
            if (slot && remove_if_unhealthy(slot))
            {
                continue;
            }

            if (!slot || !reusable_idle_slot(*slot)
                || slot->last_used < entry.last_used || entry.last_used < slot->last_used)
            {
                m_idle_backends.erase(m_idle_backends.begin());
                continue;
            }

            if (now - slot->last_used < timeout)
            {
                break;
            }

            if (remove_backend(slot->id))
            {
                ++recycled;
            }
        }
    }
    else
    {
        while (!m_idle_backends.empty())
        {
            auto entry = *m_idle_backends.begin();
            if (remove_backend(entry.slot_id))
            {
                ++recycled;
            }
            else
            {
                m_idle_backends.erase(m_idle_backends.begin());
            }
        }
    }

    if (recycled != 0)
    {
        m_stat_backend_recycles.fetch_add(recycled, std::memory_order_relaxed);
    }
}

void BackendPool::schedule_reclaim()
{
    if (m_reclaim_dcid != mxb::Worker::NO_CALL)
    {
        m_callable.cancel_dcall(m_reclaim_dcid, false);
        m_reclaim_dcid = mxb::Worker::NO_CALL;
    }

    if (!m_idle_backends.empty() && m_limits.idle_timeout.count() > 0)
    {
        auto now = mxb::Clock::now();
        while (!m_idle_backends.empty())
        {
            auto entry = *m_idle_backends.begin();
            auto* slot = find_slot(entry.slot_id);
            if (slot && remove_if_unhealthy(slot))
            {
                continue;
            }

            if (!slot || !reusable_idle_slot(*slot)
                || slot->last_used < entry.last_used || entry.last_used < slot->last_used)
            {
                m_idle_backends.erase(m_idle_backends.begin());
                continue;
            }

            auto age = now - slot->last_used;
            auto remaining = std::chrono::duration_cast<std::chrono::milliseconds>(m_limits.idle_timeout - age);
            auto delay = std::max(remaining, 1ms);
            m_reclaim_dcid = m_callable.dcall(delay, &BackendPool::reclaim_dcall, this);
            break;
        }
    }
}

bool BackendPool::reclaim_dcall(mxb::Worker::Callable::Action action)
{
    m_reclaim_dcid = mxb::Worker::NO_CALL;
    if (action == mxb::Worker::Callable::EXECUTE)
    {
        reclaim_idle_backends();
        schedule_reclaim();
        publish_stats();
    }
    return false;
}

void BackendPool::shutdown_pool()
{
    if (m_reclaim_dcid != mxb::Worker::NO_CALL)
    {
        m_callable.cancel_dcall(m_reclaim_dcid, false);
        m_reclaim_dcid = mxb::Worker::NO_CALL;
    }

    for (auto& item : m_backends)
    {
        auto& slot = item.second;
        fail_active(slot.active, 503, "backend_pool_shutdown", "mem0wrap backend pool is shutting down");
        slot.active.reset();
    }

    while (!m_backends.empty())
    {
        remove_backend(m_backends.begin()->first);
    }
    m_endpoints.clear();
    m_idle_backends.clear();
    m_active_requests = 0;
    publish_stats();
}

bool BackendPool::reserve_submit_slot(const BackendPoolLimits& limits)
{
    auto limit = pending_submit_limit(limits);
    auto current = m_pending_submits.load(std::memory_order_relaxed);
    while (current < limit)
    {
        if (m_pending_submits.compare_exchange_weak(current, current + 1,
                                                    std::memory_order_acq_rel,
                                                    std::memory_order_relaxed))
        {
            return true;
        }
    }

    m_stat_pending_submit_rejects.fetch_add(1, std::memory_order_relaxed);
    return false;
}

void BackendPool::release_submit_slot()
{
    auto previous = m_pending_submits.fetch_sub(1, std::memory_order_acq_rel);
    mxb_assert(previous > 0);
}

void BackendPool::publish_limits(const BackendPoolLimits& limits)
{
    m_limits = limits;
    m_limits.max_backends_per_endpoint = std::max<size_t>(1, m_limits.max_backends_per_endpoint);
    m_limits.max_backends = std::max<size_t>(1, m_limits.max_backends);
    m_stat_max_backends_per_endpoint.store(m_limits.max_backends_per_endpoint, std::memory_order_relaxed);
    m_stat_max_backends.store(m_limits.max_backends, std::memory_order_relaxed);
    m_stat_idle_timeout_seconds.store(m_limits.idle_timeout.count(), std::memory_order_relaxed);
    m_stat_request_timeout_seconds.store(m_limits.request_timeout.count(), std::memory_order_relaxed);
}

void BackendPool::publish_stats()
{
    m_stat_active_requests.store(m_active_requests, std::memory_order_relaxed);
    m_stat_total_backends.store(m_backends.size(), std::memory_order_relaxed);
    m_stat_idle_backends.store(m_idle_backends.size(), std::memory_order_relaxed);
}

void BackendPool::set_error(std::string* error_out, std::string_view message) const
{
    if (error_out)
    {
        error_out->assign(message.data(), message.size());
    }
}

bool BackendPool::same_key(const EndpointKey& lhs, const EndpointKey& rhs)
{
    return lhs.address == rhs.address && lhs.port == rhs.port;
}

size_t BackendPool::pending_submit_limit(const BackendPoolLimits& limits)
{
    return std::max<size_t>(1, limits.max_backends);
}
}
