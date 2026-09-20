#pragma once

#include <maxbase/worker.hh>

#include <chrono>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <variant>
#include <vector>

#include <curl/curl.h>

namespace maxscale::native_http
{
constexpr std::chrono::seconds DEFAULT_CONNECT_TIMEOUT {10};
constexpr std::chrono::seconds DEFAULT_TIMEOUT {10};

MXB_API bool init();
MXB_API void finish();

struct Config
{
    std::map<std::string, std::string> headers;
    std::chrono::seconds               connect_timeout {DEFAULT_CONNECT_TIMEOUT};
    std::chrono::seconds               timeout {DEFAULT_TIMEOUT};
};

struct Request
{
    std::string url;
    std::string body;
    Config      config;
};

struct Response
{
    long        code {0};
    std::string body;
    std::string content_type {"application/json"};
    std::map<std::string, std::string> headers;
};

struct Error
{
    long        code {0};
    std::string message;
};

using Completion = std::variant<Response, Error>;

class Client final : public std::enable_shared_from_this<Client>
{
public:
    using Callback = std::function<void(Completion)>;

    static std::shared_ptr<Client> create(mxb::Worker* worker,
                                          Request request,
                                          Callback callback,
                                          std::string* error_out = nullptr);

    ~Client();

    bool start(std::string* error_out = nullptr);
    void cancel();

    bool active() const
    {
        return m_active;
    }

private:
    class SocketWatcher;
    class TimeoutTimer;
    using WatcherMap = std::map<curl_socket_t, std::unique_ptr<SocketWatcher>>;

    Client(mxb::Worker* worker, Request request, Callback callback);

    bool setup(std::string* error_out);
    void cleanup_on_worker();
    void delete_later();
    void delete_later_on_worker();
    void on_timeout();
    void on_socket_event(curl_socket_t socket, uint32_t events);
    void on_socket_action(curl_socket_t socket, int action, uint32_t events);
    void on_socket_remove(curl_socket_t socket);
    void on_socket_add(curl_socket_t socket, int action);
    void on_completed();
    void on_error(long code, std::string message);
    void set_timeout(long timeout_ms);
    void finish(Completion completion);
    static size_t write_cb(char* ptr, size_t size, size_t nmemb, void* userdata);
    static size_t header_cb(char* ptr, size_t size, size_t nmemb, void* userdata);
    static int socket_cb(CURL* easy, curl_socket_t socket, int action, void* userdata, void* socket_data);
    static int timer_cb(CURLM* multi, long timeout_ms, void* userdata);

    struct CurlDeleter
    {
        void operator()(CURL* curl) const;
    };

    struct MultiDeleter
    {
        void operator()(CURLM* multi) const;
    };

    mxb::Worker*                       m_worker {nullptr};
    Request                            m_request;
    Callback                           m_callback;
    std::unique_ptr<CURL, CurlDeleter> m_easy;
    std::unique_ptr<CURLM, MultiDeleter> m_multi;
    std::unique_ptr<TimeoutTimer>      m_timer;
    WatcherMap                         m_watchers;
    std::vector<WatcherMap>            m_retired_watchers;
    std::vector<std::unique_ptr<TimeoutTimer>> m_retired_timers;
    Response                           m_response;
    std::shared_ptr<Client>            m_self;     // Keeps the client alive until deferred worker cleanup runs.
    bool                               m_active {false};
    bool                               m_finished {false};
    bool                               m_cleanup_started {false};
    long                               m_running_handles {0};
    struct curl_slist*                 m_headers {nullptr};
};
} // namespace maxscale::native_http
