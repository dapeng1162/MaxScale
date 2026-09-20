#pragma once

#include <maxtest/pg_testconnections.hh>
#include <maxtest/testconnections.hh>

#include "mem0_rest_test_common.hh"

#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <jansson.h>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>

namespace mem0::test::infer_true
{
constexpr uint16_t FAKE_PROVIDER_PORT = 0;

inline std::string json_escape(std::string_view value)
{
    std::string escaped;
    escaped.reserve(value.size() + 8);

    for (char ch : value)
    {
        switch (ch)
        {
        case '\\':
            escaped += "\\\\";
            break;

        case '"':
            escaped += "\\\"";
            break;

        case '\n':
            escaped += "\\n";
            break;

        case '\r':
            escaped += "\\r";
            break;

        case '\t':
            escaped += "\\t";
            break;

        default:
            escaped += ch;
            break;
        }
    }

    return escaped;
}

inline std::string make_base_url(uint16_t port)
{
    return "http://127.0.0.1:" + std::to_string(port);
}

inline void trace_stage(const char* stage)
{
    std::fprintf(stderr, "%s\n", stage);
    std::fflush(stderr);
}

inline bool ensure_directory(const std::filesystem::path& path, std::string* error_out)
{
    std::error_code ec;
    std::filesystem::create_directories(path, ec);
    if (ec)
    {
        if (error_out)
        {
            *error_out = ec.message();
        }
        return false;
    }

    return true;
}

inline bool ensure_placeholder_log(const std::filesystem::path& path, std::string* error_out)
{
    std::ofstream output(path, std::ios::app);
    if (!output.is_open())
    {
        if (error_out)
        {
            *error_out = "could not create placeholder log file";
        }
        return false;
    }

    return true;
}

inline bool write_text_file(const std::filesystem::path& path, const std::string& content,
                            std::string* error_out)
{
    std::ofstream output(path, std::ios::trunc);
    if (!output.is_open())
    {
        if (error_out)
        {
            *error_out = "could not open file for writing";
        }
        return false;
    }

    output << content;
    if (!output.good())
    {
        if (error_out)
        {
            *error_out = "failed while writing file";
        }
        return false;
    }

    return true;
}

inline bool rewrite_config_base_urls(const std::string& path, uint16_t port, std::string* error_out)
{
    std::ifstream input(path);
    if (!input.is_open())
    {
        if (error_out)
        {
            *error_out = "could not open generated MaxScale config for reading";
        }
        return false;
    }

    std::ostringstream rewritten;
    const auto base_url = make_base_url(port);
    std::string line;
    while (std::getline(input, line))
    {
        if (line.rfind("llm_base_url=", 0) == 0)
        {
            line = "llm_base_url=" + base_url;
        }
        else if (line.rfind("embedding_base_url=", 0) == 0)
        {
            line = "embedding_base_url=" + base_url;
        }

        rewritten << line << '\n';
    }

    if (input.bad())
    {
        if (error_out)
        {
            *error_out = "error while reading generated MaxScale config";
        }
        return false;
    }

    std::ofstream output(path, std::ios::trunc);
    if (!output.is_open())
    {
        if (error_out)
        {
            *error_out = "could not open generated MaxScale config for writing";
        }
        return false;
    }

    output << rewritten.str();
    if (!output.good())
    {
        if (error_out)
        {
            *error_out = "failed while writing rewritten MaxScale config";
        }
        return false;
    }

    return true;
}

inline std::string build_post_request(const std::string& body)
{
    std::string request =
        "POST /v1/memories/ HTTP/1.1\r\n"
        "Host: localhost\r\n"
        "Content-Type: application/json\r\n"
        "Connection: close\r\n"
        "Content-Length: ";
    request += std::to_string(body.size());
    request += "\r\n\r\n";
    request += body;
    return request;
}

inline std::string build_http_json_response(const std::string& body)
{
    std::string response =
        "HTTP/1.1 200 OK\r\n"
        "Content-Type: application/json\r\n"
        "Connection: close\r\n"
        "Content-Length: ";
    response += std::to_string(body.size());
    response += "\r\n\r\n";
    response += body;
    return response;
}

inline std::string build_chat_completion_response(std::string_view content)
{
    auto body = std::string(
        R"({"id":"chatcmpl-fake","object":"chat.completion","created":1,"model":"fake-chat","choices":[{"index":0,"message":{"role":"assistant","content":)");
    body += "\"";
    body += json_escape(content);
    body += "\"";
    body += R"(},"finish_reason":"stop"}],"usage":{"prompt_tokens":1,"completion_tokens":1,"total_tokens":2}})";
    return build_http_json_response(body);
}

inline bool send_json_post(int fd, const std::string& body)
{
    return mem0::test::send_all(fd, build_post_request(body));
}

inline bool wait_for_http_listener(const std::string& host, int port, std::chrono::seconds timeout)
{
    auto deadline = std::chrono::steady_clock::now() + timeout;

    while (std::chrono::steady_clock::now() < deadline)
    {
        int fd = mem0::test::connect_http_socket(host.c_str(), port);
        if (fd >= 0)
        {
            close(fd);
            return true;
        }

        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }

    return false;
}

inline std::optional<mem0::test::HttpResponse> post_json(TestConnections& test,
                                                         const std::string& host,
                                                         int port,
                                                         const std::string& body)
{
    int fd = mem0::test::connect_http_socket(host.c_str(), port);
    test.expect(fd >= 0, "HTTP listener should accept a TCP connection");
    if (fd < 0)
    {
        return std::nullopt;
    }

    test.expect(send_json_post(fd, body), "The HTTP request should be sent");
    auto response = mem0::test::recv_http_response(fd);
    close(fd);
    return response;
}

inline bool wait_for_schema_ready(PGTestConnections& pg,
                                  std::chrono::seconds timeout,
                                  std::string* diagnostics_out)
{
    auto deadline = std::chrono::steady_clock::now() + timeout;
    std::string diagnostics;

    while (std::chrono::steady_clock::now() < deadline)
    {
        auto result = pg.query_master(
            "SELECT COALESCE(to_regclass('mxs_mem0.memories')::text, 'missing'), "
            "COALESCE(to_regclass('mxs_mem0.memory_history')::text, 'missing')");

        if (result && result->next_row())
        {
            auto memories = result->get_string(0);
            auto history = result->get_string(1);
            if (memories != "missing" && history != "missing")
            {
                return true;
            }

            diagnostics = "memories=" + memories + ", history=" + history;
        }
        else
        {
            diagnostics = "schema probe query failed";
        }

        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }

    if (diagnostics_out)
    {
        *diagnostics_out = std::move(diagnostics);
    }

    return false;
}

inline bool wait_for_mem0_ready(TestConnections& test,
                                const std::string& host,
                                int port,
                                std::chrono::seconds timeout,
                                std::string* diagnostics_out)
{
    constexpr auto probe_body =
        R"({"messages":[{"role":"system","content":"bootstrap probe"}],"user_id":"probe-user","app_id":"probe-app","infer":false})";

    auto deadline = std::chrono::steady_clock::now() + timeout;
    std::string diagnostics;

    while (std::chrono::steady_clock::now() < deadline)
    {
        auto response = post_json(test, host, port, probe_body);
        if (response
            && response->status == 200
            && response->body.find("\"results\":[]") != std::string::npos)
        {
            return true;
        }

        diagnostics = response
            ? "status=" + std::to_string(response->status) + ", body=" + response->body
            : "unparseable response";
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }

    if (diagnostics_out)
    {
        *diagnostics_out = std::move(diagnostics);
    }

    return false;
}

inline std::optional<int64_t> query_count(PgNode* node, const std::string& query, std::string* error_out)
{
    if (!node)
    {
        if (error_out)
        {
            *error_out = "backend node is not available";
        }
        return std::nullopt;
    }

    if (!node->is_connected() && !node->connect())
    {
        if (error_out)
        {
            *error_out = node->error();
        }
        return std::nullopt;
    }

    auto run_query = [&]() {
        return node->query(query);
    };

    auto result = run_query();
    if (!result)
    {
        node->disconnect();
        if (node->connect())
        {
            result = run_query();
        }
    }

    if (!result)
    {
        if (error_out)
        {
            *error_out = node->error();
        }
        return std::nullopt;
    }

    if (!result->next_row())
    {
        if (error_out)
        {
            *error_out = "count query returned no rows";
        }
        return std::nullopt;
    }

    return result->get_int(0);
}

inline bool wait_for_count(PgNode* node,
                           const std::string& query,
                           int64_t expected,
                           std::chrono::seconds timeout,
                           std::string* diagnostics_out)
{
    auto deadline = std::chrono::steady_clock::now() + timeout;
    std::string diagnostics;

    while (std::chrono::steady_clock::now() < deadline)
    {
        std::string error;
        auto count = query_count(node, query, &error);
        if (count && *count == expected)
        {
            return true;
        }

        diagnostics = count
            ? "count=" + std::to_string(*count)
            : (error.empty() ? "count query failed" : error);
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }

    if (diagnostics_out)
    {
        *diagnostics_out = std::move(diagnostics);
    }

    return false;
}

inline std::string build_seed_request(const std::string& user_id,
                                      const std::string& app_id,
                                      const std::string& agent_id = {},
                                      const std::string& run_id = {})
{
    return std::string(
        R"({"messages":[{"role":"user","content":"Remember I like tea"},{"role":"user","content":"Remember I dislike milk"}],"user_id":")")
        + user_id
        + R"(","app_id":")"
        + app_id
        + R"(","agent_id":")"
        + agent_id
        + R"(","run_id":")"
        + run_id
        + R"(","infer":false})";
}

