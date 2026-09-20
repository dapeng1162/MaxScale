#pragma once

#include <cstdint>
#include <string>
#include <string_view>

namespace mem0::protocol
{
enum class ErrorCode : uint16_t
{
    MALFORMED_HTTP_REQUEST = 1001,
    INVALID_API_KEY        = 1002,
    API_KEY_CHANGED        = 1003,
    INVALID_REQUEST_BODY   = 1004,
    REQUEST_IN_FLIGHT      = 1005,
    ROUTING_FAILED         = 1006,
    INVALID_ROUTER_REPLY   = 1007,
};

std::string error_body(ErrorCode code, std::string_view message);
std::string sdk_detail_body(std::string_view message);
}
