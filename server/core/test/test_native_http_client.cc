#include <native_http/native_http_client.hh>

#include <maxbase/log.hh>
#include <maxbase/maxbase.hh>
#include <maxbase/worker.hh>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <atomic>
#include <chrono>
#include <cstring>
#include <cstdlib>
#include <functional>
#include <iostream>
#include <map>
#include <optional>
#include <string>
#include <thread>
#include <vector>

using namespace std::chrono_literals;

namespace
{
namespace nh = maxscale::native_http;

class TestServer
{
public:
    using Handler = std::function<void(int)>;

    explicit TestServer(Handler handler)
        : m_handler(std::move(handler))
    {
    }

    ~TestServer()
    {
        stop();
    }

    bool start()
    {
        m_fd = ::socket(AF_INET, SOCK_STREAM, 0);
        if (m_fd == -1)
        {
            m_last_error = std::string("socket failed: ") + std::strerror(errno);
            return false;
        }

        int one = 1;
        setsockopt(m_fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));

        sockaddr_in addr {};
        addr.sin_family = AF_INET;
        addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        addr.sin_port = 0;

        if (bind(m_fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0
            || listen(m_fd, 1) != 0)
        {
            m_last_error = std::string("bind/listen failed: ") + std::strerror(errno);
            stop();
            return false;
        }

        socklen_t len = sizeof(addr);
        if (getsockname(m_fd, reinterpret_cast<sockaddr*>(&addr), &len) != 0)
        {
            m_last_error = std::string("getsockname failed: ") + std::strerror(errno);
            stop();
            return false;
        }

        m_port = ntohs(addr.sin_port);
        m_thread = std::thread([this]() {
            run();
        });
        return true;
    }

    void stop()
    {
        if (m_fd != -1)
        {
            shutdown(m_fd, SHUT_RDWR);
            close(m_fd);
            m_fd = -1;
        }

        if (m_thread.joinable())
        {
            m_thread.join();
        }
    }

    uint16_t port() const
    {
        return m_port;
    }

    bool accepted() const
    {
        return m_accepted.load(std::memory_order_relaxed);
    }

    const std::string& last_error() const
    {
        return m_last_error;
    }

private:
    void run()
    {
        sockaddr_in client_addr {};
        socklen_t len = sizeof(client_addr);
        int client = accept(m_fd, reinterpret_cast<sockaddr*>(&client_addr), &len);
        if (client == -1)
        {
            return;
        }

        m_accepted.store(true, std::memory_order_relaxed);
        m_handler(client);
        shutdown(client, SHUT_RDWR);
        close(client);
    }

    Handler           m_handler;
    int               m_fd {-1};
    uint16_t          m_port {0};
    std::atomic<bool> m_accepted {false};
    std::thread       m_thread;
    std::string       m_last_error;
};

class EnvGuard
{
public:
    explicit EnvGuard(std::initializer_list<const char*> names)
    {
        m_values.reserve(names.size());

        for (auto* name : names)
        {
            const char* value = std::getenv(name);
            m_values.push_back({name, value ? std::optional<std::string>(value) : std::nullopt});
        }
    }

