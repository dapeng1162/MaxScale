#include "native_http_client.hh"

#include <maxbase/assert.hh>
#include <maxbase/format.hh>
#include <maxbase/host.hh>
#include <maxbase/log.hh>

#include <curl/curl.h>

#include <algorithm>
#include <cctype>
#include <cstring>
#include <mutex>
#include <string_view>
#include <utility>

namespace maxscale::native_http
{
namespace
{
std::mutex s_init_lock;
int        s_init_count {0};

std::string trim_copy(std::string_view input)
{
    while (!input.empty() && std::isspace(static_cast<unsigned char>(input.front())))
    {
        input.remove_prefix(1);
    }

    while (!input.empty() && std::isspace(static_cast<unsigned char>(input.back())))
    {
        input.remove_suffix(1);
    }

    return std::string(input);
}

std::string lower_case_copy(std::string_view input)
{
    std::string rval(input);
    std::transform(rval.begin(), rval.end(), rval.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return rval;
}

std::string join_header(std::string_view key, std::string_view value)
{
    return mxb::string_printf("%.*s: %.*s",
                              int(key.size()), key.data(),
                              int(value.size()), value.data());
}

std::optional<std::string_view> extract_url_host(std::string_view url)
{
    auto scheme = url.find("://");
    if (scheme == std::string_view::npos)
    {
        return std::nullopt;
    }

    auto authority_begin = scheme + 3;
    auto authority_end = url.find_first_of("/?#", authority_begin);
    auto authority = url.substr(authority_begin, authority_end - authority_begin);
    if (authority.empty())
    {
        return std::nullopt;
    }

    if (auto at = authority.rfind('@'); at != std::string_view::npos)
    {
        authority.remove_prefix(at + 1);
    }

    if (authority.empty())
    {
        return std::nullopt;
    }

    if (authority.front() == '[')
    {
        auto close = authority.find(']');
        if (close == std::string_view::npos)
        {
            return std::nullopt;
        }

        return authority.substr(1, close - 1);
    }

    if (auto colon = authority.rfind(':'); colon != std::string_view::npos)
    {
        return authority.substr(0, colon);
    }

    return authority;
}

bool is_loopback_host(std::string_view host)
{
    auto normalized = lower_case_copy(trim_copy(host));
    if (normalized == "localhost" || normalized == "localhost.localdomain")
    {
        return true;
    }

    if (mxb::Host::is_valid_ipv4(normalized))
    {
        return normalized.rfind("127.", 0) == 0;
    }

    if (mxb::Host::is_valid_ipv6(normalized))
    {
        return normalized == "::1" || normalized == "0:0:0:0:0:0:0:1";
    }

    return false;
}

bool should_bypass_proxy(std::string_view url)
{
    auto host = extract_url_host(url);
    return host && is_loopback_host(*host);
}

std::string make_error_message(CURLcode code)
{
    return curl_easy_strerror(code);
}

uint32_t poll_events_from_action(int action)
{
    switch (action)
    {
    case CURL_POLL_IN:
        return EPOLLIN | EPOLLET;

    case CURL_POLL_OUT:
        return EPOLLOUT | EPOLLET;

    case CURL_POLL_INOUT:
        return EPOLLIN | EPOLLOUT | EPOLLET;

    default:
        return 0;
    }
}

int curl_select_from_events(uint32_t events)
{
    int action = 0;

    if (events & EPOLLIN)
    {
        action |= CURL_CSELECT_IN;
    }

    if (events & EPOLLOUT)
    {
        action |= CURL_CSELECT_OUT;
    }

    if (events & (EPOLLERR | EPOLLHUP | EPOLLRDHUP))
    {
        action |= CURL_CSELECT_ERR;
    }

    return action;
}

void update_content_type(Response* response, std::string_view header_value)
{
    auto normalized = trim_copy(header_value);
    auto semi = normalized.find(';');
    if (semi != std::string::npos)
    {
        normalized.erase(semi);
    }
    response->content_type = trim_copy(normalized);
}

void store_response_header(Response* response, std::string_view key, std::string_view value)
{
    auto header_key = lower_case_copy(trim_copy(key));
    auto header_value = trim_copy(value);

    if (!header_key.empty())
    {
        response->headers[header_key] = header_value;

        if (header_key == "content-type")
        {
            update_content_type(response, header_value);
        }
    }
}
}

bool init()
{
    std::lock_guard guard(s_init_lock);

    if (s_init_count == 0)
    {
        auto rc = curl_global_init(CURL_GLOBAL_ALL);
        if (rc != CURLE_OK)
        {
            MXB_ERROR("Failed to initialize native_http CURL support: %s", curl_easy_strerror(rc));
            return false;
        }
    }

    ++s_init_count;
    return true;
}

void finish()
{
    std::lock_guard guard(s_init_lock);
    mxb_assert(s_init_count > 0);

    if (--s_init_count == 0)
    {
        curl_global_cleanup();
    }
}

class Client::SocketWatcher final : public mxb::Pollable
{
public:
    SocketWatcher(Client* client, curl_socket_t socket)
        : mxb::Pollable()
        , m_client(client)
        , m_socket(socket)
    {
    }

