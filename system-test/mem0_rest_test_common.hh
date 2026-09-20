#pragma once

#include <maxtest/testconnections.hh>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <map>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>

#include <arpa/inet.h>
#include <netdb.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

namespace mem0::test
{
struct HttpResponse
{
    int                           status {0};
    std::map<std::string, std::string> headers;
    std::string                   body;
};

inline std::string lower_case_copy(std::string_view input)
{
    std::string rval(input);
    std::transform(rval.begin(), rval.end(), rval.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return rval;
}

inline std::string trim_copy(std::string_view input)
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

inline int connect_http_socket(const char* host, int port)
{
    addrinfo hints {};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;

    addrinfo* results = nullptr;
    if (getaddrinfo(host, std::to_string(port).c_str(), &hints, &results) != 0)
    {
        return -1;
    }

    for (auto* ai = results; ai; ai = ai->ai_next)
    {
        int fd = socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
        if (fd < 0)
        {
            continue;
        }

        if (connect(fd, ai->ai_addr, ai->ai_addrlen) == 0)
        {
            freeaddrinfo(results);
            return fd;
        }

        close(fd);
    }

    freeaddrinfo(results);
    return -1;
}

inline bool send_all(int fd, std::string_view request)
{
    size_t sent = 0;

    while (sent < request.size())
    {
        auto rc = send(fd, request.data() + sent, request.size() - sent, 0);
        if (rc <= 0)
        {
            return false;
        }

        sent += rc;
    }

    return true;
}

inline std::optional<HttpResponse> recv_http_response(int fd)
{
    std::string raw;
    char        buffer[1024];

    while (true)
    {
        auto header_end = raw.find("\r\n\r\n");
        if (header_end != std::string::npos)
        {
            size_t content_length = 0;
            auto length_pos = lower_case_copy(raw).find("content-length:");
            if (length_pos != std::string::npos)
            {
                auto value_begin = length_pos + std::strlen("content-length:");
                auto value_end = raw.find("\r\n", value_begin);
                content_length = std::stoul(trim_copy(raw.substr(value_begin, value_end - value_begin)));
            }

            auto total = header_end + 4 + content_length;
            if (raw.size() >= total)
            {
                HttpResponse rval;

                auto line_end = raw.find("\r\n");
                auto status_begin = raw.find(' ');
                if (line_end == std::string::npos || status_begin == std::string::npos)
                {
                    return std::nullopt;
                }

                auto status_end = raw.find(' ', status_begin + 1);
                rval.status = std::stoi(raw.substr(status_begin + 1, status_end - status_begin - 1));

                size_t line_pos = line_end + 2;
                while (line_pos < header_end)
                {
                    auto next_end = raw.find("\r\n", line_pos);
                    auto line = std::string_view(raw.data() + line_pos, next_end - line_pos);
                    auto colon = line.find(':');
                    if (colon == std::string_view::npos)
                    {
                        return std::nullopt;
                    }

                    auto key = lower_case_copy(line.substr(0, colon));
                    auto value = trim_copy(line.substr(colon + 1));
                    rval.headers[key] = std::move(value);
                    line_pos = next_end + 2;
                }

                rval.body = raw.substr(header_end + 4, content_length);
                return rval;
            }
        }

        auto rc = recv(fd, buffer, sizeof(buffer), 0);
        if (rc <= 0)
        {
            return std::nullopt;
        }

        raw.append(buffer, rc);
    }
}

inline bool wait_for_peer_close(int fd, std::chrono::milliseconds timeout)
{
    timeval tv {};
    tv.tv_sec = timeout.count() / 1000;
    tv.tv_usec = (timeout.count() % 1000) * 1000;
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));

    char buffer[16];
    auto rc = recv(fd, buffer, sizeof(buffer), 0);
    return rc == 0;
}

inline bool wait_for_http_listener(const std::string& host, int port, std::chrono::seconds timeout)
{
    auto deadline = std::chrono::steady_clock::now() + timeout;

    while (std::chrono::steady_clock::now() < deadline)
    {
        int fd = connect_http_socket(host.c_str(), port);
        if (fd >= 0)
        {
            close(fd);
            return true;
        }

        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }

    return false;
}

inline std::string env_or_default(const char* name, const char* fallback)
{
    const char* value = std::getenv(name);
    return value ? value : fallback;
}

inline int env_port_or_default(const char* name, int fallback)
{
    const char* value = std::getenv(name);
    return value ? std::stoi(value) : fallback;
}

inline std::string make_pg_connection_string(std::string_view db = "test")
{
    auto host = env_or_default("PG_MASTER_HOST", "127.0.0.1");
    auto port = env_port_or_default("PG_MASTER_PORT", 5432);
    auto user = env_or_default("PG_BACKEND_USER", "test");
    auto password = env_or_default("PG_BACKEND_PASSWORD", "test");
    return "postgresql://" + user + ":" + password + "@" + host + ":" + std::to_string(port) + "/"
           + std::string(db);
}

inline std::string shell_quote(std::string_view input)
{
    std::string quoted;
    quoted.reserve(input.size() + 8);
    quoted += '\'';

    for (char ch : input)
    {
        if (ch == '\'')
        {
            quoted += "'\\''";
        }
        else
        {
            quoted += ch;
        }
    }

    quoted += '\'';
    return quoted;
}

}
