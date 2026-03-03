/*
 * Copyright (c) 2024 MariaDB plc
 *
 * Use of this software is governed by the Business Source License included
 * in the LICENSE.TXT file and at www.mariadb.com/bsl11.
 *
 * Change Date: 2027-04-10
 *
 * On the date above, in accordance with the Business Source License, use
 * of this software will be governed by version 2 or later of the General
 * Public License.
 */

#include "pgreadwritesplit.hh"
#include "pgrwsplitsession.hh"

#include <maxscale/modinfo.hh>
#include <maxscale/protocol/postgresql/module_names.hh>
#include <maxscale/service.hh>

using namespace pgrwsplit;
using namespace std::literals::chrono_literals;

mxs::config::Specification PgRWSConfig::s_specification(MXB_MODULE_NAME, mxs::config::Specification::ROUTER);

mxs::config::ParamEnum<SelectCriteria> PgRWSConfig::s_slave_selection_criteria(
    &s_specification,
    "slave_selection_criteria",
    "How to select a slave server",
    {
        {SelectCriteria::LEAST_ROUTER_CONNECTIONS, "least_router_connections"},
        {SelectCriteria::LEAST_CURRENT_OPERATIONS, "least_current_operations"},
    },
    SelectCriteria::LEAST_CURRENT_OPERATIONS,
    mxs::config::Param::AT_RUNTIME
);

mxs::config::ParamBool PgRWSConfig::s_master_accept_reads(
    &s_specification,
    "master_accept_reads",
    "Use master for reads",
    false,
    mxs::config::Param::AT_RUNTIME
);

mxs::config::ParamBool PgRWSConfig::s_master_reconnection(
    &s_specification,
    "master_reconnection",
    "Allow master reconnection",
    true,
    mxs::config::Param::AT_RUNTIME
);

mxs::config::ParamBool PgRWSConfig::s_lazy_connect(
    &s_specification,
    "lazy_connect",
    "Create connections on demand",
    false,
    mxs::config::Param::AT_RUNTIME
);

mxs::config::ParamBool PgRWSConfig::s_strict_tmp_tables(
    &s_specification,
    "strict_tmp_tables",
    "Lock to master with temporary tables",
    true,
    mxs::config::Param::AT_RUNTIME
);

mxs::config::ParamCount PgRWSConfig::s_max_slave_connections(
    &s_specification,
    "max_slave_connections",
    "Maximum number of slaves for each connection",
    255,
    1,
    255,
    mxs::config::Param::AT_RUNTIME
);

mxs::config::ParamSeconds PgRWSConfig::s_max_replication_lag(
    &s_specification,
    "max_replication_lag",
    "Maximum acceptable replication lag",
    0s,
    mxs::config::Param::AT_RUNTIME
);

PgRWSConfig::PgRWSConfig(SERVICE* service)
    : mxs::config::Configuration(service->name(), &s_specification)
    , m_service(service)
{
    add_native(&PgRWSConfig::m_v, &Values::slave_selection_criteria, &s_slave_selection_criteria);
    add_native(&PgRWSConfig::m_v, &Values::master_accept_reads, &s_master_accept_reads);
    add_native(&PgRWSConfig::m_v, &Values::master_reconnection, &s_master_reconnection);
    add_native(&PgRWSConfig::m_v, &Values::lazy_connect, &s_lazy_connect);
    add_native(&PgRWSConfig::m_v, &Values::strict_tmp_tables, &s_strict_tmp_tables);
    add_native(&PgRWSConfig::m_v, &Values::max_slave_connections, &s_max_slave_connections);
    add_native(&PgRWSConfig::m_v, &Values::max_replication_lag, &s_max_replication_lag);
}

bool PgRWSConfig::post_configure(const std::map<std::string, mxs::ConfigParameters>& nested_params)
{
    m_v.backend_select_fct = get_backend_select_function(m_v.slave_selection_criteria);
    m_values.assign(m_v);
    return true;
}

PgBackendSelectFunction PgRWSConfig::get_backend_select_function(SelectCriteria sc)
{
    switch (sc)
    {
    case SelectCriteria::LEAST_ROUTER_CONNECTIONS:
        return backend_cmp_router_conn;

    case SelectCriteria::LEAST_CURRENT_OPERATIONS:
        return backend_cmp_current_load;
    }

    mxb_assert_message(false, "incorrect use of SelectCriteria");
    return backend_cmp_current_load;
}

void PgRWSConfig::populate(MXS_MODULE& module)
{
    module.specification = &s_specification;
}

extern "C" MXB_API MXS_MODULE* MXS_CREATE_MODULE()
{
    static MXS_MODULE info = {
        mxs::MODULE_INFO_VERSION,
        MXB_MODULE_NAME,
        mxs::ModuleType::ROUTER,
        mxs::ModuleStatus::GA,
        MXS_ROUTER_VERSION,
        "PostgreSQL Read/Write Splitting Router",
        "V1.0.0",
        RCAP_TYPE_RUNTIME_CONFIG,
        &mxs::RouterApi<PgRWSplit>::s_api,
        nullptr,    // Process init
        nullptr,    // Process finish
        nullptr,    // Thread init
        nullptr,    // Thread finish
    };

    PgRWSConfig::populate(info);

    return &info;
}

PgRWSplit::PgRWSplit(SERVICE* service)
    : m_service(service)
    , m_config(service)
{
}

PgRWSplit::~PgRWSplit()
{
}

PgRWSplit* PgRWSplit::create(SERVICE* service)
{
    return new PgRWSplit(service);
}

std::shared_ptr<mxs::RouterSession>
PgRWSplit::newSession(MXS_SESSION* session, const mxs::Endpoints& endpoints)
{
    std::shared_ptr<mxs::RouterSession> rses;

    if (endpoints.empty())
    {
        MXB_ERROR("No backend servers available for pgreadwritesplit");
        return rses;
    }

    // Count masters and slaves
    size_t n_masters = 0;
    size_t n_slaves = 0;
    mxs::Endpoint* master = nullptr;

    for (auto* ep : endpoints)
    {
        if (ep->target()->is_master())
        {
            ++n_masters;
            if (!master)
            {
                master = ep;
            }
        }
        else if (ep->target()->is_slave())
        {
            ++n_slaves;
        }
    }

    if (n_masters == 0)
    {
        MXB_ERROR("No master server available for pgreadwritesplit");
        return rses;
    }

    MXB_INFO("Creating new pgreadwritesplit session: %zu masters, %zu slaves", n_masters, n_slaves);

    auto sses = std::make_shared<PgRWSplitSession>(this, session, endpoints);

    if (sses->init())
    {
        rses = sses;
        mxb::atomic::add(&m_stats.n_sessions, 1, mxb::atomic::RELAXED);
    }

    return rses;
}

json_t* PgRWSplit::diagnostics() const
{
    json_t* obj = json_object();

    json_object_set_new(obj, "sessions", json_integer(m_stats.n_sessions));
    json_object_set_new(obj, "queries", json_integer(m_stats.n_queries));
    json_object_set_new(obj, "master_queries", json_integer(m_stats.n_master));
    json_object_set_new(obj, "slave_queries", json_integer(m_stats.n_slave));
    json_object_set_new(obj, "all_queries", json_integer(m_stats.n_all));

    return obj;
}

uint64_t PgRWSplit::getCapabilities() const
{
    return RCAP_TYPE_RUNTIME_CONFIG;
}