    ~EnvGuard()
    {
        for (const auto& [name, value] : m_values)
        {
            if (value)
            {
                setenv(name.c_str(), value->c_str(), 1);
            }
            else
            {
                unsetenv(name.c_str());
            }
        }
    }

private:
    std::vector<std::pair<std::string, std::optional<std::string>>> m_values;
};

std::string make_url(uint16_t port)
{
    return "http://127.0.0.1:" + std::to_string(port) + "/test";
}

std::string ok_response()
{
    return "HTTP/1.1 200 OK\r\n"
           "Content-Type: application/json\r\n"
           "Content-Length: 11\r\n"
           "Connection: close\r\n"
           "\r\n"
           "{\"ok\":true}";
}

std::string make_response(int code,
                          std::string reason,
                          std::string body,
                          std::map<std::string, std::string> headers = {})
{
    if (headers.find("Content-Length") == headers.end())
    {
        headers["Content-Length"] = std::to_string(body.size());
    }

    if (headers.find("Connection") == headers.end())
    {
        headers["Connection"] = "close";
    }

    std::string response = "HTTP/1.1 " + std::to_string(code) + " " + std::move(reason) + "\r\n";
    for (const auto& [key, value] : headers)
    {
        response += key + ": " + value + "\r\n";
    }

    response += "\r\n";
    response += body;
    return response;
}

std::string read_request(int client)
{
    char buffer[2048];
    auto bytes = recv(client, buffer, sizeof(buffer), 0);
    return bytes > 0 ? std::string(buffer, buffer + bytes) : std::string();
}

bool wait_until(std::function<bool()> predicate, std::chrono::milliseconds timeout)
{
    auto deadline = std::chrono::steady_clock::now() + timeout;
    while (std::chrono::steady_clock::now() < deadline)
    {
        if (predicate())
        {
            return true;
        }
        std::this_thread::sleep_for(10ms);
    }

    return predicate();
}

bool run_request(nh::Request request,
                 std::optional<nh::Completion>* completion_out,
                 std::string* error_out)
{
    if (!nh::init())
    {
        if (error_out)
        {
            *error_out = "native_http init failed";
        }
        return false;
    }

    mxb::Worker worker;
    std::shared_ptr<nh::Client> client;
    std::optional<nh::Completion> completion;
    std::string error;

    worker.execute([&]() {
        client = nh::Client::create(&worker,
                                    std::move(request),
                                    [&](nh::Completion result) {
                                        completion = std::move(result);
                                        worker.shutdown();
                                    },
                                    &error);
        if (!client || !client->start(&error))
        {
            worker.shutdown();
        }
    }, mxb::Worker::EXECUTE_QUEUED);

    worker.run();
    client.reset();
    nh::finish();

    if (completion_out)
    {
        *completion_out = std::move(completion);
    }

    if (error_out)
    {
        *error_out = std::move(error);
    }

    return error.empty();
}

bool test_success(std::string* failure_out)
{
    TestServer server([](int client) {
        read_request(client);
        auto response = ok_response();
        send(client, response.data(), response.size(), 0);
    });

    if (!server.start())
    {
        if (failure_out)
        {
            *failure_out = server.last_error();
        }
        return false;
    }

    std::optional<nh::Completion> completion;
    std::string error;

    nh::Request request;
    request.url = make_url(server.port());
    request.body = R"({"hello":"world"})";
    request.config.headers["Content-Type"] = "application/json";

    run_request(std::move(request), &completion, &error);
    server.stop();

    if (!error.empty() || !completion || !std::holds_alternative<nh::Response>(*completion))
    {
        if (failure_out)
        {
            *failure_out = !error.empty() ? error : "completion missing or not a response";
            if (completion && std::holds_alternative<nh::Error>(*completion))
            {
                const auto& transport_error = std::get<nh::Error>(*completion);
                *failure_out += " (transport error " + std::to_string(transport_error.code)
                                + ": " + transport_error.message + ")";
            }
        }
        return false;
    }

    const auto& response = std::get<nh::Response>(*completion);
    auto ok = response.code == 200
              && response.body == R"({"ok":true})"
              && response.content_type.find("application/json") != std::string::npos;

    if (!ok && failure_out)
    {
        *failure_out = "unexpected response: code=" + std::to_string(response.code)
                       + " body='" + response.body + "'"
                       + " content_type='" + response.content_type + "'";
    }

    return ok;
}

bool test_timeout(std::string* failure_out)
{
    TestServer server([](int client) {
        read_request(client);
        std::this_thread::sleep_for(1500ms);
    });

    if (!server.start())
    {
        if (failure_out)
        {
            *failure_out = server.last_error();
        }
        return false;
    }

    std::optional<nh::Completion> completion;
    std::string error;

    nh::Request request;
    request.url = make_url(server.port());
    request.body = R"({"hello":"world"})";
    request.config.headers["Content-Type"] = "application/json";
    request.config.timeout = 1s;

    run_request(std::move(request), &completion, &error);
    server.stop();

    if (!error.empty() || !completion || !std::holds_alternative<nh::Error>(*completion))
    {
        if (failure_out)
        {
            *failure_out = !error.empty() ? error : "completion missing or not an error";
        }
        return false;
    }

    const auto& transport_error = std::get<nh::Error>(*completion);
    auto ok = transport_error.code == CURLE_OPERATION_TIMEDOUT;
    if (!ok && failure_out)
    {
        *failure_out = "unexpected timeout result: code=" + std::to_string(transport_error.code)
                       + " message='" + transport_error.message + "'";
    }
    return ok;
}

bool test_cross_thread_cancel(std::string* failure_out)
{
    TestServer server([](int client) {
        char buffer[1024];
        recv(client, buffer, sizeof(buffer), 0);
        std::this_thread::sleep_for(300ms);
        auto response = ok_response();
        send(client, response.data(), response.size(), 0);
    });

    if (!server.start())
    {
        if (failure_out)
        {
            *failure_out = server.last_error();
        }
        return false;
    }

    if (!nh::init())
    {
        if (failure_out)
        {
            *failure_out = "native_http init failed";
        }
        return false;
    }

    mxb::Worker worker;
    std::shared_ptr<nh::Client> client;
    std::atomic<int> callback_count {0};
    std::string error;

    worker.start("native_http_test_worker");
    worker.call([&]() {
        nh::Request request;
        request.url = make_url(server.port());
        request.body = R"({"hello":"world"})";
        request.config.headers["Content-Type"] = "application/json";

        client = nh::Client::create(&worker,
                                    std::move(request),
                                    [&](nh::Completion) {
                                                      ++callback_count;
                                    },
                                    &error);
        if (client)
        {
            client->start(&error);
        }
    });

    if (!client || !wait_until([&]() {
        return server.accepted();
    }, 1s))
    {
        worker.call([&]() {
            worker.shutdown();
        });
        worker.join();
        client.reset();
        nh::finish();
        server.stop();
        if (failure_out)
        {
            *failure_out = "client start failed or server never accepted the connection";
        }
        return false;
    }

    client->cancel();
    std::this_thread::sleep_for(500ms);

    worker.call([&]() {
        client.reset();
        worker.shutdown();
    });
    worker.join();
    nh::finish();
    server.stop();

    auto ok = error.empty() && callback_count.load(std::memory_order_relaxed) == 0;
    if (!ok && failure_out)
    {
        *failure_out = "error='" + error + "' callback_count="
                       + std::to_string(callback_count.load(std::memory_order_relaxed));
    }
    return ok;
}

bool test_cross_thread_cancel_and_release(std::string* failure_out)
{
    TestServer server([](int client) {
        char buffer[1024];
        recv(client, buffer, sizeof(buffer), 0);
        std::this_thread::sleep_for(300ms);
        auto response = ok_response();
        send(client, response.data(), response.size(), 0);
    });

    if (!server.start())
    {
        if (failure_out)
        {
            *failure_out = server.last_error();
        }
        return false;
    }

    if (!nh::init())
    {
        if (failure_out)
        {
            *failure_out = "native_http init failed";
        }
        return false;
    }

    mxb::Worker worker;
    std::shared_ptr<nh::Client> client;
    std::atomic<int> callback_count {0};
    std::string error;

    worker.start("native_http_release_worker");
    worker.call([&]() {
        nh::Request request;
        request.url = make_url(server.port());
        request.body = R"({"hello":"world"})";
        request.config.headers["Content-Type"] = "application/json";

        client = nh::Client::create(&worker,
                                    std::move(request),
                                    [&](nh::Completion) {
                                                      ++callback_count;
                                    },
                                    &error);
        if (client)
        {
            client->start(&error);
        }
    });

    if (!client || !wait_until([&]() {
        return server.accepted();
    }, 1s))
    {
        worker.call([&]() {
            worker.shutdown();
        });
        worker.join();
        client.reset();
        nh::finish();
        server.stop();
        if (failure_out)
        {
            *failure_out = "client start failed or server never accepted the connection";
        }
        return false;
    }

    client->cancel();
    client.reset();
    std::this_thread::sleep_for(500ms);

    worker.call([&]() {
        worker.shutdown();
    });
    worker.join();
    nh::finish();
    server.stop();

    auto ok = error.empty() && callback_count.load(std::memory_order_relaxed) == 0;
    if (!ok && failure_out)
    {
        *failure_out = "error='" + error + "' callback_count="
                       + std::to_string(callback_count.load(std::memory_order_relaxed));
    }
    return ok;
}

bool test_callback_can_release_client(std::string* failure_out)
{
    TestServer server([](int client) {
        read_request(client);
        auto response = ok_response();
        send(client, response.data(), response.size(), 0);
    });

    if (!server.start())
    {
        if (failure_out)
        {
            *failure_out = server.last_error();
        }
        return false;
    }

    if (!nh::init())
    {
        if (failure_out)
        {
            *failure_out = "native_http init failed";
        }
        return false;
    }

    mxb::Worker worker;
    std::shared_ptr<nh::Client> client;
    std::atomic<int> callback_count {0};
    std::string error;

    worker.execute([&]() {
        nh::Request request;
        request.url = make_url(server.port());
        request.body = R"({"hello":"world"})";
        request.config.headers["Content-Type"] = "application/json";

        client = nh::Client::create(&worker,
                                    std::move(request),
                                    [&](nh::Completion) {
                                                      ++callback_count;
                                                      client.reset();
                                                      worker.shutdown();
                                    },
                                    &error);
        if (!client || !client->start(&error))
        {
            worker.shutdown();
        }
    }, mxb::Worker::EXECUTE_QUEUED);

    worker.run();
    nh::finish();
    server.stop();

    auto ok = error.empty() && callback_count.load(std::memory_order_relaxed) == 1 && !client;
    if (!ok && failure_out)
    {
        *failure_out = "error='" + error + "' callback_count="
                       + std::to_string(callback_count.load(std::memory_order_relaxed))
                       + " client_alive=" + std::to_string(bool(client));
    }
    return ok;
}

bool test_empty_body_post(std::string* failure_out)
{
    std::string request_text;
    TestServer server([&](int client) {
        request_text = read_request(client);
        auto response = make_response(204, "No Content", "", {{"Content-Type", "application/json"}});
        send(client, response.data(), response.size(), 0);
    });

    if (!server.start())
    {
        if (failure_out)
        {
            *failure_out = server.last_error();
        }
        return false;
    }

    std::optional<nh::Completion> completion;
    std::string error;

    nh::Request request;
    request.url = make_url(server.port());
    request.body = "";
    request.config.headers["Content-Type"] = "application/json";

    run_request(std::move(request), &completion, &error);
    server.stop();

    if (!error.empty() || !completion || !std::holds_alternative<nh::Response>(*completion))
    {
        if (failure_out)
        {
            *failure_out = !error.empty() ? error : "completion missing or not a response";
        }
        return false;
    }

    const auto& response = std::get<nh::Response>(*completion);
    auto ok = response.code == 204
              && response.body.empty()
              && request_text.find("Content-Length: 0") != std::string::npos;

    if (!ok && failure_out)
    {
        *failure_out = "unexpected empty-body result: code=" + std::to_string(response.code)
                       + " body='" + response.body + "' request='" + request_text + "'";
    }

    return ok;
}

bool test_non_200_response(std::string* failure_out)
{
    TestServer server([](int client) {
        read_request(client);
        auto response = make_response(503, "Service Unavailable", R"({"error":"retry"})",
                                      {{"Content-Type", "application/json"}});
        send(client, response.data(), response.size(), 0);
    });

    if (!server.start())
    {
        if (failure_out)
        {
            *failure_out = server.last_error();
        }
        return false;
    }

    std::optional<nh::Completion> completion;
    std::string error;

    nh::Request request;
    request.url = make_url(server.port());
    request.body = R"({"hello":"world"})";
    request.config.headers["Content-Type"] = "application/json";

    run_request(std::move(request), &completion, &error);
    server.stop();

    if (!error.empty() || !completion || !std::holds_alternative<nh::Response>(*completion))
    {
        if (failure_out)
        {
            *failure_out = !error.empty() ? error : "completion missing or not a response";
        }
        return false;
    }

    const auto& response = std::get<nh::Response>(*completion);
    auto ok = response.code == 503
              && response.body == R"({"error":"retry"})"
              && response.content_type == "application/json";

    if (!ok && failure_out)
    {
        *failure_out = "unexpected non-200 response: code=" + std::to_string(response.code)
                       + " body='" + response.body + "' content_type='" + response.content_type + "'";
    }

    return ok;
}

bool test_response_headers(std::string* failure_out)
{
    TestServer server([](int client) {
        read_request(client);
        auto response = make_response(201, "Created", R"({"ok":true})",
                                      {{"Content-Type", "application/json; charset=utf-8"},
                                       {"Date", "Mon, 01 Jan 2024 00:00:00 GMT"},
                                       {"X-Request-Id", "abc-123"}});
        send(client, response.data(), response.size(), 0);
    });

    if (!server.start())
    {
        if (failure_out)
        {
            *failure_out = server.last_error();
        }
        return false;
    }

    std::optional<nh::Completion> completion;
    std::string error;

    nh::Request request;
    request.url = make_url(server.port());
    request.body = R"({"hello":"world"})";
    request.config.headers["Content-Type"] = "application/json";

    run_request(std::move(request), &completion, &error);
    server.stop();

    if (!error.empty() || !completion || !std::holds_alternative<nh::Response>(*completion))
    {
        if (failure_out)
        {
            *failure_out = !error.empty() ? error : "completion missing or not a response";
        }
        return false;
    }

    const auto& response = std::get<nh::Response>(*completion);
    auto date = response.headers.find("date");
    auto request_id = response.headers.find("x-request-id");
    auto content_type = response.headers.find("content-type");
    auto ok = response.code == 201
              && response.content_type == "application/json"
              && date != response.headers.end()
              && date->second == "Mon, 01 Jan 2024 00:00:00 GMT"
              && request_id != response.headers.end()
              && request_id->second == "abc-123"
              && content_type != response.headers.end()
              && content_type->second == "application/json; charset=utf-8";

    if (!ok && failure_out)
    {
        *failure_out = "unexpected headers result: code=" + std::to_string(response.code)
                       + " content_type='" + response.content_type + "'"
                       + " headers=" + std::to_string(response.headers.size());
    }

    return ok;
}

bool test_loopback_bypasses_proxy(std::string* failure_out)
{
    EnvGuard env {"http_proxy", "HTTP_PROXY", "https_proxy", "HTTPS_PROXY", "no_proxy", "NO_PROXY"};
    setenv("http_proxy", "http://127.0.0.1:9", 1);
    setenv("HTTP_PROXY", "http://127.0.0.1:9", 1);
    setenv("https_proxy", "http://127.0.0.1:9", 1);
    setenv("HTTPS_PROXY", "http://127.0.0.1:9", 1);
    unsetenv("no_proxy");
    unsetenv("NO_PROXY");

    TestServer server([](int client) {
        read_request(client);
        auto response = ok_response();
        send(client, response.data(), response.size(), 0);
    });

    if (!server.start())
    {
        if (failure_out)
        {
            *failure_out = server.last_error();
        }
        return false;
    }

    std::optional<nh::Completion> completion;
    std::string error;

    nh::Request request;
    request.url = make_url(server.port());
    request.body = R"({"hello":"world"})";
    request.config.headers["Content-Type"] = "application/json";

    run_request(std::move(request), &completion, &error);
    server.stop();

    if (!error.empty() || !completion || !std::holds_alternative<nh::Response>(*completion))
    {
        if (failure_out)
        {
            *failure_out = !error.empty() ? error : "completion missing or not a response";
            if (completion && std::holds_alternative<nh::Error>(*completion))
            {
                const auto& transport_error = std::get<nh::Error>(*completion);
                *failure_out += " (transport error " + std::to_string(transport_error.code)
                                + ": " + transport_error.message + ")";
            }
        }
        return false;
    }

    return true;
}
}

