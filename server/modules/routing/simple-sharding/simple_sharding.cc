#include "simple_sharding.hh"

#include "simple_sharding_select.hh"

#include <maxbase/atomic.hh>
#include <maxscale/log.hh>
#include <maxscale/modinfo.hh>
#include <maxscale/protocol/postgresql/module_names.hh>
#include <maxscale/service.hh>
#include <maxscale/session.hh>

#include <utility>

#undef MXB_MODULE_NAME
#include "pgprotocoldata.hh"
#undef MXB_MODULE_NAME
#define MXB_MODULE_NAME "simple-sharding"

namespace simple_sharding
{
mxs::config::Specification Router::Config::s_specification(MXB_MODULE_NAME, mxs::config::Specification::ROUTER);

mxs::shardtopology::TopologyParam Router::Config::s_topology(
    &s_specification,
    "topology",
    "Shard topology. Use a comma-separated include-section list in static configuration "
    "or a shard-centric JSON object at runtime.");

namespace
{
void log_selection_failure(const MXS_SESSION& session,
                           std::string_view database,
                           const SelectionResult& result)
{
    MXB_ERROR("Failed to create simple-sharding session for user '%s' and database '%.*s': "
              "%s (%s)",
              session.user().c_str(),
              static_cast<int>(database.size()),
              database.data(),
              result.message.c_str(),
              selection_status_string(result.status));
}
}

Router::Config::Config(const std::string& name)
    : mxs::config::Configuration(name, &s_specification)
{
    add_native(&Config::m_topology_v, &s_topology);
}

void Router::Config::populate(MXS_MODULE& module)
{
    module.specification = &s_specification;
}

bool Router::Config::post_configure(const std::map<std::string, mxs::ConfigParameters>& nested_params)
{
    if (!nested_params.empty())
    {
        return mxs::config::Configuration::post_configure(nested_params);
    }

    m_topology.assign(m_topology_v);
    return true;
}

Router::Router(SERVICE* service)
    : m_config(service->name())
{
}

Router* Router::create(SERVICE* service)
{
    return new Router(service);
}

std::shared_ptr<mxs::RouterSession>
Router::newSession(MXS_SESSION* session, const mxs::Endpoints& endpoints)
{
    const auto* protocol_data = static_cast<const PgProtocolData*>(session->protocol_data());
    if (!protocol_data)
    {
        MXB_ERROR("Failed to create simple-sharding session: PostgreSQL protocol data is not available");
        return nullptr;
    }

    auto topology_ref = m_config.topology().get_ref();
    const auto& database = protocol_data->default_db();
    auto selection = select_endpoint(*topology_ref, session->user(), database, endpoints);

    if (selection.status != SelectionStatus::OK)
    {
        log_selection_failure(*session, database, selection);
        return nullptr;
    }

    if (!selection.endpoint->connect())
    {
        MXB_ERROR("Failed to create simple-sharding session for user '%s': "
                  "could not connect to server '%s'",
                  session->user().c_str(),
                  selection.endpoint->target()->name());
        return nullptr;
    }

    mxb::atomic::add(&m_stats.n_sessions, 1, mxb::atomic::RELAXED);
    MXB_INFO("Created simple-sharding session for user '%s', shard '%s', server '%s'",
             session->user().c_str(),
             selection.route.shard_id.c_str(),
             selection.endpoint->target()->name());

    return std::make_shared<Session>(this, session, selection.endpoint, selection.route.shard_id);
}

json_t* Router::diagnostics() const
{
    auto topology_ref = m_config.topology().get_ref();
    auto* root = json_object();
    json_object_set_new(root, "sessions", json_integer(m_stats.n_sessions));
    json_object_set_new(root, "queries", json_integer(m_stats.n_queries));
    json_object_set_new(root, "topology_generation", json_integer(topology_ref->generation));
    json_object_set_new(root, "shards", json_integer(topology_ref->shards.size()));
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
    return {MXS_POSTGRESQL_PROTOCOL_NAME};
}

const mxs::WorkerGlobal<mxs::shardtopology::TopologySnapshot>& Router::topology() const
{
    return m_config.topology();
}

Stats& Router::stats()
{
    return m_stats;
}

Session::Session(Router* router,
                 MXS_SESSION* session,
                 mxs::Endpoint* backend,
                 std::string shard_id)
    : mxs::RouterSession(session)
    , m_router(router)
    , m_backend(backend)
    , m_shard_id(std::move(shard_id))
{
}

bool Session::routeQuery(GWBUF&& packet)
{
    if (!connection_is_valid())
    {
        MXB_ERROR("Failed to route simple-sharding session for shard '%s': "
                  "server '%s' is no longer a running master",
                  m_shard_id.c_str(),
                  m_backend->target()->name());
        return false;
    }

    mxb::atomic::add(&m_router->stats().n_queries, 1, mxb::atomic::RELAXED);
    MXB_INFO("Routed simple-sharding packet to '%s': %s",
             m_backend->target()->name(),
             protocol().describe(packet).c_str());
    return m_backend->routeQuery(std::move(packet));
}

bool Session::clientReply(GWBUF&& packet, const mxs::ReplyRoute& down, const mxs::Reply& reply)
{
    return RouterSession::clientReply(std::move(packet), down, reply);
}

bool Session::handleError(mxs::ErrorType type,
                          const std::string& message,
                          mxs::Endpoint* problem,
                          const mxs::Reply& reply)
{
    static_cast<void>(type);
    static_cast<void>(reply);
    MXB_ERROR("simple-sharding backend '%s' failed: %s",
              problem ? problem->target()->name() : "<unknown>",
              message.c_str());
    return false;
}

bool Session::connection_is_valid() const
{
    auto* target = m_backend->target();
    return m_backend->is_open() && target->is_running() && target->is_master();
}
}

extern "C" MXB_API MXS_MODULE* MXS_CREATE_MODULE()
{
    static MXS_MODULE info =
    {
        mxs::MODULE_INFO_VERSION,
        MXB_MODULE_NAME,
        mxs::ModuleType::ROUTER,
        mxs::ModuleStatus::EXPERIMENTAL,
        MXS_ROUTER_VERSION,
        "PostgreSQL tenant sharding router with fixed backend session routing",
        "V1.0.0",
        RCAP_TYPE_RUNTIME_CONFIG,
        &mxs::RouterApi<simple_sharding::Router>::s_api,
        nullptr,
        nullptr,
        nullptr,
        nullptr,
    };

    simple_sharding::Router::Config::populate(info);
    return &info;
}
