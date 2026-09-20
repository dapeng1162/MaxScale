#include "mem0wrap_router.hh"

#include "mem0wrap_backend_pool.hh"
#include "mem0wrap_session.hh"

#include <maxbase/string.hh>
#include <maxscale/config.hh>
#include <maxscale/modinfo.hh>
#include <maxscale/modulecmd.hh>
#include <maxscale/secrets.hh>
#include <maxscale/service.hh>

#include <limits>
#include <unistd.h>

using namespace std::chrono_literals;

namespace
{
constexpr const char MODULE_NAME[] = "mem0wrap";
mxs::config::Specification s_spec(MODULE_NAME, mxs::config::Specification::ROUTER);
mem0wrap::TopologyParam s_topology(&s_spec,
                                   "topology",
                                   "Mem0 shard topology. Use a comma-separated include-section list in "
                                   "static configuration or a shard-centric JSON object at runtime.");

#ifndef MEM0WRAP_DEFAULT_WORKER_SCRIPT
#define MEM0WRAP_DEFAULT_WORKER_SCRIPT ""
#endif

#ifndef MEM0WRAP_MEM0_SOURCE_DIR
#define MEM0WRAP_MEM0_SOURCE_DIR ""
#endif

bool file_exists(const std::string& path)
{
    return !path.empty() && access(path.c_str(), F_OK) == 0;
}

std::string join_path(std::string_view dir, std::string_view name)
{
    auto rval = std::string(dir);
    if (!rval.empty() && rval.back() != '/')
    {
        rval.push_back('/');
    }
    rval.append(name);
    return rval;
}

json_t* backend_pool_to_json(const mem0wrap::BackendPoolStats& stats)
{
    auto* root = json_object();
    json_object_set_new(root, "worker_running", json_boolean(stats.worker_running));
    json_object_set_new(root, "worker_id", json_integer(stats.worker_id));
    json_object_set_new(root, "pending_submits", json_integer(stats.pending_submits));
    json_object_set_new(root, "active_requests", json_integer(stats.active_requests));
    json_object_set_new(root, "total_backends", json_integer(stats.total_backends));
    json_object_set_new(root, "idle_backends", json_integer(stats.idle_backends));
    json_object_set_new(root, "max_backends_per_endpoint", json_integer(stats.max_backends_per_endpoint));
    json_object_set_new(root, "max_backends", json_integer(stats.max_backends));
    json_object_set_new(root, "idle_timeout_seconds", json_integer(stats.idle_timeout.count()));
    json_object_set_new(root, "request_timeout_seconds", json_integer(stats.request_timeout.count()));
    json_object_set_new(root, "backend_starts", json_integer(stats.backend_starts));
    json_object_set_new(root, "backend_failures", json_integer(stats.backend_failures));
    json_object_set_new(root, "backend_recycles", json_integer(stats.backend_recycles));
    json_object_set_new(root, "backend_cancellations", json_integer(stats.backend_cancellations));
    json_object_set_new(root, "backend_health_failures", json_integer(stats.backend_health_failures));
    json_object_set_new(root, "pending_submit_rejects", json_integer(stats.pending_submit_rejects));
    return root;
}

bool topology_command(const MODULECMD_ARG* argv, json_t** output)
{
    mxb_assert(argv->argc == 1 && MODULECMD_GET_TYPE(&argv->argv[0].type) == MODULECMD_ARG_SERVICE);

    auto* service = argv->argv[0].value.service;
    if (std::string_view(service->router_name()) != MODULE_NAME)
    {
        MXB_ERROR("Service '%s' uses router '%s', not '%s'.",
                  service->name(), service->router_name(), MODULE_NAME);
        return false;
    }

    auto* router = static_cast<mem0wrap::Router*>(service->router());
    *output = mem0wrap::topology_mapping_to_json(*router->topology().get_ref());
    return true;
}
}

