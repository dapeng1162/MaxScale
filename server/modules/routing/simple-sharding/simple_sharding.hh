#pragma once

#define MXB_MODULE_NAME "simple-sharding"

#include "shard_topology.hh"

#include <maxscale/config2.hh>
#include <maxscale/router.hh>
#include <maxscale/workerlocal.hh>

#include <cstdint>
#include <string>

namespace simple_sharding
{
struct Stats
{
    uint64_t n_sessions {0};
    uint64_t n_queries  {0};
};

class Router final : public mxs::Router
{
public:
    class Config final : public mxs::config::Configuration
    {
    public:
        explicit Config(const std::string& name);

        static void populate(MXS_MODULE& module);

        const mxs::WorkerGlobal<mxs::shardtopology::TopologySnapshot>& topology() const
        {
            return m_topology;
        }

    private:
        bool post_configure(const std::map<std::string, mxs::ConfigParameters>& nested_params) override;

        static mxs::config::Specification s_specification;
        static mxs::shardtopology::TopologyParam    s_topology;

        mxs::shardtopology::TopologySnapshot                    m_topology_v;
        mxs::WorkerGlobal<mxs::shardtopology::TopologySnapshot> m_topology;
    };

    explicit Router(SERVICE* service);

    static Router* create(SERVICE* service);

    std::shared_ptr<mxs::RouterSession>
    newSession(MXS_SESSION* session, const mxs::Endpoints& endpoints) override;

    json_t* diagnostics() const override;
    uint64_t getCapabilities() const override;
    mxs::config::Configuration& getConfiguration() override;
    std::set<std::string> protocols() const override;

    const mxs::WorkerGlobal<mxs::shardtopology::TopologySnapshot>& topology() const;
    Stats& stats();

private:
    Config m_config;
    Stats  m_stats;
};

class Session final : public mxs::RouterSession
{
public:
    Session(Router* router,
            MXS_SESSION* session,
            mxs::Endpoint* backend,
            std::string shard_id);

    bool routeQuery(GWBUF&& packet) override;
    bool clientReply(GWBUF&& packet, const mxs::ReplyRoute& down, const mxs::Reply& reply) override;
    bool handleError(mxs::ErrorType type,
                     const std::string& message,
                     mxs::Endpoint* problem,
                     const mxs::Reply& reply) override;

private:
    bool connection_is_valid() const;

    Router*        m_router {nullptr};
    mxs::Endpoint* m_backend {nullptr};     // Single backend selected during session setup.
    std::string    m_shard_id;
};
}
