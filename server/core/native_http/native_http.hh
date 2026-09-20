#pragma once

#include <maxbase/json.hh>
#include <maxscale/buffer.hh>

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cstdint>
#include <memory>
#include <map>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>

namespace maxscale::native_http
{
enum class Method : uint16_t
{
    UNKNOWN = 0,
    GET = 1,
    POST = 2,
    PUT = 3,
    DELETE = 4,
};

enum class RequestBodyType : uint8_t
{
    NONE,
    JSON_OBJECT,
};

struct RequestData
{
    uint64_t        request_id {0};
    Method          method {Method::UNKNOWN};
    std::string     path;
    std::map<std::string, std::string> query_params;
    std::map<std::string, std::string> headers;
    mxb::Json       body {mxb::Json::Type::UNDEFINED};
    bool            keep_alive {false};
};

struct ResponseData
{
    ResponseData() = default;

    ResponseData(uint64_t request_id,
                 uint16_t status,
                 std::string body,
                 std::string content_type = "application/json")
        : request_id(request_id)
        , status(status)
        , body(std::move(body))
        , content_type(std::move(content_type))
    {
    }

    uint64_t    request_id {0};
    uint16_t    status {500};
    std::string body;
    std::string content_type {"application/json"};
};

class HttpRequestInfo final : public GWBUF::ProtocolInfo
{
public:
    explicit HttpRequestInfo(RequestData data)
        : m_data(std::move(data))
    {
    }

    size_t size() const override
    {
        auto body_size = m_data.body ? m_data.body.to_string(mxb::Json::Format::COMPACT).size() : 0;
        size_t query_size = 0;
        for (const auto& [key, value] : m_data.query_params)
        {
            query_size += key.size() + value.size();
        }

        size_t header_size = 0;
        for (const auto& [key, value] : m_data.headers)
        {
            header_size += key.size() + value.size();
        }

        return sizeof(*this) + m_data.path.size() + query_size + header_size + body_size;
    }

    uint64_t request_id() const
    {
        return m_data.request_id;
    }

    Method method() const
    {
        return m_data.method;
    }

    const std::string& path() const
    {
        return m_data.path;
    }

    const std::map<std::string, std::string>& query_params() const
    {
        return m_data.query_params;
    }

    const std::map<std::string, std::string>& headers() const
    {
        return m_data.headers;
    }

    const mxb::Json& body() const
    {
        return m_data.body;
    }

    const RequestData& data() const
    {
        return m_data;
    }

    bool keep_alive() const
    {
        return m_data.keep_alive;
    }

private:
    RequestData m_data;
};

class HttpResponseInfo final : public GWBUF::ProtocolInfo
{
public:
    explicit HttpResponseInfo(ResponseData data)
        : m_data(std::move(data))
    {
    }

    size_t size() const override
    {
        return sizeof(*this) + m_data.body.size() + m_data.content_type.size();
    }

    uint64_t request_id() const
    {
        return m_data.request_id;
    }

    uint16_t status() const
    {
        return m_data.status;
    }

    const std::string& body() const
    {
        return m_data.body;
    }

    const std::string& content_type() const
    {
        return m_data.content_type;
    }

