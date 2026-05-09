/*
 * Copyright (c) 2023 MariaDB plc, Finnish Branch
 *
 * Use of this software is governed by the Business Source License included
 * in the LICENSE.TXT file and at www.mariadb.com/bsl11.
 *
 * Change Date: 2026-09-21
 *
 * On the date above, in accordance with the Business Source License, use
 * of this software will be governed by version 2 or later of the General
 * Public License.
 */

#define MXB_MODULE_NAME "pgmon"

#include "pgmonitor.hh"
#include "pgserver.hh"

#include <maxscale/dcb.hh>
#include <maxscale/modulecmd.hh>
#include <maxscale/routingworker.hh>
#include <maxscale/target.hh>

#include <sys/socket.h>

namespace
{
namespace cfg = mxs::config;
cfg::Specification s_spec(MXB_MODULE_NAME, cfg::Specification::MONITOR);
}

PgMonitor* PgMonitor::create(const std::string& name, const std::string& module)
{
    return new PgMonitor(name, module);
}

json_t* PgMonitor::diagnostics() const
{
    json_t* rval = Monitor::diagnostics();
    return rval;
}

json_t* PgMonitor::diagnostics(mxs::MonitorServer* server) const
{
    json_t* rval = Monitor::diagnostics(server);
    return rval;
}

mxs::config::Configuration& PgMonitor::configuration()
{
    return m_config;
}

void PgMonitor::update_server_status(mxs::MonitorServer* monitored_server)
{
    auto mon_server = static_cast<PgServer*>(monitored_server);

    // Try to get server role, only update if query succeeds
    auto role = mon_server->get_server_role();
    if (role)
    {
        // Clear previous master/slave status and set new role
        mon_server->clear_pending_status(SERVER_MASTER | SERVER_SLAVE);
        mon_server->set_pending_status(*role);
    }
}

void PgMonitor::pre_tick()
{
}

void PgMonitor::post_tick()
{
}

bool PgMonitor::can_be_disabled(const mxs::MonitorServer& server, maxscale::Monitor::DisableType type,
                                std::string* errmsg_out) const
{
    // If the server is the master, it cannot be drained. It can be set to maintenance, though.
    bool rval = true;
    if (type == DisableType::DRAIN && status_is_master(server.server->status()))
    {
        rval = false,
        *errmsg_out = "The server is master, so it cannot be set to draining mode.";
    }
    return rval;
}

PgMonitor::PgMonitor(const std::string& name, const std::string& module)
    : SimpleMonitor(name, module)
    , m_config(name, this)
{
}

bool PgMonitor::post_configure()
{
    return true;
}

std::string PgMonitor::permission_test_query() const
{
    return "";
}

void PgMonitor::configured_servers_updated(const std::vector<SERVER*>& servers)
{
    for (auto srv : m_servers)
    {
        delete srv;
    }

    auto& shared_settings = settings().shared;
    m_servers.resize(servers.size());
    for (size_t i = 0; i < servers.size(); i++)
    {
        m_servers[i] = new PgServer(servers[i], shared_settings);
    }

    // The configured servers and the active servers are the same.
    set_active_servers(std::vector<mxs::MonitorServer*>(m_servers.begin(), m_servers.end()));
}

void PgMonitor::pre_loop()
{
    m_master = nullptr;
    SimpleMonitor::pre_loop();
}

PgMonitor::Config::Config(const std::string& name, PgMonitor* monitor)
    : mxs::config::Configuration(name, &s_spec)
    , m_monitor(*monitor)
{
}

bool PgMonitor::Config::post_configure(const std::map<std::string, mxs::ConfigParameters>& nested_params)
{
    return m_monitor.post_configure();
}


#ifdef SS_DEBUG
static bool handle_debug_hangup(const MODULECMD_ARG* argv, json_t** output)
{
    SERVER* server = argv->argv[0].value.server;

    auto shutdown_backend = [server]() {
        auto* rworker = mxs::RoutingWorker::get_current();
        for (DCB* dcb : rworker->dcbs())
        {
            if (dcb->state() == DCB::State::POLLING && dcb->role() == DCB::Role::BACKEND)
            {
                auto* backend_dcb = static_cast<BackendDCB*>(dcb);
                if (backend_dcb->server() == server && backend_dcb->is_open())
                {
                    ::shutdown(backend_dcb->fd(), SHUT_RDWR);
                }
            }
        }
    };

    mxs::RoutingWorker::execute_concurrently(shutdown_backend);
    server->clear_status(SERVER_RUNNING);
    server->set_status(SERVER_MAINT);
    MXB_INFO("debug-hangup-server: cleared SERVER_RUNNING and set MAINT for '%s', status=%lu",
             server->name(), (unsigned long)server->status());
    return true;
}

static void register_pgmon_commands()
{
    static modulecmd_arg_type_t hangup_argv[] = {
        {MODULECMD_ARG_SERVER, "Server to hangup"}
    };
    modulecmd_register_command(MXB_MODULE_NAME, "debug-hangup-server", MODULECMD_TYPE_ACTIVE,
                               handle_debug_hangup, MXS_ARRAY_NELEMS(hangup_argv), hangup_argv,
                               "Debug: hangup all DCBs to a server and mark it down");
}
#endif

extern "C" MXS_MODULE* MXS_CREATE_MODULE()
{
#ifdef SS_DEBUG
    register_pgmon_commands();
#endif

    static MXS_MODULE info =
    {
        mxs::MODULE_INFO_VERSION,
        MXB_MODULE_NAME,
        mxs::ModuleType::MONITOR,
        mxs::ModuleStatus::GA,
        MXS_MONITOR_VERSION,
        "PostGreSQL monitor",
        "V1.0.0",
        MXS_NO_MODULE_CAPABILITIES,
        &maxscale::MonitorApi<PgMonitor>::s_api,
        NULL,
        NULL,
        NULL,
        NULL,
        &s_spec
    };

    return &info;
}
