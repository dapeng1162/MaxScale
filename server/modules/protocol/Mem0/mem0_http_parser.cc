#include "mem0_http_parser.hh"

#include "internal/otel.hh"

#include <maxbase/json.hh>

#include <algorithm>

namespace mem0::protocol
{
namespace
{
bool is_lower_hex(char ch)
{
    return (ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f');
}

bool is_database_id_char(char ch)
{
    return (ch >= '0' && ch <= '9')
           || (ch >= 'A' && ch <= 'Z')
           || (ch >= 'a' && ch <= 'z');
}

bool is_valid_api_key_hash(std::string_view value)
{
    constexpr std::string_view prefix = "hmac-sha256:";
    constexpr size_t hex_length = 64;
    constexpr size_t database_id_length = 16;
    const auto database_id_offset = prefix.size() + hex_length + 1;

    return value.size() == database_id_offset + database_id_length
           && value.rfind(prefix, 0) == 0
           && value[prefix.size() + hex_length] == '-'
           && std::all_of(value.begin() + prefix.size(),
                          value.begin() + prefix.size() + hex_length,
                          is_lower_hex)
           && std::all_of(value.begin() + database_id_offset, value.end(), is_database_id_char);
}

ParseResult make_error(uint16_t status, ErrorCode code, std::string message)
{
    ParseResult rval;
    rval.status = http::ParseStatus::ERROR;
    rval.http_status = status;
    rval.error_code = code;
    rval.error = std::move(message);
    return rval;
}

bool header_too_large(std::string_view buffer, size_t max_header_size)
{
    auto header_end = buffer.find("\r\n\r\n");
    return header_end == std::string_view::npos
           ? buffer.size() > max_header_size
           : header_end > max_header_size;
}

bool extract_api_key_hash(const http::ParsedRequest& request,
                          size_t max_api_key_hash_len,
                          std::string* api_key_hash,
                          ParseResult* error)
{
    auto it = request.headers.find("authorization");
    if (it == request.headers.end())
    {
        *error = make_error(401, ErrorCode::INVALID_API_KEY, "missing api key hash");
        return false;
    }

    constexpr std::string_view prefix = "Token ";
    if (it->second.rfind(prefix, 0) != 0)
    {
        *error = make_error(401, ErrorCode::INVALID_API_KEY, "invalid api key scheme");
        return false;
    }

    auto token = std::string_view(it->second).substr(prefix.size());
    if (token.empty())
    {
        *error = make_error(401, ErrorCode::INVALID_API_KEY, "empty api key hash");
        return false;
    }

    if (token.size() > max_api_key_hash_len || !is_valid_api_key_hash(token))
    {
        *error = make_error(401, ErrorCode::INVALID_API_KEY, "invalid api key hash");
        return false;
    }

    *api_key_hash = std::string(token);
    return true;
}
}

ParseResult parse_mem0_request(std::string_view buffer, const ParserLimits& limits)
{
    if (header_too_large(buffer, limits.max_header_size))
    {
        return make_error(400, ErrorCode::MALFORMED_HTTP_REQUEST, "headers too large");
    }

    auto parsed = http::parse_http_request(buffer, limits.max_body_size);
    ParseResult rval;
    rval.status = parsed.status;
    rval.bytes_consumed = parsed.bytes_consumed;
    rval.error = parsed.error;

    if (parsed.status == http::ParseStatus::INCOMPLETE)
    {
        return rval;
    }

    if (parsed.status == http::ParseStatus::ERROR)
    {
        rval.http_status = 400;
        rval.error_code = parsed.error == "invalid content-length"
            ? ErrorCode::INVALID_REQUEST_BODY
            : ErrorCode::MALFORMED_HTTP_REQUEST;
        return rval;
    }

    std::string body_error;
    if (!validate_body(parsed.request->method, parsed.request->body, &body_error))
    {
        return make_error(400, ErrorCode::INVALID_REQUEST_BODY, std::move(body_error));
    }

    std::string api_key_hash;
    ParseResult api_error;
    if (!extract_api_key_hash(*parsed.request, limits.max_api_key_hash_len, &api_key_hash, &api_error))
    {
        return api_error;
    }

    ParsedMem0Request request;
    request.request = std::move(*parsed.request);
    request.request.headers.erase("authorization");
    request.api_key_hash = std::move(api_key_hash);

    rval.request = std::move(request);
    return rval;
}

bool validate_body(std::string_view method, std::string_view body, std::string* error_out)
{
    if (method == "GET" || method == "DELETE")
    {
        if (!body.empty())
        {
            *error_out = "request body is not supported";
            return false;
        }
        return true;
    }

    if (method == "POST" || method == "PUT")
    {
        if (body.empty())
        {
            return true;
        }

        mxb::Json json;
        if (!json.load_string(std::string(body)) || json.type() != mxb::Json::Type::OBJECT)
        {
            *error_out = "request body must be a JSON object";
            return false;
        }
        return true;
    }

    return true;
}

RequestEnvelope build_envelope(uint64_t request_id, const ParsedMem0Request& parsed)
{
    RequestEnvelope envelope;
    envelope.request_id = request_id;
    envelope.method = parsed.request.method;
    envelope.path = parsed.request.path;
    envelope.query_params = parsed.request.query_params;
    envelope.headers = parsed.request.headers;
    envelope.trace_context = maxscale::otel::extract_trace_context(parsed.request.headers);
    envelope.body = parsed.request.body;
    envelope.api_key_hash = parsed.api_key_hash;
    envelope.keep_alive = parsed.request.keep_alive;
    return envelope;
}
}