inline std::string build_infer_request(const std::string& user_id,
                                       const std::string& app_id,
                                       const std::string& agent_id = {},
                                       const std::string& run_id = {})
{
    return std::string(
        R"({"messages":[{"role":"system","content":"ignore this"},{"role":"user","content":"Remember I like pizza"},{"role":"user","content":"Remember I like tea"},{"role":"user","content":"Remember I dislike milk"},{"role":"user","content":"Ignore eggs"}],"user_id":")")
        + user_id
        + R"(","app_id":")"
        + app_id
        + R"(","agent_id":")"
        + agent_id
        + R"(","run_id":")"
        + run_id
        + R"(","metadata":{"category":"food"},"infer":true})";
}

inline std::string build_procedural_request(const std::string& agent_id)
{
    return std::string(
        R"({"messages":[{"role":"user","content":"Remember the deployment checklist"},{"role":"assistant","content":"Run the smoke tests before shipping"}],"agent_id":")")
        + agent_id
        + R"(","memory_type":"procedural_memory","metadata":{"category":"ops"},"prompt":"Summarize deployment procedures as a checklist."})";
}

inline std::string build_malformed_infer_request(const std::string& user_id, const std::string& app_id)
{
    return std::string(
        R"({"messages":[{"role":"user","content":"Remember malformed provider response"}],"user_id":")")
        + user_id
        + R"(","app_id":")"
        + app_id
        + R"(","infer":true})";
}

