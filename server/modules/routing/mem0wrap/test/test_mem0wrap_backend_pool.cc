#include "mem0wrap_backend_pool.hh"

#include "../../../../core/test/test_utils.hh"

#include <catch2/catch_test_macros.hpp>
#include <maxbase/semaphore.hh>

#include <algorithm>
#include <condition_variable>
#include <functional>
#include <mutex>
#include <string_view>
#include <thread>
#include <vector>

using namespace std::chrono_literals;
using namespace mem0wrap;

namespace
{
class ResponseCollector
{
public:
    BackendPoolRequest::CompletionHandler handler()
    {
        return [this](mem0::protocol::ResponseEnvelope&& response) {
            std::lock_guard<std::mutex> guard(m_lock);
            m_responses.emplace_back(response.request_id, response.status);
            m_sem.post();
        };
    }

    void wait_for(size_t n)
    {
        while (m_waited < n)
        {
            m_sem.wait();
            ++m_waited;
        }
        REQUIRE(size() >= n);
    }

    bool has_status(uint64_t request_id, uint16_t status) const
    {
        std::lock_guard<std::mutex> guard(m_lock);
        return std::find(m_responses.begin(), m_responses.end(), std::make_pair(request_id, status))
               != m_responses.end();
    }

    size_t size() const
    {
        std::lock_guard<std::mutex> guard(m_lock);
        return m_responses.size();
    }

private:
    mutable std::mutex                          m_lock;
    std::vector<std::pair<uint64_t, uint16_t>>  m_responses;
    mxb::Semaphore                              m_sem;
    size_t                                      m_waited {0};
};

struct FakeBackendState : public std::enable_shared_from_this<FakeBackendState>
{
    explicit FakeBackendState(size_t id)
        : backend_id(id)
    {
    }

    bool complete(uint16_t status = 200, bool failed = false)
    {
        auto self = shared_from_this();
        auto* worker = current_worker();
        return worker && worker->execute([self, status, failed]() {
            self->complete_on_worker(status, failed);
        }, mxb::Worker::EXECUTE_QUEUED);
    }

    bool active_request(uint64_t request_id) const
    {
        std::lock_guard<std::mutex> guard(lock);
        return alive && active && active_id == request_id;
    }

    bool is_alive() const
    {
        std::lock_guard<std::mutex> guard(lock);
        return alive;
    }

    bool is_healthy() const
    {
        std::lock_guard<std::mutex> guard(lock);
        return alive && healthy;
    }

    void mark_unhealthy()
    {
        std::lock_guard<std::mutex> guard(lock);
        healthy = false;
        cv.notify_all();
    }

    size_t cancellation_count() const
    {
        std::lock_guard<std::mutex> guard(lock);
        return cancellations;
    }

    mxb::Worker* current_worker() const
    {
        std::lock_guard<std::mutex> guard(lock);
        return worker;
    }

    void complete_on_worker(uint16_t status, bool failed)
    {
        BackendClient::ResponseHandler cb;
        uint64_t request_id = 0;

        {
            std::lock_guard<std::mutex> guard(lock);
            if (!alive || !active)
            {
                return;
            }
            active = false;
            request_id = active_id;
            cb = std::move(handler);
        }

        mem0::protocol::ResponseEnvelope response;
        response.request_id = request_id;
        response.status = status;
        response.body = "{}";
        cb(std::move(response), failed);
        cv.notify_all();
    }

    const size_t                    backend_id;
    mutable std::mutex              lock;
    std::condition_variable         cv;
    mxb::Worker*                    worker {nullptr};
    BackendClient::ResponseHandler  handler;
    BackendClient::FailureHandler   failure_handler;
    uint64_t                        active_id {0};
    size_t                          cancellations {0};
    bool                            alive {true};
    bool                            healthy {true};
    bool                            active {false};
};

class FakeBackend final : public BackendClient
{
public:
    explicit FakeBackend(std::shared_ptr<FakeBackendState> state)
        : m_state(std::move(state))
    {
    }

    ~FakeBackend() override
    {
        std::lock_guard<std::mutex> guard(m_state->lock);
        m_state->alive = false;
        m_state->active = false;
        m_state->handler = nullptr;
    }