    int poll_fd() const override
    {
        return m_socket;
    }

    uint32_t handle_poll_events(mxb::Worker* worker, uint32_t events, Context) override
    {
        (void)worker;
        if (!m_client->m_active)
        {
            return 0;
        }

        m_client->on_socket_event(m_socket, events);
        return (events & EPOLLIN ? mxb::poll_action::READ : 0)
            | (events & EPOLLOUT ? mxb::poll_action::WRITE : 0)
            | (events & (EPOLLERR | EPOLLHUP | EPOLLRDHUP) ? mxb::poll_action::ERROR : 0);
    }

    void set_events(uint32_t events)
    {
        m_events = events;
        if (auto* worker = polling_worker())
        {
            worker->modify_pollable(events, this);
        }
    }

    void register_on_worker(mxb::Worker* worker)
    {
        if (!polling_worker())
        {
            if (!worker->add_pollable(m_events, this))
            {
                MXB_ERROR("Failed to add native_http socket watcher to worker");
            }
        }
        else
        {
            worker->modify_pollable(m_events, this);
        }
    }

    void unregister_from_worker()
    {
        if (auto* worker = polling_worker())
        {
            if (!worker->remove_pollable(this))
            {
                MXB_ERROR("Failed to remove native_http socket watcher from worker");
            }
        }
    }

private:
    Client*        m_client {nullptr};
    curl_socket_t  m_socket {0};
    uint32_t       m_events {EPOLLIN};
};

class Client::TimeoutTimer final : public mxb::Worker::Timer
{
public:
    TimeoutTimer(mxb::Worker* worker, Client* client)
        : mxb::Worker::Timer(worker)
        , m_client(client)
    {
    }

private:
    void tick() override
    {
        m_client->on_timeout();
    }