inline std::string build_procedural_runtime_scenario_json(const std::string& agent_id)
{
    return std::string(
        R"({"messages":[{"role":"user","content":"Remember the deployment checklist"},{"role":"assistant","content":"Run the smoke tests before shipping"}],"agent_id":")")
        + agent_id
        + R"(","memory_type":"procedural_memory","metadata":{"category":"ops"},"prompt":"Summarize deployment procedures as a checklist."})";
}

inline std::string build_runtime_scenario_json(const std::string& user_id,
                                               const std::string& app_id,
                                               const std::string& seed_agent_id = {},
                                               const std::string& infer_agent_id = {},
                                               const std::string& run_id = {})
{
    return std::string(
        R"({"seed_messages":[{"role":"user","content":"Remember I like tea"},{"role":"user","content":"Remember I dislike milk"}],"infer_messages":[{"role":"user","content":"Remember I like pizza"},{"role":"user","content":"Remember I like tea"},{"role":"user","content":"Remember I dislike milk"},{"role":"user","content":"Ignore eggs"}],"metadata":{"category":"food"},"user_id":")")
        + user_id
        + R"(","app_id":")"
        + app_id
        + R"(","seed_agent_id":")"
        + seed_agent_id
        + R"(","infer_agent_id":")"
        + infer_agent_id
        + R"(","run_id":")"
        + run_id
        + R"("})";
}

class FakeProviderServer
{
public:
    explicit FakeProviderServer(uint16_t port)
        : m_port(port)
    {
    }

    ~FakeProviderServer()
    {
        stop();
    }

