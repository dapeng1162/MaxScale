#pragma once

#include "mem0wrap_topology.hh"
#include "mem0wrap_stats.hh"

#include <maxscale/config2.hh>
#include <maxscale/router.hh>
#include <maxscale/workerlocal.hh>

#include <chrono>
#include <memory>

namespace mem0wrap
{
class BackendPool;

class Router final : public mxs::Router
{
public:
    class Config final : public mxs::config::Configuration
    {
    public:
        explicit Config(const std::string& name);

        struct Values
        {
            std::string          backend_user;
            std::string          backend_password;
            std::string          worker_python {"python3"};
            std::string          worker_script;
            std::string          mem0_source_dir;
            std::string          llm_base_url;
            std::string          llm_api_key;
            std::string          llm_model;
            std::string          embedding_base_url;
            std::string          embedding_api_key;
            std::string          embedding_model;
            int64_t              embedding_dimensions {1536};
            bool                 enable_graph {false};
            int64_t              backend_pool_max_queue {128};
            int64_t              backend_pool_max_backends_per_endpoint {50};
            int64_t              backend_pool_max_backends {200};
            std::chrono::seconds backend_pool_idle_timeout {std::chrono::seconds(300)};
            std::chrono::seconds backend_request_timeout {std::chrono::seconds(120)};
        };

        const mxs::WorkerGlobal<TopologySnapshot>& topology() const
        {
            return m_topology;
        }

        const mxs::WorkerGlobal<Values>& values() const
        {
            return m_values;
        }

    private:
        bool post_configure(const std::map<std::string, mxs::ConfigParameters>& nested_params) override;

        static mxs::config::ParamString   s_backend_user;
        static mxs::config::ParamPassword s_backend_password;
        static mxs::config::ParamString   s_worker_python;
        static mxs::config::ParamString   s_worker_script;
        static mxs::config::ParamString   s_mem0_source_dir;
        static mxs::config::ParamString   s_llm_base_url;
        static mxs::config::ParamPassword s_llm_api_key;
        static mxs::config::ParamString   s_llm_model;
        static mxs::config::ParamString   s_embedding_base_url;
        static mxs::config::ParamPassword s_embedding_api_key;
        static mxs::config::ParamString   s_embedding_model;
        static mxs::config::ParamCount    s_embedding_dimensions;
        static mxs::config::ParamBool     s_enable_graph;
        static mxs::config::ParamCount    s_backend_pool_max_queue;
        static mxs::config::ParamCount    s_backend_pool_max_backends_per_endpoint;
        static mxs::config::ParamCount    s_backend_pool_max_backends;
        static mxs::config::ParamSeconds  s_backend_pool_idle_timeout;
        static mxs::config::ParamSeconds  s_backend_request_timeout;

        TopologySnapshot                    m_v;
        mxs::WorkerGlobal<TopologySnapshot> m_topology;
        Values                              m_config_v;
        mxs::WorkerGlobal<Values>           m_values;
    };

    explicit Router(SERVICE* service);
    ~Router() override;

    static Router* create(SERVICE* service);

    std::shared_ptr<mxs::RouterSession>
    newSession(MXS_SESSION* session, const mxs::Endpoints& endpoints) override;

    json_t* diagnostics() const override;
    uint64_t getCapabilities() const override;
    mxs::config::Configuration& getConfiguration() override;
    std::set<std::string> protocols() const override;

    const mxs::WorkerGlobal<TopologySnapshot>& topology() const;
    const mxs::WorkerGlobal<Config::Values>& config() const;
    RequestStats& request_stats();
    BackendPool& backend_pool();
    std::string worker_script_path() const;
    std::string mem0_source_dir() const;

private:
    SERVICE*                     m_service {nullptr};       // Owning MaxScale service.
    Config                       m_config;
    RequestStats                 m_request_stats;           // Service-level request statistics.
    std::unique_ptr<BackendPool> m_backend_pool;            // Service-level Python worker pool.
};
}
