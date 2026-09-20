#pragma once

#include "mem0_http_parser.hh"

#include <maxscale/config2.hh>
#include <maxscale/protocol2.hh>

class Mem0ProtocolModule final : public mxs::ProtocolModule
{
public:
    class Config final : public mxs::config::Configuration
    {
    public:
        explicit Config(const std::string& name);

        mxs::config::Size max_body_size;
        mxs::config::Size max_header_size;
        mxs::config::Size api_key_hash_max_length;
    };

    explicit Mem0ProtocolModule(const std::string& name);

    static Mem0ProtocolModule* create(const std::string& name, mxs::Listener* listener);

    mxs::config::Configuration& getConfiguration() override;
    std::unique_ptr<mxs::ClientConnection>
    create_client_protocol(MXS_SESSION* session, mxs::Component* component) override;

    std::string      auth_default() const override;
    GWBUF            make_error(int errnum, const std::string& sqlstate, const std::string& message) const override;
    std::string_view get_sql(const GWBUF& packet) const override;
    std::string      describe(const GWBUF& packet, int body_max_len = 1000) const override;
    std::string      name() const override;
    std::string      protocol_name() const override;
    uint64_t         capabilities() const override;

private:
    Config m_config;
};