    bool start()
    {
        m_start_error.clear();
        m_listen_fd = socket(AF_INET, SOCK_STREAM, 0);
        if (m_listen_fd < 0)
        {
            m_start_error = std::strerror(errno);
            return false;
        }

        int on = 1;
        setsockopt(m_listen_fd, SOL_SOCKET, SO_REUSEADDR, &on, sizeof(on));

        sockaddr_in addr {};
        addr.sin_family = AF_INET;
        addr.sin_port = htons(m_port);
        if (inet_pton(AF_INET, "127.0.0.1", &addr.sin_addr) != 1)
        {
            m_start_error = "inet_pton failed";
            stop();
            return false;
        }

        if (bind(m_listen_fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0
            || listen(m_listen_fd, 4) != 0)
        {
            m_start_error = std::strerror(errno);
            stop();
            return false;
        }

        sockaddr_in bound_addr {};
        socklen_t bound_len = sizeof(bound_addr);
        if (getsockname(m_listen_fd, reinterpret_cast<sockaddr*>(&bound_addr), &bound_len) != 0)
        {
            m_start_error = std::strerror(errno);
            stop();
            return false;
        }

        m_port = ntohs(bound_addr.sin_port);
        if (m_port == 0)
        {
            m_start_error = "provider bound to an ephemeral port but getsockname returned 0";
            stop();
            return false;
        }

        m_running = true;
        m_thread = std::thread([this]() {
            run();
        });
        return true;
    }

    void stop()
    {
        m_running = false;

        if (m_listen_fd >= 0)
        {
            int wake_fd = socket(AF_INET, SOCK_STREAM, 0);
            if (wake_fd >= 0)
            {
                sockaddr_in addr {};
                addr.sin_family = AF_INET;
                addr.sin_port = htons(m_port);
                inet_pton(AF_INET, "127.0.0.1", &addr.sin_addr);
                connect(wake_fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr));
                close(wake_fd);
            }

            shutdown(m_listen_fd, SHUT_RDWR);
            close(m_listen_fd);
            m_listen_fd = -1;
        }

        if (m_thread.joinable())
        {
            m_thread.join();
        }
    }

    const std::string& start_error() const
    {
        return m_start_error;
    }

    uint16_t port() const
    {
        return m_port;
    }

private:
    static bool read_request(int fd, std::string* out)
    {
        char buffer[1024];

        while (true)
        {
            auto header_end = out->find("\r\n\r\n");
            if (header_end != std::string::npos)
            {
                auto lower = mem0::test::lower_case_copy(*out);
                auto length_pos = lower.find("content-length:");
                size_t content_length = 0;
                if (length_pos != std::string::npos)
                {
                    auto value_begin = length_pos + std::strlen("content-length:");
                    auto value_end = out->find("\r\n", value_begin);
                    content_length = std::stoul(mem0::test::trim_copy(out->substr(value_begin,
                                                                                  value_end - value_begin)));
                }

                if (out->size() >= header_end + 4 + content_length)
                {
                    return true;
                }
            }

            auto rc = recv(fd, buffer, sizeof(buffer), 0);
            if (rc <= 0)
            {
                return false;
            }

            out->append(buffer, rc);
        }
    }

    static std::string find_candidate_id(const std::string& request, std::string_view memory)
    {
        auto body_pos = request.find("\r\n\r\n");
        std::string prompt(request);
        if (body_pos != std::string::npos)
        {
            auto body = std::string_view(request.data() + body_pos + 4, request.size() - body_pos - 4);
            json_error_t error {};
            if (json_t* root = json_loadb(body.data(), body.size(), 0, &error))
            {
                if (auto* messages = json_object_get(root, "messages"); json_is_array(messages))
                {
                    std::string text;
                    size_t index = 0;
                    json_t* item = nullptr;
                    json_array_foreach(messages, index, item)
                    {
                        if (auto* content = json_object_get(item, "content"); json_is_string(content))
                        {
                            if (!text.empty())
                            {
                                text += '\n';
                            }

                            text += json_string_value(content);
                        }
                    }

                    if (!text.empty())
                    {
                        prompt = std::move(text);
                    }
                }

                json_decref(root);
            }
        }

        size_t offset = 0;
        while (offset <= prompt.size())
        {
            auto line_end = prompt.find('\n', offset);
            auto line = std::string_view(prompt.data() + offset,
                                         line_end == std::string::npos ? prompt.size() - offset
                                                                       : line_end - offset);
            if (line.find(memory) != std::string_view::npos)
            {
                auto id_pos = line.find("id=");
                if (id_pos != std::string_view::npos)
                {
                    auto value_begin = id_pos + 3;
                    auto value_end = line.find_first_of(" ,\t}]\"", value_begin);
                    return std::string(line.substr(value_begin, value_end - value_begin));
                }

                auto text_pos = line.find("\"text\"");
                auto id_key_pos = line.find("\"id\"");
                if (text_pos != std::string_view::npos && id_key_pos != std::string_view::npos)
                {
                    auto colon = line.find(':', id_key_pos);
                    if (colon != std::string_view::npos)
                    {
                        auto value_begin = line.find_first_not_of(" \t\"", colon + 1);
                        if (value_begin != std::string_view::npos)
                        {
                            auto value_end = line.find_first_of("\"',} \t", value_begin);
                            return std::string(line.substr(value_begin, value_end - value_begin));
                        }
                    }
                }
            }

            if (line_end == std::string::npos)
            {
                break;
            }

            offset = line_end + 1;
        }

        return {};
    }