namespace mem0wrap
{
mxs::config::ParamString Router::Config::s_backend_user(
    &s_spec, "backend_user", "Broker PostgreSQL username used by mem0wrap worker connections", "");
mxs::config::ParamPassword Router::Config::s_backend_password(
    &s_spec, "backend_password", "Broker PostgreSQL password used by mem0wrap worker connections", "");
mxs::config::ParamString Router::Config::s_worker_python(
    &s_spec, "worker_python", "Python executable used to start the mem0wrap worker", "python3");
mxs::config::ParamString Router::Config::s_worker_script(
    &s_spec, "worker_script", "Path to the mem0wrap worker script", "");
mxs::config::ParamString Router::Config::s_mem0_source_dir(
    &s_spec, "mem0_source_dir", "Path to the extracted vendored mem0 Python source", "");
mxs::config::ParamString Router::Config::s_llm_base_url(
    &s_spec, "llm_base_url", "OpenAI-compatible base URL for mem0 LLM requests", "");
mxs::config::ParamPassword Router::Config::s_llm_api_key(
    &s_spec, "llm_api_key", "API key for mem0 LLM requests", "");
mxs::config::ParamString Router::Config::s_llm_model(
    &s_spec, "llm_model", "Model id for mem0 LLM requests", "");
mxs::config::ParamString Router::Config::s_embedding_base_url(
    &s_spec, "embedding_base_url", "OpenAI-compatible base URL for mem0 embedding requests", "");
mxs::config::ParamPassword Router::Config::s_embedding_api_key(
    &s_spec, "embedding_api_key", "API key for mem0 embedding requests", "");
mxs::config::ParamString Router::Config::s_embedding_model(
    &s_spec, "embedding_model", "Model id for mem0 embedding requests", "");
mxs::config::ParamCount Router::Config::s_embedding_dimensions(
    &s_spec, "embedding_dimensions", "Embedding vector dimensions for mem0 storage", 1536, 1,
    std::numeric_limits<int64_t>::max());
mxs::config::ParamBool Router::Config::s_enable_graph(
    &s_spec, "enable_graph", "Enable mem0 graph-compatible sidecar behavior", false);
mxs::config::ParamCount Router::Config::s_backend_pool_max_queue(
    &s_spec, "backend_pool_max_queue", "Deprecated and ignored; mem0wrap no longer queues backend pool requests",
    128, 0, std::numeric_limits<int64_t>::max(), mxs::config::Param::AT_RUNTIME);
mxs::config::ParamCount Router::Config::s_backend_pool_max_backends_per_endpoint(
    &s_spec, "backend_pool_max_backends_per_endpoint",
    "Maximum cached mem0wrap backend workers per address:port endpoint",
    50, 1, std::numeric_limits<int64_t>::max(), mxs::config::Param::AT_RUNTIME);
mxs::config::ParamCount Router::Config::s_backend_pool_max_backends(
    &s_spec, "backend_pool_max_backends", "Maximum cached mem0wrap backend workers for the service",
    200, 1, std::numeric_limits<int64_t>::max(), mxs::config::Param::AT_RUNTIME);
mxs::config::ParamSeconds Router::Config::s_backend_pool_idle_timeout(
    &s_spec, "backend_pool_idle_timeout",
    "How long an idle mem0wrap backend worker is kept in the service pool; 0s disables idle caching",
    300s, mxs::config::Param::AT_RUNTIME);
mxs::config::ParamSeconds Router::Config::s_backend_request_timeout(
    &s_spec, "backend_request_timeout",
    "Maximum time a mem0wrap worker request may stay active; 0s disables request timeout",
    120s, mxs::config::Param::AT_RUNTIME);

Router::Config::Config(const std::string& name)
    : mxs::config::Configuration(name, &s_spec)
{
    add_native(&Config::m_v, &s_topology);
    add_native(&Config::m_config_v, &Values::backend_user, &s_backend_user);
    add_native(&Config::m_config_v, &Values::backend_password, &s_backend_password);
    add_native(&Config::m_config_v, &Values::worker_python, &s_worker_python);
    add_native(&Config::m_config_v, &Values::worker_script, &s_worker_script);
    add_native(&Config::m_config_v, &Values::mem0_source_dir, &s_mem0_source_dir);
    add_native(&Config::m_config_v, &Values::llm_base_url, &s_llm_base_url);
    add_native(&Config::m_config_v, &Values::llm_api_key, &s_llm_api_key);
    add_native(&Config::m_config_v, &Values::llm_model, &s_llm_model);
    add_native(&Config::m_config_v, &Values::embedding_base_url, &s_embedding_base_url);
    add_native(&Config::m_config_v, &Values::embedding_api_key, &s_embedding_api_key);
    add_native(&Config::m_config_v, &Values::embedding_model, &s_embedding_model);
    add_native(&Config::m_config_v, &Values::embedding_dimensions, &s_embedding_dimensions);
    add_native(&Config::m_config_v, &Values::enable_graph, &s_enable_graph);
    add_native(&Config::m_config_v, &Values::backend_pool_max_queue, &s_backend_pool_max_queue);
    add_native(&Config::m_config_v,
               &Values::backend_pool_max_backends_per_endpoint,
               &s_backend_pool_max_backends_per_endpoint);
    add_native(&Config::m_config_v, &Values::backend_pool_max_backends, &s_backend_pool_max_backends);
    add_native(&Config::m_config_v, &Values::backend_pool_idle_timeout, &s_backend_pool_idle_timeout);
    add_native(&Config::m_config_v, &Values::backend_request_timeout, &s_backend_request_timeout);
}

bool Router::Config::post_configure(const std::map<std::string, mxs::ConfigParameters>& nested_params)
{
    if (!nested_params.empty())
    {
        return mxs::config::Configuration::post_configure(nested_params);
    }

    m_topology.assign(m_v);
    m_values.assign(m_config_v);
    return true;
}

Router::Router(SERVICE* service)
    : m_service(service)
    , m_config(service->name())
    , m_backend_pool(std::make_unique<BackendPool>(service->name()))
{
    m_backend_pool->start();
}

Router::~Router() = default;

Router* Router::create(SERVICE* service)
{
    return new Router(service);
}

std::shared_ptr<mxs::RouterSession> Router::newSession(MXS_SESSION* session, const mxs::Endpoints& endpoints)
{
    static_cast<void>(endpoints);
    return std::make_shared<Session>(session, *this);
}

json_t* Router::diagnostics() const
{
    auto topology_ref = m_config.topology().get_ref();
    auto* root = json_object();
    json_object_set_new(root, "mode", json_string("native_process"));
    json_object_set_new(root, "topology_generation", json_integer(topology_ref->generation));
    json_object_set_new(root, "shards", json_integer(topology_ref->shards.size()));
    json_object_set_new(root, "backend_pool", backend_pool_to_json(m_backend_pool->stats()));
    json_object_set_new(root, "request_stats", m_request_stats.to_json());
    return root;
}

uint64_t Router::getCapabilities() const
{
    return RCAP_TYPE_RUNTIME_CONFIG;
}

mxs::config::Configuration& Router::getConfiguration()
{
    return m_config;
}

std::set<std::string> Router::protocols() const
{
    return {"mem0protocol"};
}

const mxs::WorkerGlobal<TopologySnapshot>& Router::topology() const
{
    return m_config.topology();
}

const mxs::WorkerGlobal<Router::Config::Values>& Router::config() const
{
    return m_config.values();
}

RequestStats& Router::request_stats()
{
    return m_request_stats;
}

BackendPool& Router::backend_pool()
{
    return *m_backend_pool;
}

std::string Router::worker_script_path() const
{
    const auto& cnf = *config().get_ref();
    if (!cnf.worker_script.empty())
    {
        return cnf.worker_script;
    }

    if (file_exists(MEM0WRAP_DEFAULT_WORKER_SCRIPT))
    {
        return MEM0WRAP_DEFAULT_WORKER_SCRIPT;
    }

    return join_path(mxs::execdir(), "maxscale-mem0wrap-worker");
}

std::string Router::mem0_source_dir() const
{
    const auto& cnf = *config().get_ref();
    if (!cnf.mem0_source_dir.empty())
    {
        return cnf.mem0_source_dir;
    }

    if (file_exists(MEM0WRAP_MEM0_SOURCE_DIR))
    {
        return MEM0WRAP_MEM0_SOURCE_DIR;
    }

    return join_path(mxs::sharedir(), "mem0wrap/mem0-2.0.1");
}
}

extern "C" MXS_MODULE* MXS_CREATE_MODULE()
{
    static modulecmd_arg_type_t topology_args[] =
    {
        {MODULECMD_ARG_SERVICE | MODULECMD_ARG_NAME_MATCHES_DOMAIN, "Mem0wrap service"},
    };

    modulecmd_register_command(MODULE_NAME, "topology", MODULECMD_TYPE_PASSIVE,
                               topology_command, 1, topology_args,
                               "Show mem0wrap topology mapping.");

    static MXS_MODULE info =
    {
        mxs::MODULE_INFO_VERSION,
        MODULE_NAME,
        mxs::ModuleType::ROUTER,
        mxs::ModuleStatus::EXPERIMENTAL,
        MXS_ROUTER_VERSION,
        "mem0 native-process wrapper router scaffold",
        "V1.0.0",
        RCAP_TYPE_RUNTIME_CONFIG,
        &mxs::RouterApi<mem0wrap::Router>::s_api,
        nullptr,
        nullptr,
        nullptr,
        nullptr,
    };

    info.specification = &s_spec;
    return &info;
}