    bool submit(WorkerRequestContext context,
                mem0::protocol::RequestEnvelope envelope,
                ResponseHandler handler,
                std::string* error_out) override
    {
        static_cast<void>(context);
        std::lock_guard<std::mutex> guard(m_state->lock);
        if (m_state->active)
        {
            if (error_out)
            {
                *error_out = "fake backend is busy";
            }
            return false;
        }

        m_state->worker = mxb::Worker::get_current();
        m_state->active = true;
        m_state->active_id = envelope.request_id;
        m_state->handler = std::move(handler);
        m_state->cv.notify_all();
        return true;
    }

    bool matches_endpoint(const WorkerRequestContext& context) const override
    {
        static_cast<void>(context);
        return true;
    }

    bool idle() const override
    {
        std::lock_guard<std::mutex> guard(m_state->lock);
        return m_state->alive && !m_state->active;
    }

    bool healthy() const override
    {
        return m_state->is_healthy();
    }

    void cancel(std::string_view reason) override
    {
        static_cast<void>(reason);
        {
            std::lock_guard<std::mutex> guard(m_state->lock);
            m_state->alive = false;
            m_state->healthy = false;
            m_state->active = false;
            m_state->handler = nullptr;
            ++m_state->cancellations;
        }
        m_state->cv.notify_all();
    }

    void set_failure_handler(FailureHandler handler) override
    {
        std::lock_guard<std::mutex> guard(m_state->lock);
        m_state->failure_handler = std::move(handler);
    }

private:
    std::shared_ptr<FakeBackendState> m_state;
};

class FakeBackendFactory final : public BackendFactory
{
public:
    std::unique_ptr<BackendClient> create(std::string python,
                                          std::string script,
                                          std::string mem0_source_dir) override
    {
        static_cast<void>(python);
        static_cast<void>(script);
        static_cast<void>(mem0_source_dir);

        {
            std::unique_lock<std::mutex> guard(m_lock);
            ++m_create_attempts;
            m_cv.notify_all();
            m_cv.wait(guard, [&]() {
                return !m_block_creates;
            });
        }

        auto state = std::make_shared<FakeBackendState>(m_next_id++);
        {
            std::lock_guard<std::mutex> guard(m_lock);
            m_states.push_back(state);
        }
        m_cv.notify_all();
        return std::make_unique<FakeBackend>(std::move(state));
    }

    void block_creates()
    {
        std::lock_guard<std::mutex> guard(m_lock);
        m_block_creates = true;
    }

    void release_creates()
    {
        {
            std::lock_guard<std::mutex> guard(m_lock);
            m_block_creates = false;
        }
        m_cv.notify_all();
    }

    bool wait_count(size_t n)
    {
        std::unique_lock<std::mutex> guard(m_lock);
        return m_cv.wait_for(guard, 2s, [&]() {
            return m_states.size() >= n;
        });
    }

    bool wait_create_attempts(size_t n)
    {
        std::unique_lock<std::mutex> guard(m_lock);
        return m_cv.wait_for(guard, 2s, [&]() {
            return m_create_attempts >= n;
        });
    }

    std::shared_ptr<FakeBackendState> state(size_t index)
    {
        std::lock_guard<std::mutex> guard(m_lock);
        return index < m_states.size() ? m_states[index] : nullptr;
    }

    std::shared_ptr<FakeBackendState> find_active(uint64_t request_id)
    {
        std::lock_guard<std::mutex> guard(m_lock);
        auto it = std::find_if(m_states.begin(), m_states.end(), [request_id](const auto& state) {
            return state->active_request(request_id);
        });
        return it == m_states.end() ? nullptr : *it;
    }

