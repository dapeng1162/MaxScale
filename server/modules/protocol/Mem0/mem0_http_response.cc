#include "mem0_http_response.hh"

#include <jansson.h>

#include <cstdlib>
#include <sstream>
#include <string>

namespace mem0::protocol
{
namespace
{
std::string_view reason_phrase(uint16_t status)
{
    switch (status)
    {
    case 200:
        return "OK";
    case 400:
        return "Bad Request";
    case 401:
        return "Unauthorized";
    case 405:
        return "Method Not Allowed";
    case 409:
        return "Conflict";
    case 500:
        return "Internal Server Error";
    case 502:
        return "Bad Gateway";
    case 503:
        return "Service Unavailable";
    case 504:
        return "Gateway Timeout";
    default:
        return "Internal Server Error";
    }
}

std::string dump_json(json_t* root)
{
    std::string rval;
    if (char* raw = json_dumps(root, JSON_COMPACT))
    {
        rval = raw;
        free(raw);
    }
    json_decref(root);
    return rval;
}

std::string fallback_error_body(uint64_t request_id)
{
    auto* root = json_object();
    json_object_set_new(root, "error", json_string("mem0_error"));
    json_object_set_new(root, "message", json_string("failed to serialize error response"));
    json_object_set_new(root, "request_id", json_integer(static_cast<json_int_t>(request_id)));
    return dump_json(root);
}

std::string error_body_with_request_id(const ResponseEnvelope& response)
{
    json_error_t error;
    auto* root = json_loadb(response.body.data(), response.body.size(), 0, &error);

    if (!json_is_object(root))
    {
        json_decref(root);
        root = json_object();
        json_object_set_new(root, "error", json_string("mem0_error"));
        json_object_set_new(root, "message", json_stringn(response.body.data(), response.body.size()));
    }

    json_object_set_new(root, "request_id", json_integer(static_cast<json_int_t>(response.request_id)));

    auto rval = dump_json(root);
    return rval.empty() ? fallback_error_body(response.request_id) : rval;
}
}

GWBUF build_http_response(const ResponseEnvelope& response, bool keep_alive)
{
    auto body = response.status >= 400 ? error_body_with_request_id(response) : response.body;
    auto content_type = std::string("application/json");
    if (response.status < 400)
    {
        if (auto it = response.headers.find("content-type"); it != response.headers.end())
        {
            content_type = it->second;
        }
    }

    std::ostringstream out;
    out << "HTTP/1.1 " << response.status << ' ' << reason_phrase(response.status) << "\r\n"
        << "Content-Type: " << content_type << "\r\n"
        << "Content-Length: " << body.size() << "\r\n";

    for (const auto& [key, value] : response.headers)
    {
        if (key != "content-type")
        {
            out << key << ": " << value << "\r\n";
        }
    }

    out << "Connection: " << (keep_alive && !response.close_connection ? "keep-alive" : "close") << "\r\n"
        << "\r\n"
        << body;

    auto raw = out.str();
    return GWBUF(reinterpret_cast<const uint8_t*>(raw.data()), raw.size());
}
}