int main()
{
    mxb::MaxBase mxb(MXB_LOG_TARGET_STDOUT);
    setenv("NO_PROXY", "*", 1);
    setenv("no_proxy", "*", 1);
    std::string failure;

    if (!test_success(&failure))
    {
        std::cerr << "native_http success test failed: " << failure << std::endl;
        return 1;
    }

    failure.clear();
    if (!test_timeout(&failure))
    {
        std::cerr << "native_http timeout test failed: " << failure << std::endl;
        return 1;
    }

    failure.clear();
    if (!test_cross_thread_cancel(&failure))
    {
        std::cerr << "native_http cross-thread cancel test failed: " << failure << std::endl;
        return 1;
    }

    failure.clear();
    if (!test_cross_thread_cancel_and_release(&failure))
    {
        std::cerr << "native_http cross-thread cancel+release test failed: " << failure << std::endl;
        return 1;
    }

    failure.clear();
    if (!test_callback_can_release_client(&failure))
    {
        std::cerr << "native_http callback release test failed: " << failure << std::endl;
        return 1;
    }

    failure.clear();
    if (!test_empty_body_post(&failure))
    {
        std::cerr << "native_http empty-body post test failed: " << failure << std::endl;
        return 1;
    }

    failure.clear();
    if (!test_non_200_response(&failure))
    {
        std::cerr << "native_http non-200 response test failed: " << failure << std::endl;
        return 1;
    }

    failure.clear();
    if (!test_response_headers(&failure))
    {
        std::cerr << "native_http header capture test failed: " << failure << std::endl;
        return 1;
    }

    failure.clear();
    if (!test_loopback_bypasses_proxy(&failure))
    {
        std::cerr << "native_http loopback proxy bypass test failed: " << failure << std::endl;
        return 1;
    }

    return 0;
}