    size_t state_count()
    {
        std::lock_guard<std::mutex> guard(m_lock);
        return m_states.size();
    }

private:
    std::mutex                                      m_lock;
    std::condition_variable                         m_cv;
    std::vector<std::shared_ptr<FakeBackendState>> m_states;
    size_t                                          m_next_id {1};
    size_t                                          m_create_attempts {0};
    bool                                            m_block_creates {false};
};

BackendPoolLimits limits(size_t per_endpoint,
                         size_t total,
                         std::chrono::seconds idle_timeout = 300s,
                         std::chrono::seconds request_timeout = 120s)
{
    BackendPoolLimits rval;
    rval.max_backends_per_endpoint = per_endpoint;
    rval.max_backends = total;
    rval.idle_timeout = idle_timeout;
    rval.request_timeout = request_timeout;
    return rval;
}

BackendPoolRequest request(uint64_t id,
                           std::string address,
                           BackendPoolLimits request_limits,
                           ResponseCollector& responses)
{
    WorkerRequestContext context;
    context.endpoint.address = std::move(address);
    context.endpoint.port = 5432;

    mem0::protocol::RequestEnvelope envelope;
    envelope.request_id = id;
    envelope.method = "POST";
    envelope.path = "/v1/memories/";

    BackendPoolRequestBuilder builder;
    return builder.with_worker_python("python3")
        .with_worker_script("fake-worker")
        .with_mem0_source_dir("fake-source")
        .with_context(std::move(context))
        .with_envelope(std::move(envelope))
        .with_limits(request_limits)
        .with_completion(responses.handler())
        .build();
}

bool wait_until(std::function<bool()> predicate)
{
    for (int i = 0; i < 200; ++i)
    {
        if (predicate())
        {
            return true;
        }
        std::this_thread::sleep_for(10ms);
    }
    return predicate();
}
}

SCENARIO("mem0wrap backend pool limits work posted to the pool worker")
{
    run_unit_test([]() {
        auto factory = std::make_unique<FakeBackendFactory>();
        auto* raw_factory = factory.get();
        raw_factory->block_creates();

        BackendPool pool("admission-test", std::move(factory));
        ResponseCollector responses;
        auto pool_limits = limits(2, 2);

        REQUIRE(pool.start());
        REQUIRE(pool.submit(request(1, "127.0.0.1", pool_limits, responses)));
        REQUIRE(raw_factory->wait_create_attempts(1));
        REQUIRE(pool.submit(request(2, "127.0.0.1", pool_limits, responses)));

        std::string error;
        CHECK_FALSE(pool.submit(request(3, "127.0.0.1", pool_limits, responses), &error));
        CHECK(error.find("admission limit") != std::string::npos);
        CHECK(pool.stats().pending_submits == 2);
        CHECK(pool.stats().pending_submit_rejects == 1);

        raw_factory->release_creates();
        REQUIRE(raw_factory->wait_count(2));
        REQUIRE(wait_until([&]() {
            return raw_factory->find_active(1) != nullptr;
        }));
        REQUIRE(wait_until([&]() {
            return raw_factory->find_active(2) != nullptr;
        }));

        REQUIRE(raw_factory->state(0)->complete());
        REQUIRE(raw_factory->state(1)->complete());
        responses.wait_for(2);
        CHECK(responses.has_status(1, 200));
        CHECK(responses.has_status(2, 200));
        REQUIRE(wait_until([&]() {
            return pool.stats().pending_submits == 0;
        }));
        pool.stop();
    });
}

SCENARIO("mem0wrap backend pool rejects requests when endpoint pool is full")
{
    run_unit_test([]() {
        auto factory = std::make_unique<FakeBackendFactory>();
        auto* raw_factory = factory.get();
        BackendPool pool("endpoint-full-test", std::move(factory));
        ResponseCollector responses;
        auto pool_limits = limits(2, 4);

        REQUIRE(pool.start());
        REQUIRE(pool.submit(request(1, "127.0.0.1", pool_limits, responses)));
        REQUIRE(pool.submit(request(2, "127.0.0.1", pool_limits, responses)));
        REQUIRE(pool.submit(request(3, "127.0.0.1", pool_limits, responses)));
        REQUIRE(pool.submit(request(4, "127.0.0.1", pool_limits, responses)));

        REQUIRE(raw_factory->wait_count(2));
        responses.wait_for(2);
        CHECK(responses.has_status(3, 503));
        CHECK(responses.has_status(4, 503));
        REQUIRE(wait_until([&]() {
            return raw_factory->find_active(1) != nullptr;
        }));
        REQUIRE(wait_until([&]() {
            return raw_factory->find_active(2) != nullptr;
        }));

        REQUIRE(raw_factory->state(0)->complete());
        REQUIRE(raw_factory->state(1)->complete());
        responses.wait_for(4);
        CHECK(responses.has_status(1, 200));
        CHECK(responses.has_status(2, 200));
        CHECK(pool.stats().backend_starts == 2);
        pool.stop();
    });
}

