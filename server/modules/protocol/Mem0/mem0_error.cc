#include "mem0_error.hh"

#include <jansson.h>

namespace mem0::protocol
{
namespace
{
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
}

std::string error_body(ErrorCode code, std::string_view message)
{
    auto* root = json_object();
    json_object_set_new(root, "error_code", json_integer(static_cast<int>(code)));
    json_object_set_new(root, "error", json_stringn(message.data(), message.size()));
    return dump_json(root);
}

std::string sdk_detail_body(std::string_view message)
{
    auto* root = json_object();
    json_object_set_new(root, "detail", json_stringn(message.data(), message.size()));
    return dump_json(root);
}
}