    const ResponseData& data() const
    {
        return m_data;
    }

private:
    ResponseData m_data;
};

inline GWBUF create_request_packet(RequestData data)
{
    GWBUF packet(1);
    packet.data()[0] = 0;
    packet.set_protocol_info(std::make_shared<HttpRequestInfo>(std::move(data)));
    return packet;
}

inline GWBUF create_response_packet(ResponseData data)
{
    GWBUF packet(1);
    packet.data()[0] = 0;
    packet.set_protocol_info(std::make_shared<HttpResponseInfo>(std::move(data)));
    return packet;
}

inline std::shared_ptr<HttpRequestInfo> get_request_info(const GWBUF& packet)
{
    return std::dynamic_pointer_cast<HttpRequestInfo>(packet.get_protocol_info());
}

inline std::shared_ptr<HttpResponseInfo> get_response_info(const GWBUF& packet)
{
    return std::dynamic_pointer_cast<HttpResponseInfo>(packet.get_protocol_info());
}

inline bool build_request_data(uint64_t request_id,
                               Method method,
                               std::string path,
                               const std::map<std::string, std::string>& query_params,
                               const std::map<std::string, std::string>& headers,
                               std::string raw_body,
                               bool keep_alive,
                               RequestBodyType body_type,
                               RequestData* output,
                               std::string* error_out = nullptr)
{
    RequestData data;
    data.request_id = request_id;
    data.method = method;
    data.path = std::move(path);
    data.query_params = query_params;
    data.headers = headers;
    data.keep_alive = keep_alive;

    if (body_type == RequestBodyType::JSON_OBJECT)
    {
        if (!data.body.load_string(raw_body))
        {
            if (error_out)
            {
                *error_out = "request body must be valid JSON";
            }
            return false;
        }

        if (data.body.type() != mxb::Json::Type::OBJECT)
        {
            if (error_out)
            {
                *error_out = "request body must be a JSON object";
            }
            return false;
        }
    }
    else if (!raw_body.empty())
    {
        if (error_out)
        {
            *error_out = "request body is not supported";
        }
        return false;
    }

    *output = std::move(data);
    return true;
}

enum class ParseStatus
{
    INCOMPLETE,
    COMPLETE,
    ERROR,
};

struct ParsedRequest
{
    std::string method;
    std::string path;
    std::map<std::string, std::string> query_params;
    std::map<std::string, std::string> headers;
    std::string body;
    bool        keep_alive {false};
};

struct ParseResult
{
    ParseStatus                 status {ParseStatus::INCOMPLETE};
    size_t                      bytes_consumed {0};
    std::optional<ParsedRequest> request;
    std::string                 error;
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

inline std::optional<char> percent_decode_byte(char hi, char lo)
{
    auto hex_value = [](char ch) -> std::optional<unsigned char> {
        if (ch >= '0' && ch <= '9')
        {
            return static_cast<unsigned char>(ch - '0');
        }
        if (ch >= 'a' && ch <= 'f')
        {
            return static_cast<unsigned char>(10 + ch - 'a');
        }
        if (ch >= 'A' && ch <= 'F')
        {
            return static_cast<unsigned char>(10 + ch - 'A');
        }
        return std::nullopt;
    };

    auto high = hex_value(hi);
    auto low = hex_value(lo);
    if (!high || !low)
    {
        return std::nullopt;
    }

    return static_cast<char>((*high << 4) | *low);
}

inline bool percent_decode(std::string_view input, std::string* output)
{
    if (!output)
    {
        return false;
    }

    output->clear();
    output->reserve(input.size());

    for (size_t i = 0; i < input.size(); ++i)
    {
        if (input[i] != '%')
        {
            output->push_back(input[i]);
            continue;
        }

        if (i + 2 >= input.size())
        {
            return false;
        }

        auto decoded = percent_decode_byte(input[i + 1], input[i + 2]);
        if (!decoded)
        {
            return false;
        }

        output->push_back(*decoded);
        i += 2;
    }

    return true;
}

inline bool parse_query_params(std::string_view query,
                               std::map<std::string, std::string>* output,
                               std::string* error_out = nullptr)
{
    if (!output)
    {
        if (error_out)
        {
            *error_out = "query param output must not be null";
        }
        return false;
    }

    output->clear();
    if (query.empty())
    {
        return true;
    }

    size_t pos = 0;
    while (pos <= query.size())
    {
        auto next = query.find('&', pos);
        auto token = query.substr(pos, next == std::string_view::npos ? std::string_view::npos : next - pos);
        if (token.empty())
        {
            if (error_out)
            {
                *error_out = "invalid query string";
            }
            return false;
        }

        auto eq = token.find('=');
        if (eq == std::string_view::npos || eq == 0)
        {
            if (error_out)
            {
                *error_out = "invalid query string";
            }
            return false;
        }

        std::string key;
        std::string value;
        if (!percent_decode(token.substr(0, eq), &key) || !percent_decode(token.substr(eq + 1), &value))
        {
            if (error_out)
            {
                *error_out = "invalid query string";
            }
            return false;
        }

        output->emplace(std::move(key), std::move(value));

        if (next == std::string_view::npos)
        {
            break;
        }

        pos = next + 1;
    }

    return true;
}

inline ParseResult parse_http_request(std::string_view buffer, size_t max_body_size = 64 * 1024)
{
    ParseResult rval;

    auto header_end = buffer.find("\r\n\r\n");
    if (header_end == std::string_view::npos)
    {
        return rval;
    }

    auto header_block = buffer.substr(0, header_end);
    auto line_end = header_block.find("\r\n");
    if (line_end == std::string_view::npos)
    {
        rval.status = ParseStatus::ERROR;
        rval.error = "missing request line";
        return rval;
    }

    auto request_line = header_block.substr(0, line_end);
    auto sp1 = request_line.find(' ');
    auto sp2 = request_line.rfind(' ');
    if (sp1 == std::string_view::npos || sp2 == std::string_view::npos || sp1 == sp2)
    {
        rval.status = ParseStatus::ERROR;
        rval.error = "invalid request line";
        return rval;
    }

    auto method = request_line.substr(0, sp1);
    auto target = request_line.substr(sp1 + 1, sp2 - sp1 - 1);
    auto version = request_line.substr(sp2 + 1);
    if (version != "HTTP/1.1" && version != "HTTP/1.0")
    {
        rval.status = ParseStatus::ERROR;
        rval.error = "unsupported http version";
        return rval;
    }

    ParsedRequest request;
    request.method = std::string(method);
    request.keep_alive = (version == "HTTP/1.1");

    auto query_pos = target.find('?');
    if (query_pos == std::string_view::npos)
    {
        request.path = std::string(target);
    }
    else
    {
        request.path = std::string(target.substr(0, query_pos));
        std::string query_error;
        if (!parse_query_params(target.substr(query_pos + 1), &request.query_params, &query_error))
        {
            rval.status = ParseStatus::ERROR;
            rval.error = query_error.empty() ? "invalid query string" : std::move(query_error);
            return rval;
        }
    }

    size_t content_length = 0;
    size_t pos = line_end + 2;
    while (pos < header_block.size())
    {
        auto next_end = header_block.find("\r\n", pos);
        auto line = header_block.substr(pos, next_end - pos);
        pos = (next_end == std::string_view::npos) ? header_block.size() : next_end + 2;

        auto colon = line.find(':');
        if (colon == std::string_view::npos)
        {
            rval.status = ParseStatus::ERROR;
            rval.error = "malformed header";
            return rval;
        }

        auto key = lower_case_copy(line.substr(0, colon));
        auto value = trim_copy(line.substr(colon + 1));
        request.headers[key] = value;

        if (key == "content-length")
        {
            size_t parsed = 0;
            auto [_, ec] = std::from_chars(value.data(), value.data() + value.size(), parsed);
            if (ec != std::errc() || parsed > max_body_size)
            {
                rval.status = ParseStatus::ERROR;
                rval.error = "invalid content-length";
                return rval;
            }
            content_length = parsed;
        }
        else if (key == "connection")
        {
            auto lowered = lower_case_copy(value);
            if (lowered == "close")
            {
                request.keep_alive = false;
            }
            else if (lowered == "keep-alive")
            {
                request.keep_alive = true;
            }
        }
    }

    auto total = header_end + 4 + content_length;
    if (buffer.size() < total)
    {
        return rval;
    }

    request.body.assign(buffer.substr(header_end + 4, content_length));

    rval.status = ParseStatus::COMPLETE;
    rval.bytes_consumed = total;
    rval.request = std::move(request);
    return rval;
}

inline std::string_view reason_phrase(uint16_t status)
{
    switch (status)
    {
    case 200:
        return "OK";

    case 400:
        return "Bad Request";

    case 404:
        return "Not Found";

    case 405:
        return "Method Not Allowed";

    case 409:
        return "Conflict";

    case 503:
        return "Service Unavailable";

    case 501:
        return "Not Implemented";

    default:
        return "Internal Server Error";
    }
}

inline GWBUF build_http_response(const ResponseData& response, bool keep_alive)
{
    std::ostringstream out;
    out << "HTTP/1.1 " << response.status << ' ' << reason_phrase(response.status) << "\r\n"
        << "Content-Type: " << response.content_type << "\r\n"
        << "Content-Length: " << response.body.size() << "\r\n"
        << "Connection: " << (keep_alive ? "keep-alive" : "close") << "\r\n"
        << "\r\n"
        << response.body;

    auto raw = out.str();
    return GWBUF(reinterpret_cast<const uint8_t*>(raw.data()), raw.size());
}
} // namespace maxscale::native_http
