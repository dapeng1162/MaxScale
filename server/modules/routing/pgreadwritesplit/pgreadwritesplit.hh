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
#pragma once

/**
 * @file PostgreSQL Read/Write Split Router
 *
 * This router splits read queries to slave/replica servers and write queries
 * to the master/primary server for PostgreSQL protocol.
 */

#define MXB_MODULE_NAME "pgreadwritesplit"

#include <maxscale/ccdefs.hh>
#include <maxbase/shared_mutex.hh>
#include <maxscale/router.hh>
#include <maxscale/session_stats.hh>
#include <maxscale/workerlocal.hh>
#include <maxscale/config.hh>
#include <maxscale/backend.hh>
#include <maxscale/protocol/postgresql/module_names.hh>

#include <maxbase/format.hh>

class SERVICE;

namespace pgrwsplit
{

// Routing targets - independent from MySQL definitions
enum RouteTarget : uint8_t
{
    TARGET_UNDEFINED = 0x00,
    TARGET_MASTER    = 0x01,
    TARGET_SLAVE     = 0x02,
    TARGET_ALL       = 0x08,
};

inline bool target_is_master(uint8_t target)
{
    return target & TARGET_MASTER;
}

inline bool target_is_slave(uint8_t target)
{
    return target & TARGET_SLAVE;
}

inline bool target_is_all(uint8_t target)
{
    return target & TARGET_ALL;
}

// Convert target to string representation, handling combined flags
inline std::string target_to_str(uint8_t target)
{
    if (target == TARGET_UNDEFINED)
    {
        return "UNDEFINED";
    }

    std::string result;
    bool first = true;

    if (target & TARGET_MASTER)
    {
        result += "MASTER";
        first = false;
    }
    if (target & TARGET_SLAVE)
    {
        if (!first) result += "|";
        result += "SLAVE";
        first = false;
    }
    if (target & TARGET_ALL)
    {
        if (!first) result += "|";
        result += "ALL";
    }

    return result.empty() ? "UNKNOWN" : result;
}

/**
 * Exception class for pgreadwritesplit session errors
 */
class PgRWSException : public std::runtime_error
{
public:
    template<class ... Args>
    PgRWSException(std::string_view str, Args ... args)
        : std::runtime_error(mxb::cat(str, args ...))
    {
    }
};

// Slave selection criteria
enum class SelectCriteria
{
    LEAST_ROUTER_CONNECTIONS,   /**< Connections established by this router */
    LEAST_CURRENT_OPERATIONS,   /**< Least current operations */
};

// Backend connection wrapper
class PgBackend : public mxs::Backend
{
public:
    PgBackend(mxs::Endpoint* endpoint)
        : mxs::Backend(endpoint)
    {
    }
};

using PgBackends = std::vector<std::unique_ptr<PgBackend>>;
using PPgBackends = std::vector<PgBackend*>;

/** Function pointer type for backend selection */
using PgBackendSelectFunction = PgBackend* (*)(const std::vector<PgBackend*>& candidates);

/** Backend selection function implementations */
PgBackend* backend_cmp_router_conn(const std::vector<PgBackend*>& candidates);
PgBackend* backend_cmp_current_load(const std::vector<PgBackend*>& candidates);

// Forward declarations
class PgRWSplitSession;
class PgQueryClassifier;

/**
 * Configuration for pgreadwritesplit router
 */
struct PgRWSConfig : public mxs::config::Configuration
{
    PgRWSConfig(SERVICE* service);

    struct Values
    {
        using seconds = std::chrono::seconds;

        SelectCriteria          slave_selection_criteria;    /**< How to select slave */
        bool                    master_accept_reads;         /**< Use master for reads */
        bool                    master_reconnection;         /**< Allow master reconnection */
        bool                    lazy_connect;                /**< Create connections on demand */
        bool                    strict_tmp_tables;           /**< Lock to master with temp tables */
        int64_t                 max_slave_connections;       /**< Max slaves per session */
        bool                    reuse_ps;                    /**< Cache named PS and auto-replay on backend change */
        PgBackendSelectFunction backend_select_fct;          /**< Function for slave selection */
    };

    const mxs::WorkerGlobal<Values>& values() const
    {
        return m_values;
    }

    // Static configuration parameter definitions
    static mxs::config::Specification            s_specification;
    static mxs::config::ParamEnum<SelectCriteria> s_slave_selection_criteria;
    static mxs::config::ParamBool                s_master_accept_reads;
    static mxs::config::ParamBool                s_master_reconnection;
    static mxs::config::ParamBool                s_lazy_connect;
    static mxs::config::ParamBool                s_strict_tmp_tables;
    static mxs::config::ParamCount               s_max_slave_connections;
    static mxs::config::ParamBool                s_reuse_ps;

    static void populate(MXS_MODULE& module);

    /** Get the backend selection function for the given criteria */
    static PgBackendSelectFunction get_backend_select_function(SelectCriteria sc);

private:
    Values                    m_v;
    mxs::WorkerGlobal<Values> m_values;
    SERVICE*                  m_service;

    bool post_configure(const std::map<std::string, mxs::ConfigParameters>& nested_params) override;
};

/**
 * Statistics for the router instance
 */
struct PgRWSStats
{
    uint64_t n_sessions = 0;        /**< Number of sessions created */
    uint64_t n_queries = 0;         /**< Number of queries forwarded */
    uint64_t n_master = 0;          /**< Number of stmts sent to master */
    uint64_t n_slave = 0;           /**< Number of stmts sent to slave */
    uint64_t n_all = 0;             /**< Number of stmts sent to all */
};

using SessionStats = maxscale::SessionStats;
using TargetSessionStats = maxscale::TargetSessionStats;

/**
 * The pgreadwritesplit router instance
 */
class PgRWSplit : public mxs::Router
{
    PgRWSplit(const PgRWSplit&) = delete;
    PgRWSplit& operator=(const PgRWSplit&) = delete;

public:
    PgRWSplit(SERVICE* service);
    ~PgRWSplit();

    SERVICE* service() const
    {
        return m_service;
    }

    PgRWSStats& stats()
    {
        return m_stats;
    }

    const PgRWSStats& stats() const
    {
        return m_stats;
    }

    TargetSessionStats& local_server_stats()
    {
        return (*m_server_stats);
    }

    const mxs::WorkerGlobal<PgRWSConfig::Values>& config() const
    {
        return m_config.values();
    }

    // API functions
    static PgRWSplit* create(SERVICE* service);

    std::shared_ptr<mxs::RouterSession>
    newSession(MXS_SESSION* session, const mxs::Endpoints& endpoints) override;

    json_t* diagnostics() const override;
    uint64_t getCapabilities() const override;

    mxs::config::Configuration& getConfiguration() override
    {
        return m_config;
    }

    std::set<std::string> protocols() const override
    {
        return {MXS_POSTGRESQL_PROTOCOL_NAME};
    }

private:
    SERVICE*                             m_service;
    PgRWSConfig                          m_config;
    PgRWSStats                           m_stats;
    mxs::WorkerLocal<TargetSessionStats> m_server_stats;
};

} // namespace pgrwsplit