SCENARIO("mem0wrap backend pool rejects busy requests when endpoint limit is reached")
{
    run_unit_test([]() {
        auto factory = std::make_unique<FakeBackendFactory>();
        auto* raw_factory = factory.get();
        BackendPool pool("endpoint-limit-test", std::move(factory));
        ResponseCollector responses;
        auto pool_limits = limits(1, 2);

        REQUIRE(pool.start());
        REQUIRE(pool.submit(request(1, "127.0.0.2", pool_limits, responses)));
        REQUIRE(pool.submit(request(2, "127.0.0.2", pool_limits, responses)));

        REQUIRE(raw_factory->wait_count(1));
        responses.wait_for(1);
        CHECK(responses.has_status(2, 503));

        REQUIRE(raw_factory->state(0)->complete());
        responses.wait_for(2);
        CHECK(responses.has_status(1, 200));
        pool.stop();
    });
}

SCENARIO("mem0wrap backend pool reuses same-endpoint idle backend")
{
    run_unit_test([]() {
        auto factory = std::make_unique<FakeBackendFactory>();
        auto* raw_factory = factory.get();
        BackendPool pool("reuse-test", std::move(factory));
        ResponseCollector responses;
        auto pool_limits = limits(1, 1);

        REQUIRE(pool.start());
        REQUIRE(pool.submit(request(1, "127.0.0.3", pool_limits, responses)));
        REQUIRE(raw_factory->wait_count(1));
        REQUIRE(wait_until([&]() {
            return raw_factory->find_active(1) != nullptr;
        }));
        REQUIRE(raw_factory->state(0)->complete());
        responses.wait_for(1);
        REQUIRE(wait_until([&]() {
            return pool.stats().idle_backends == 1;
        }));

        REQUIRE(pool.submit(request(2, "127.0.0.3", pool_limits, responses)));
        REQUIRE(wait_until([&]() {
            return raw_factory->find_active(2) == raw_factory->state(0);
        }));
        REQUIRE(raw_factory->state(0)->complete());
        responses.wait_for(2);
        CHECK(responses.has_status(1, 200));
        CHECK(responses.has_status(2, 200));
        CHECK(raw_factory->state_count() == 1);
        CHECK(pool.stats().backend_starts == 1);
        pool.stop();
    });
}

SCENARIO("mem0wrap backend pool completes requests by slot id")
{
    run_unit_test([]() {
        auto factory = std::make_unique<FakeBackendFactory>();
        auto* raw_factory = factory.get();
        BackendPool pool("slot-id-test", std::move(factory));
        ResponseCollector responses;
        auto pool_limits = limits(2, 2);

        REQUIRE(pool.start());
        REQUIRE(pool.submit(request(1, "127.0.0.4", pool_limits, responses)));
        REQUIRE(pool.submit(request(2, "127.0.0.4", pool_limits, responses)));
        REQUIRE(raw_factory->wait_count(2));
        REQUIRE(wait_until([&]() {
            return raw_factory->find_active(1) != nullptr && raw_factory->find_active(2) != nullptr;
        }));

        REQUIRE(raw_factory->state(1)->complete());
        responses.wait_for(1);
        CHECK(responses.has_status(2, 200));
        REQUIRE(wait_until([&]() {
            return pool.stats().active_requests == 1;
        }));

        REQUIRE(raw_factory->state(0)->complete());
        responses.wait_for(2);
        CHECK(responses.has_status(1, 200));
        CHECK(pool.stats().backend_starts == 2);
        pool.stop();
    });
}