    Client* m_client {nullptr};
};

void Client::CurlDeleter::operator()(CURL* curl) const
{
    if (curl)
    {
        curl_easy_cleanup(curl);
    }
}

void Client::MultiDeleter::operator()(CURLM* multi) const
{
    if (multi)
    {
        curl_multi_cleanup(multi);
    }
}

std::shared_ptr<Client> Client::create(mxb::Worker* worker, Request request, Callback callback, std::string* error_out)
{
    if (!worker)
    {
        if (error_out)
        {
            *error_out = "native_http client requires a worker";
        }
        return nullptr;
    }

    if (request.url.empty())
    {
        if (error_out)
        {
            *error_out = "native_http request url is missing";
        }
        return nullptr;
    }

    if (!callback)
    {
        if (error_out)
        {
            *error_out = "native_http completion callback is missing";
        }
        return nullptr;
    }

    return std::shared_ptr<Client>(new Client(worker, std::move(request), std::move(callback)),
                                   [](Client* client) {
                                       client->delete_later();
                                   });
}

Client::Client(mxb::Worker* worker, Request request, Callback callback)
    : m_worker(worker)
    , m_request(std::move(request))
    , m_callback(std::move(callback))
{
}

Client::~Client()
{
    cancel();
}

void Client::delete_later()
{
    if (m_worker && mxb::Worker::get_current() != m_worker)
    {
        if (m_worker->call([this]() {
                delete_later_on_worker();
            }))
        {
            return;
        }

        if (m_worker->event_loop_state() == mxb::Worker::EventLoop::RUNNING)
        {
            MXB_WARNING("Failed to marshal native_http client deletion to the owning worker, deleting inline");
        }
    }

    delete_later_on_worker();
}

void Client::delete_later_on_worker()
{
    if (m_worker && mxb::Worker::get_current() == m_worker)
    {
        m_worker->lcall([this]() {
            delete this;
        });
    }
    else
    {
        delete this;
    }
}

bool Client::setup(std::string* error_out)
{
    m_response = Response {};
    m_easy.reset(curl_easy_init());
    m_multi.reset(curl_multi_init());

    if (!m_easy || !m_multi)
    {
        if (error_out)
        {
            *error_out = "failed to initialize curl handles";
        }
        return false;
    }

    if (curl_multi_setopt(m_multi.get(), CURLMOPT_SOCKETFUNCTION, &Client::socket_cb) != CURLM_OK
        || curl_multi_setopt(m_multi.get(), CURLMOPT_SOCKETDATA, this) != CURLM_OK
        || curl_multi_setopt(m_multi.get(), CURLMOPT_TIMERFUNCTION, &Client::timer_cb) != CURLM_OK
        || curl_multi_setopt(m_multi.get(), CURLMOPT_TIMERDATA, this) != CURLM_OK)
    {
        if (error_out)
        {
            *error_out = "failed to configure native_http curl multi handle";
        }
        return false;
    }

    auto bypass_proxy = should_bypass_proxy(m_request.url);

    if (curl_easy_setopt(m_easy.get(), CURLOPT_URL, m_request.url.c_str()) != CURLE_OK
        || curl_easy_setopt(m_easy.get(), CURLOPT_POST, 1L) != CURLE_OK
        || curl_easy_setopt(m_easy.get(), CURLOPT_POSTFIELDS, m_request.body.c_str()) != CURLE_OK
        || curl_easy_setopt(m_easy.get(), CURLOPT_POSTFIELDSIZE_LARGE,
                            static_cast<curl_off_t>(m_request.body.size())) != CURLE_OK
        || curl_easy_setopt(m_easy.get(), CURLOPT_WRITEFUNCTION, &Client::write_cb) != CURLE_OK
        || curl_easy_setopt(m_easy.get(), CURLOPT_WRITEDATA, this) != CURLE_OK
        || curl_easy_setopt(m_easy.get(), CURLOPT_HEADERFUNCTION, &Client::header_cb) != CURLE_OK
        || curl_easy_setopt(m_easy.get(), CURLOPT_HEADERDATA, this) != CURLE_OK
        || curl_easy_setopt(m_easy.get(), CURLOPT_NOSIGNAL, 1L) != CURLE_OK
        || curl_easy_setopt(m_easy.get(), CURLOPT_CONNECTTIMEOUT_MS,
                            static_cast<long>(m_request.config.connect_timeout.count() * 1000)) != CURLE_OK
        || curl_easy_setopt(m_easy.get(), CURLOPT_TIMEOUT_MS,
                            static_cast<long>(m_request.config.timeout.count() * 1000)) != CURLE_OK
        // Local test providers are typically bound to loopback and should not
        // inherit unrelated proxy settings from the surrounding environment.
        || (bypass_proxy
            && curl_easy_setopt(m_easy.get(), CURLOPT_PROXY, "") != CURLE_OK)
        || (bypass_proxy
            && curl_easy_setopt(m_easy.get(), CURLOPT_NOPROXY, "*") != CURLE_OK))
    {
        if (error_out)
        {
            *error_out = "failed to configure native_http curl easy handle";
        }
        return false;
    }

    m_headers = nullptr;
    for (const auto& [key, value] : m_request.config.headers)
    {
        auto header = join_header(key, value);
        auto* next = curl_slist_append(m_headers, header.c_str());
        if (!next)
        {
            if (error_out)
            {
                *error_out = "failed to build native_http request headers";
            }
            return false;
        }
        m_headers = next;
    }

    if (m_headers && curl_easy_setopt(m_easy.get(), CURLOPT_HTTPHEADER, m_headers) != CURLE_OK)
    {
        if (error_out)
        {
            *error_out = "failed to attach native_http request headers";
        }
        return false;
    }

    if (curl_multi_add_handle(m_multi.get(), m_easy.get()) != CURLM_OK)
    {
        if (error_out)
        {
            *error_out = "failed to add native_http easy handle";
        }
        return false;
    }

    m_active = true;
    return true;
}

bool Client::start(std::string* error_out)
{
    if (m_active)
    {
        if (error_out)
        {
            *error_out = "native_http client is already active";
        }
        return false;
    }

    if (mxb::Worker::get_current() != m_worker)
    {
        if (error_out)
        {
            *error_out = "native_http client must be started from its worker";
        }
        return false;
    }

    if (!setup(error_out))
    {
        cleanup_on_worker();
        return false;
    }

    m_self = shared_from_this();
    on_timeout();
    return true;
}

void Client::cancel()
{
    if (!m_active && !m_easy && !m_multi)
    {
        return;
    }

    auto self = m_self ? m_self : weak_from_this().lock();

    if (m_worker && mxb::Worker::get_current() != m_worker)
    {
        if (self)
        {
            if (m_worker->call([self]() {
                    self->cleanup_on_worker();
                }))
            {
                return;
            }

            MXB_WARNING("Failed to marshal native_http cleanup to the owning worker, using best-effort cleanup");
        }
        else
        {
            MXB_WARNING("native_http cleanup lost client ownership before worker cleanup could be queued");
        }
    }

    cleanup_on_worker();
}

void Client::cleanup_on_worker()
{
    if (m_cleanup_started)
    {
        return;
    }

    if (m_worker && mxb::Worker::get_current() != m_worker)
    {
        MXB_WARNING("native_http cleanup is running outside the owning worker");
    }

    m_cleanup_started = true;

    if (m_timer)
    {
        m_timer->cancel();
        m_retired_timers.push_back(std::move(m_timer));
    }

    for (auto& [socket, watcher] : m_watchers)
    {
        if (watcher)
        {
            watcher->unregister_from_worker();
        }
    }
    if (!m_watchers.empty())
    {
        m_retired_watchers.push_back(std::move(m_watchers));
    }

    if (m_multi && m_easy)
    {
        curl_multi_remove_handle(m_multi.get(), m_easy.get());
    }

    if (m_headers)
    {
        curl_slist_free_all(m_headers);
        m_headers = nullptr;
    }

    m_easy.reset();
    m_multi.reset();
    m_running_handles = 0;
    m_active = false;
    m_cleanup_started = false;

    if ((!m_retired_watchers.empty() || !m_retired_timers.empty()) && m_worker)
    {
        if (auto self = m_self ? std::move(m_self) : weak_from_this().lock())
        {
            // Keep retired pollables alive through one extra worker loop. A
            // remove can race with already-queued epoll events that do not
            // surface until the next poll cycle.
            m_worker->lcall([self]() {
                self->m_worker->lcall([self]() {
                    self->m_retired_watchers.clear();
                    self->m_retired_timers.clear();
                });
            });
        }
        else
        {
            m_retired_watchers.clear();
            m_retired_timers.clear();
        }
    }
    else
    {
        m_self.reset();
    }
}

void Client::on_timeout()
{
    if (!m_active || !m_multi)
    {
        return;
    }

    int running = 0;
    auto rc = curl_multi_socket_action(m_multi.get(), CURL_SOCKET_TIMEOUT, 0, &running);
    if (rc != CURLM_OK)
    {
        on_error(static_cast<long>(rc), "curl_multi_socket_action timeout failed");
        return;
    }

    m_running_handles = running;
    on_completed();
}

void Client::on_socket_event(curl_socket_t socket, uint32_t events)
{
    if (!m_active || !m_multi)
    {
        return;
    }

    int running = 0;
    auto rc = curl_multi_socket_action(m_multi.get(), socket, curl_select_from_events(events), &running);
    if (rc != CURLM_OK)
    {
        on_error(static_cast<long>(rc), "curl_multi_socket_action failed");
        return;
    }

    m_running_handles = running;
    on_completed();
}

void Client::on_socket_action(curl_socket_t socket, int action, uint32_t events)
{
    if (!m_active || !m_multi)
    {
        return;
    }

    if (action == CURL_POLL_REMOVE)
    {
        on_socket_remove(socket);
        return;
    }

    on_socket_add(socket, action);

    int running = 0;
    auto rc = curl_multi_socket_action(m_multi.get(), socket, events, &running);
    if (rc != CURLM_OK)
    {
        on_error(static_cast<long>(rc), "curl_multi_socket_action failed");
        return;
    }

    m_running_handles = running;
    on_completed();
}

void Client::on_socket_remove(curl_socket_t socket)
{
    auto it = m_watchers.find(socket);
    if (it != m_watchers.end())
    {
        if (it->second)
        {
            it->second->unregister_from_worker();

            // Keep removed watchers alive until request cleanup. The current
            // epoll batch may still contain the raw Pollable* even after the
            // socket has been detached from the worker.
            WatcherMap retired;
            retired.emplace(socket, std::move(it->second));
            m_retired_watchers.push_back(std::move(retired));
        }
        m_watchers.erase(it);
    }

    if (m_multi)
    {
        curl_multi_assign(m_multi.get(), socket, nullptr);
    }
}

void Client::on_socket_add(curl_socket_t socket, int action)
{
    auto events = poll_events_from_action(action);
    if (!events)
    {
        return;
    }

    auto& watcher = m_watchers[socket];
    if (!watcher)
    {
        watcher = std::make_unique<SocketWatcher>(this, socket);
    }

    watcher->set_events(events);
    watcher->register_on_worker(m_worker);
    if (m_multi)
    {
        curl_multi_assign(m_multi.get(), socket, watcher.get());
    }
}

void Client::on_completed()
{
    if (!m_multi || !m_easy)
    {
        return;
    }

    int msgs_left = 0;
    while (auto* msg = curl_multi_info_read(m_multi.get(), &msgs_left))
    {
        if (msg->msg != CURLMSG_DONE)
        {
            continue;
        }

        if (msg->data.result != CURLE_OK)
        {
            on_error(static_cast<long>(msg->data.result), make_error_message(msg->data.result));
            return;
        }

        long code = 0;
        char* content_type = nullptr;
        if (curl_easy_getinfo(m_easy.get(), CURLINFO_RESPONSE_CODE, &code) != CURLE_OK)
        {
            on_error(-1, "failed to read response code");
            return;
        }

        curl_easy_getinfo(m_easy.get(), CURLINFO_CONTENT_TYPE, &content_type);
        if (content_type)
        {
            if (m_response.headers.find("content-type") == m_response.headers.end())
            {
                m_response.headers["content-type"] = content_type;
            }
            update_content_type(&m_response, content_type);
        }

        m_response.code = code;
        finish(std::move(m_response));
        return;
    }

    if (!m_active)
    {
        cleanup_on_worker();
    }
}

void Client::on_error(long code, std::string message)
{
    finish(Error {code, std::move(message)});
}

void Client::set_timeout(long timeout_ms)
{
    if (!m_timer)
    {
        m_timer = std::make_unique<TimeoutTimer>(m_worker, this);
    }

    if (timeout_ms < 0)
    {
        m_timer->cancel();
        return;
    }

    m_timer->start(timeout_ms == 0 ? 1 : static_cast<int32_t>(timeout_ms));
}

void Client::finish(Completion completion)
{
    if (!m_active || m_finished)
    {
        return;
    }

    m_finished = true;

    cleanup_on_worker();

    if (m_callback)
    {
        m_callback(std::move(completion));
    }

    m_finished = false;
}

size_t Client::write_cb(char* ptr, size_t size, size_t nmemb, void* userdata)
{
    auto* self = static_cast<Client*>(userdata);
    if (!self || !self->m_active)
    {
        return 0;
    }

    self->m_response.body.append(ptr, size * nmemb);
    return size * nmemb;
}

size_t Client::header_cb(char* ptr, size_t size, size_t nmemb, void* userdata)
{
    auto* self = static_cast<Client*>(userdata);
    if (!self || !self->m_active)
    {
        return 0;
    }

    std::string_view header(ptr, size * nmemb);
    if (header.size() >= 2 && header.substr(header.size() - 2) == "\r\n")
    {
        header.remove_suffix(2);
    }

    auto colon = header.find(':');
    if (colon != std::string_view::npos)
    {
        store_response_header(&self->m_response, header.substr(0, colon), header.substr(colon + 1));
    }

    return size * nmemb;
}

int Client::socket_cb(CURL*, curl_socket_t socket, int action, void* userdata, void* socket_data)
{
    auto* self = static_cast<Client*>(userdata);
    if (!self)
    {
        return 0;
    }

    if (action == CURL_POLL_REMOVE)
    {
        self->on_socket_remove(socket);
        return 0;
    }

    if (socket_data)
    {
        auto* watcher = static_cast<SocketWatcher*>(socket_data);
        watcher->set_events(poll_events_from_action(action));
        watcher->register_on_worker(self->m_worker);
    }
    else
    {
        self->on_socket_add(socket, action);
    }

    return 0;
}

int Client::timer_cb(CURLM*, long timeout_ms, void* userdata)
{
    auto* self = static_cast<Client*>(userdata);
    if (!self)
    {
        return 0;
    }

    self->set_timeout(timeout_ms);
    return 0;
}
} // namespace maxscale::native_http
