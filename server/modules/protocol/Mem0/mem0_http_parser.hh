#pragma once

#include "mem0_error.hh"
#include "mem0_protocol_info.hh"

#include <native_http/native_http.hh>

#include <optional>
#include <string>
#include <string_view>

namespace mem0::protocol
{
namespace http = mxs::native_http;

struct ParserLimits
{
    size_t max_header_size       {64 * 1024};
    size_t max_body_size         {16 * 1024 * 1024};
    size_t max_api_key_hash_len  {512};
};

struct ParsedMem0Request
{
    http::ParsedRequest request;
    std::string         api_key_hash;
};

struct ParseResult
{
    http::ParseStatus                status {http::ParseStatus::INCOMPLETE};
    size_t                           bytes_consumed {0};
    std::optional<ParsedMem0Request> request;
    uint16_t                         http_status {400};
    ErrorCode                        error_code {ErrorCode::MALFORMED_HTTP_REQUEST};
    std::string                      error;
};

ParseResult parse_mem0_request(std::string_view buffer, const ParserLimits& limits);
bool validate_body(std::string_view method, std::string_view body, std::string* error_out);
RequestEnvelope build_envelope(uint64_t request_id, const ParsedMem0Request& parsed);
}