SCENARIO("mem0wrap backend pool keeps indexes consistent after idle timeout cleanup")
{
    run_unit_test([]() {
        auto factory = std::make_unique<FakeBackendFactory>();
        auto* raw_factory = factory.get();
        BackendPool pool("idle-cleanup-test", std::move(factory));
        ResponseCollector responses;
        auto pool_limits = limits(1, 1, 0s);

        REQUIRE(pool.start());
        REQUIRE(pool.submit(request(1, "127.0.0.5", pool_limits, responses)));
        REQUIRE(raw_factory->wait_count(1));
        REQUIRE(wait_until([&]() {
            return raw_factory->find_active(1) != nullptr;
        }));
        REQUIRE(raw_factory->state(0)->complete());
        responses.wait_for(1);
        REQUIRE(wait_until([&]() {
            auto stats = pool.stats();
            return stats.total_backends == 0 && stats.idle_backends == 0 && stats.backend_recycles == 1;
        }));

        REQUIRE(pool.submit(request(2, "127.0.0.5", pool_limits, responses)));
        REQUIRE(raw_factory->wait_count(2));
        REQUIRE(wait_until([&]() {
            return raw_factory->find_active(2) != nullptr;
        }));
        REQUIRE(raw_factory->state(1)->complete());
        responses.wait_for(2);
        CHECK(responses.has_status(2, 200));
        pool.stop();
    });
}

SCENARIO("mem0wrap backend pool evicts oldest other endpoint idle backend at total limit")
{
    run_unit_test([]() {
        auto factory = std::make_unique<FakeBackendFactory>();
        auto* raw_factory = factory.get();
        BackendPool pool("evict-test", std::move(factory));
        ResponseCollector responses;
        auto pool_limits = limits(2, 2);

        REQUIRE(pool.start());
        REQUIRE(pool.submit(request(1, "127.0.0.6", pool_limits, responses)));
        REQUIRE(raw_factory->wait_count(1));
        REQUIRE(wait_until([&]() {
            return raw_factory->find_active(1) != nullptr;
        }));
        REQUIRE(raw_factory->state(0)->complete());
        responses.wait_for(1);
        REQUIRE(wait_until([&]() {
            return pool.stats().idle_backends == 1;
        }));
        std::this_thread::sleep_for(20ms);

        REQUIRE(pool.submit(request(2, "127.0.0.7", pool_limits, responses)));
        REQUIRE(raw_factory->wait_count(2));
        REQUIRE(wait_until([&]() {
            return raw_factory->find_active(2) != nullptr;
        }));
        REQUIRE(raw_factory->state(1)->complete());
        responses.wait_for(2);
        REQUIRE(wait_until([&]() {
            return pool.stats().idle_backends == 2;
        }));

        REQUIRE(pool.submit(request(3, "127.0.0.8", pool_limits, responses)));
        REQUIRE(raw_factory->wait_count(3));
        REQUIRE(wait_until([&]() {
            return raw_factory->find_active(3) != nullptr;
        }));
        CHECK_FALSE(raw_factory->state(0)->is_alive());
        CHECK(raw_factory->state(1)->is_alive());
        REQUIRE(raw_factory->state(2)->complete());
        responses.wait_for(3);
        CHECK(pool.stats().backend_recycles == 1);
        CHECK(pool.stats().total_backends == 2);
        pool.stop();
    });
}

SCENARIO("mem0wrap backend pool cancels active request handles")
{
    run_unit_test([]() {
        auto factory = std::make_unique<FakeBackendFactory>();
        auto* raw_factory = factory.get();
        BackendPool pool("cancel-test", std::move(factory));
        ResponseCollector responses;
        auto pool_limits = limits(1, 1, 300s, 120s);

        REQUIRE(pool.start());
        std::shared_ptr<BackendPoolRequestHandle> handle;
        REQUIRE(pool.submit(request(1, "127.0.0.11", pool_limits, responses), &handle));
        REQUIRE(raw_factory->wait_count(1));
        REQUIRE(wait_until([&]() {
            return raw_factory->find_active(1) != nullptr;
        }));

        REQUIRE(handle);
        handle->cancel("test cancel");
        responses.wait_for(1);
        CHECK(responses.has_status(1, 503));
        REQUIRE(wait_until([&]() {
            auto state = raw_factory->state(0);
            return state && !state->is_alive();
        }));
        CHECK(raw_factory->state(0)->cancellation_count() == 1);
        CHECK(pool.stats().backend_cancellations == 1);
        pool.stop();
    });
}