    static std::string embedding_response_for_request(const std::string& request)
    {
        std::string embedding = "[0.01,0.02]";

        if (request.find("Remember I like pizza") != std::string::npos)
        {
            embedding = "[0.10,0.11]";
        }
        else if (request.find("Remember I like tea") != std::string::npos
                 || request.find("Remember I like coffee") != std::string::npos)
        {
            embedding = "[0.20,0.21]";
        }
        else if (request.find("Remember I dislike milk") != std::string::npos)
        {
            embedding = "[0.30,0.31]";
        }
        else if (request.find("Ignore eggs") != std::string::npos)
        {
            embedding = "[0.40,0.41]";
        }
        else if (request.find("bootstrap probe") != std::string::npos)
        {
            embedding = "[0.50,0.51]";
        }

        return build_http_json_response(
            std::string(
                R"({"object":"list","data":[{"object":"embedding","index":0,"embedding":)")
            + embedding
            + R"(}],"model":"fake-embedding","usage":{"prompt_tokens":1,"total_tokens":1}})");
    }

    static std::string extract_facts_response_for_request(const std::string& request)
    {
        if (request.find("Remember malformed provider response") != std::string::npos)
        {
            return build_chat_completion_response("not json");
        }

        return build_chat_completion_response(
            R"({"facts":["Remember I like pizza","Remember I like tea","Remember I dislike milk","Ignore eggs"]})");
    }

    static std::string response_for_request(const std::string& request)
    {
        auto line_end = request.find("\r\n");
        auto first_line = std::string_view(request.data(),
                                           line_end == std::string::npos ? request.size() : line_end);
        auto method_end = first_line.find(' ');
        auto path_end = first_line.find(' ', method_end == std::string_view::npos ? 0 : method_end + 1);
        auto path = (method_end != std::string_view::npos && path_end != std::string_view::npos
                     && path_end > method_end + 1)
            ? first_line.substr(method_end + 1, path_end - method_end - 1)
            : std::string_view {};

        if (path.find("/embeddings") != std::string_view::npos)
        {
            return embedding_response_for_request(request);
        }

        if (request.find("memory summarization system") != std::string::npos
            || request.find("Create procedural memory of the above conversation.") != std::string::npos)
        {
            return build_chat_completion_response(
                "Remember the deployment checklist. Run the smoke tests before shipping.");
        }

        if (request.find("Decide memory actions") != std::string::npos)
        {
            auto tea_id = find_candidate_id(request, "Remember I like tea");
            auto milk_id = find_candidate_id(request, "Remember I dislike milk");
            auto content = std::string(
                R"({"actions":[{"source_fact_index":0,"type":"ADD","memory_id":"","old_memory":"","new_memory":"Remember I like pizza"},{"source_fact_index":1,"type":"UPDATE","memory_id":")")
                + tea_id
                + R"(","old_memory":"Remember I like tea","new_memory":"Remember I like coffee"},{"source_fact_index":2,"type":"DELETE","memory_id":")"
                + milk_id
                + R"(","old_memory":"Remember I dislike milk","new_memory":""},{"source_fact_index":3,"type":"NONE","memory_id":")"
                + tea_id
                + R"(","old_memory":"","new_memory":""}]})";

            return build_chat_completion_response(content);
        }

        return extract_facts_response_for_request(request);
    }

    void handle_connection(int fd)
    {
        std::string request;
        if (read_request(fd, &request))
        {
            auto response = response_for_request(request);
            mem0::test::send_all(fd, response);
        }
        close(fd);
    }

    void run()
    {
        while (m_running.load())
        {
            sockaddr_in addr {};
            socklen_t addr_len = sizeof(addr);
            int fd = accept(m_listen_fd, reinterpret_cast<sockaddr*>(&addr), &addr_len);
            if (fd < 0)
            {
                if (!m_running.load() || errno == EBADF || errno == EINVAL)
                {
                    break;
                }
                continue;
            }

            handle_connection(fd);
        }
    }

    uint16_t          m_port {0};
    int               m_listen_fd {-1};
    std::thread       m_thread;
    std::atomic<bool> m_running {false};
    std::string       m_start_error;
};
}
