#include "mem0protocol.hh"

#include "mem0_http_response.hh"
#include "mem0clientconnection.hh"

#include <maxbase/format.hh>
#include <maxbase/log.hh>
#include <maxscale/listener.hh>
#include <maxscale/modinfo.hh>

namespace
{
constexpr const char MODULE_NAME[] = "mem0protocol";
mxs::config::Specification s_spec(MODULE_NAME, mxs::config::Specification::PROTOCOL, MODULE_NAME);

mxs::config::ParamSize s_max_body_size(&s_spec,
                                        "max_body_size",
                                        "Maximum mem0 request body size.",
                                        16 * 1024 * 1024);

mxs::config::ParamSize s_max_header_size(&s_spec,
                                          "max_header_size",
                                          "Maximum mem0 HTTP header size.",
                                          64 * 1024);

mxs::config::ParamSize s_api_key_hash_max_length(&s_spec,
                                                  "api_key_hash_max_length",
                                                  "Maximum API key hash length accepted by mem0protocol.",
                                                  512);
mxs::config::ParamAlias s_api_key_max_length(&s_spec, "api_key_max_length", &s_api_key_hash_max_length);
}

Mem0ProtocolModule::Config::Config(const std::string& name)
    : Configuration(name, &s_spec)
    , max_body_size(this, &s_max_body_size)
    , max_header_size(this, &s_max_header_size)
    , api_key_hash_max_length(this, &s_api_key_hash_max_length)
{
}

Mem0ProtocolModule::Mem0ProtocolModule(const std::string& name)
    : m_config(name)
{
}

Mem0ProtocolModule* Mem0ProtocolModule::create(const std::string& name, mxs::Listener* listener)
{
    if (!listener || !listener->ssl_config().enabled)
    {
        MXB_ERROR("mem0protocol requires HTTPS. Configure listener '%s' with ssl=true, ssl_key and ssl_cert.",
                  listener ? listener->name() : name.c_str());
        return nullptr;
    }

    return new Mem0ProtocolModule(name);
}

mxs::config::Configuration& Mem0ProtocolModule::getConfiguration()
{
    return m_config;
}

std::unique_ptr<mxs::ClientConnection>
Mem0ProtocolModule::create_client_protocol(MXS_SESSION* session, mxs::Component* component)
{
    mem0::protocol::ParserLimits limits;
    limits.max_body_size = m_config.max_body_size.get();
    limits.max_header_size = m_config.max_header_size.get();
    limits.max_api_key_hash_len = m_config.api_key_hash_max_length.get();
    return std::make_unique<Mem0ClientConnection>(session, component, limits);
}

std::string Mem0ProtocolModule::auth_default() const
{
    return "";
}

GWBUF Mem0ProtocolModule::make_error(int, const std::string&, const std::string& message) const
{
    mem0::protocol::ResponseEnvelope response;
    response.status = 500;
    response.body = message;
    response.close_connection = true;
    return mem0::protocol::build_http_response(response, false);
}

std::string_view Mem0ProtocolModule::get_sql(const GWBUF&) const
{
    return {};
}

std::string Mem0ProtocolModule::describe(const GWBUF& packet, int) const
{
    if (auto request = mem0::protocol::get_request_info(packet))
    {
        const auto& envelope = request->envelope();
        return mxb::cat(envelope.method, " ", envelope.path);
    }

    if (auto response = mem0::protocol::get_response_info(packet))
    {
        return mxb::cat("mem0 HTTP ", std::to_string(response->envelope().status));
    }

    return packet.length() ? "mem0protocol-packet" : "empty-mem0protocol-packet";
}

std::string Mem0ProtocolModule::name() const
{
    return MODULE_NAME;
}

std::string Mem0ProtocolModule::protocol_name() const
{
    return MODULE_NAME;
}

uint64_t Mem0ProtocolModule::capabilities() const
{
    return 0;
}

extern "C" MXS_MODULE* MXS_CREATE_MODULE()
{
    static MXS_MODULE info =
    {
        mxs::MODULE_INFO_VERSION,
        MODULE_NAME,
        mxs::ModuleType::PROTOCOL,
        mxs::ModuleStatus::EXPERIMENTAL,
        MXS_PROTOCOL_VERSION,
        "mem0 platform HTTP client protocol",
        "V1.0.0",
        MXS_NO_MODULE_CAPABILITIES,
        &mxs::ProtocolApiGenerator<Mem0ProtocolModule>::s_api,
        nullptr,
        nullptr,
        nullptr,
        nullptr,
        &s_spec,
    };

    return &info;
}