SCENARIO("mem0wrap backend pool removes unhealthy idle workers before reuse")
{
    run_unit_test([]() {
        auto factory = std::make_unique<FakeBackendFactory>();
        auto* raw_factory = factory.get();
        BackendPool pool("health-test", std::move(factory));
        ResponseCollector responses;
        auto pool_limits = limits(1, 1, 300s, 120s);

        REQUIRE(pool.start());
        REQUIRE(pool.submit(request(1, "127.0.0.12", pool_limits, responses)));
        REQUIRE(raw_factory->wait_count(1));
        REQUIRE(wait_until([&]() {
            return raw_factory->find_active(1) != nullptr;
        }));
        REQUIRE(raw_factory->state(0)->complete());
        responses.wait_for(1);
        REQUIRE(wait_until([&]() {
            return pool.stats().idle_backends == 1;
        }));

        raw_factory->state(0)->mark_unhealthy();
        REQUIRE(pool.submit(request(2, "127.0.0.12", pool_limits, responses)));
        REQUIRE(raw_factory->wait_count(2));
        REQUIRE(wait_until([&]() {
            return raw_factory->find_active(2) == raw_factory->state(1);
        }));
        REQUIRE(raw_factory->state(1)->complete());
        responses.wait_for(2);
        CHECK(responses.has_status(2, 200));
        CHECK(pool.stats().backend_health_failures == 1);
        CHECK(pool.stats().backend_starts == 2);
        pool.stop();
    });
}

SCENARIO("mem0wrap backend pool times out active requests")
{
    run_unit_test([]() {
        auto factory = std::make_unique<FakeBackendFactory>();
        auto* raw_factory = factory.get();
        BackendPool pool("request-timeout-test", std::move(factory));
        ResponseCollector responses;
        auto pool_limits = limits(1, 1, 300s, 1s);

        REQUIRE(pool.start());
        REQUIRE(pool.submit(request(1, "127.0.0.10", pool_limits, responses)));
        REQUIRE(raw_factory->wait_count(1));
        REQUIRE(wait_until([&]() {
            return raw_factory->find_active(1) != nullptr;
        }));

        responses.wait_for(1);
        CHECK(responses.has_status(1, 504));
        REQUIRE(wait_until([&]() {
            auto state = raw_factory->state(0);
            return state && !state->is_alive();
        }));

        REQUIRE(pool.submit(request(2, "127.0.0.10", pool_limits, responses)));
        REQUIRE(raw_factory->wait_count(2));
        REQUIRE(wait_until([&]() {
            return raw_factory->find_active(2) != nullptr;
        }));
        REQUIRE(raw_factory->state(1)->complete());
        responses.wait_for(2);
        CHECK(responses.has_status(2, 200));
        CHECK(pool.stats().backend_starts == 2);
        pool.stop();
    });
}

SCENARIO("mem0wrap backend pool replaces failed backend for later work")
{
    run_unit_test([]() {
        auto factory = std::make_unique<FakeBackendFactory>();
        auto* raw_factory = factory.get();
        BackendPool pool("failure-test", std::move(factory));
        ResponseCollector responses;
        auto pool_limits = limits(1, 1);

        REQUIRE(pool.start());
        REQUIRE(pool.submit(request(1, "127.0.0.9", pool_limits, responses)));
        REQUIRE(raw_factory->wait_count(1));
        REQUIRE(wait_until([&]() {
            return raw_factory->find_active(1) != nullptr;
        }));

        REQUIRE(raw_factory->state(0)->complete(503, true));
        responses.wait_for(1);
        CHECK(responses.has_status(1, 503));

        REQUIRE(pool.submit(request(2, "127.0.0.9", pool_limits, responses)));
        REQUIRE(raw_factory->wait_count(2));
        REQUIRE(wait_until([&]() {
            return raw_factory->find_active(2) != nullptr;
        }));

        REQUIRE(raw_factory->state(1)->complete());
        responses.wait_for(2);
        CHECK(responses.has_status(2, 200));
        CHECK(pool.stats().backend_failures == 1);
        CHECK(pool.stats().backend_starts == 2);
        pool.stop();
    });
}
