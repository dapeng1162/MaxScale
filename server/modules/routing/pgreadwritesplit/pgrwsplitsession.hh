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

#include "pgreadwritesplit.hh"
#include "pgqueryclassifier.hh"
#include "pgtrxtracker.hh"
#include "pgrwsplit_rules.hh"
#include "pgrwsplit_utils.hh"

#include <maxscale/backend.hh>
#undef MXB_MODULE_NAME
#include "postgresprotocol.hh"
#undef MXB_MODULE_NAME
#define MXB_MODULE_NAME "pgreadwritesplit"
#include <maxbase/stopwatch.hh>
#include <deque>
#include <map>
#include <memory>
#include <unordered_map>
#include <unordered_set>

namespace pgrwsplit
{

// Forward declarations
class PgBackend;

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

/**
 * Session class for pgreadwritesplit router
 */
class PgRWSplitSession : public mxs::RouterSession
{
    PgRWSplitSession(const PgRWSplitSession&) = delete;
    PgRWSplitSession& operator=(const PgRWSplitSession&) = delete;

public:
    PgRWSplitSession(PgRWSplit* instance,
                     MXS_SESSION* session,
                     const mxs::Endpoints& endpoints);
    ~PgRWSplitSession();

    // RouterSession interface
    bool routeQuery(GWBUF&& packet) override;
    bool clientReply(GWBUF&& packet, const mxs::ReplyRoute& down, const mxs::Reply& reply) override;
    bool handleError(mxs::ErrorType type,
                     const std::string& message,
                     mxs::Endpoint* pProblem,
                     const mxs::Reply& reply) override;
    void endpointConnReleased(mxs::Endpoint* down) override;

    // Get the current transaction tracker
    PgTrxTracker& trx_tracker()
    {
        return m_trx_tracker;
    }

    const PgTrxTracker& trx_tracker() const
    {
        return m_trx_tracker;
    }

    // Get query classifier
    PgQueryClassifier& query_classifier()
    {
        return m_query_classifier;
    }

    const PgQueryClassifier& query_classifier() const
    {
        return m_query_classifier;
    }

    // Get the current master backend
    PgBackend* current_master() const
    {
        return m_current_master;
    }

    // Check if session is locked to master
    bool is_locked_to_master() const
    {
        return m_locked_to_master || has_tmp_tables();
    }

    // Check if session has temporary tables
    bool has_tmp_tables() const
    {
        return !m_tmp_table_names.empty();
    }

    // Check if a specific table is a session temporary table
    bool has_tmp_table(const std::string& name) const
    {
        return m_tmp_table_names.count(name);
    }

    // Get all temporary table names in this session
    const std::unordered_set<std::string>& tmp_table_names() const
    {
        return m_tmp_table_names;
    }

    // Check if explain route is enabled
    bool is_explain_route_enabled() const
    {
        return m_enable_explain_route;
    }

    // Set explain route enabled state
    void set_explain_route_enabled(bool enabled)
    {
        m_enable_explain_route = enabled;
    }

    // Send response to client (public wrapper for clientReply)
    inline void send_response(GWBUF&& buffer, const mxs::ReplyRoute& route, const mxs::Reply& reply)
    {
        RouterSession::clientReply(std::move(buffer), route, reply);
    }

    // Lock session to master
    void lock_to_master(std::string_view reason);

    // Get explain output for last route
    json_t* explain_last_route() const;

private:
    // Friend declaration for ExplainCtx to access private members
    friend class ExplainCtx;

    // Routing methods
    std::unique_ptr<RoutingContext> resolve_route(const GWBUF& buffer, ExplainCtx& ctx);
    PgBackend* select_backend(uint8_t target, ExplainCtx& ctx);
    PgBackend* select_master();
    PgBackend* select_slave();
    bool route_to_backend(GWBUF&& buffer, PgBackend* backend);

    // Simple Query Protocol routing (non-extended query)
    bool route_simple_query(GWBUF&& packet);

    // Session command broadcast
    bool route_session_write(GWBUF&& buffer);
    void replay_session_commands(PgBackend* backend);
    bool route_stored_query();



    // Response handling
    void update_trx_state_from_response(const mxs::Reply& reply);

    // Backend management
    PgBackend* get_backend_by_endpoint(mxs::Endpoint* ep);
    void close_backend(PgBackend* backend);
    bool prepare_backend(PgBackend* backend);
    void open_connections();

    // Error handling
    bool handle_master_failure(PgBackend* backend);
    void remove_backend_mappings(PgBackend* backend);
    void handle_backend_error(PgBackend* backend, const std::string& message);

    // Generate detailed error message for master routing failure
    std::string get_master_routing_failure(bool found, PgBackend* old_master, PgBackend* curr_master) const;

    // Statistics
    void update_statistics(uint8_t target);

    // Connection state
    PgRWSplit*       m_router;
    PgBackends       m_backends;
    PPgBackends      m_raw_backends;
    PgBackend*       m_current_master = nullptr;

    // State tracking
    PgTrxTracker     m_trx_tracker;
    PgQueryClassifier m_query_classifier;

    // Routing state
    bool             m_locked_to_master = false;
    std::unordered_set<std::string> m_tmp_table_names; //< Temporary tables created in this session
    bool             m_enable_explain_route = false;  // Default: explain route disabled
    std::string      m_lock_reason;
    uint8_t          m_last_target = TARGET_UNDEFINED;
    PgBackend*       m_last_backend = nullptr;

    /**
     * Session command context - stores a session-affecting command and its routing metadata.
     * Session commands are executed strictly serially: at most ONE is active at any time.
     */
    struct SessionCommand
    {
        std::string sql;            //< SQL text of the session command
        uint32_t    query_type;     //< Query type mask at the time of broadcast
        uint8_t     pg_command;     //< PostgreSQL command type (e.g., pg::QUERY)
        int         expected_responses = 0; //< Responses still expected (runtime state)
        PgBackend*  replier = nullptr;      //< Backend that replies to client (runtime state)
    };

    // At most one session command is active at any time.
    static constexpr size_t       MAX_SESCMD_HISTORY = 50;
    std::optional<SessionCommand> m_current_sescmd;   //< Currently executing session command
    std::vector<SessionCommand>   m_sescmd_history;   //< Completed session commands for replay
    std::deque<GWBUF>             m_query_queue;      //< Queued queries waiting for session cmd completion

    // Decision log for explain
    mutable std::vector<std::string> m_decision_log;
    mutable std::string m_last_query;

    // Temporary table lifecycle tracking
    void track_temporary_table_lifecycle(const GWBUF& packet, uint32_t query_type);

    // Statistics
    mxb::StopWatch   m_session_timer;
    int64_t          m_session_queries = 0;

    // Extended Query Protocol state tracking
    enum class ExtQueryState
    {
        IDLE,               // No active extended query sequence
        IN_EXTENDED_QUERY,  // Inside Parse/Bind/Execute sequence, backend is pinned
    };

    ExtQueryState       m_ext_state = ExtQueryState::IDLE;
    PgBackend*          m_ext_backend = nullptr;  // Pinned backend during extended query

    // Named prepared statement → backend mapping
    std::unordered_map<std::string, PgBackend*> m_stmt_backends;

    // Named portal → backend mapping
    std::unordered_map<std::string, PgBackend*> m_portal_backends;

    // Cached PARSE packet for a named prepared statement
    struct PsCacheEntry
    {
        GWBUF    parse_packet;     //< Deep copy of original PARSE packet
        uint32_t query_type = 0;   //< Query type mask at PARSE time
        uint8_t  target = TARGET_MASTER; //< Routing target at PARSE time
    };

    // Cached BIND packet for a named portal
    struct PortalCacheEntry
    {
        std::string stmt_name;     //< Associated statement name
        GWBUF       bind_packet;   //< Deep copy of original BIND packet
    };

    // Replay suppression state per backend
    struct ReplayState
    {
        int pending_parse_completes = 0;
        int pending_bind_completes = 0;
    };

    // Named PS cache (stmt_name → PARSE packet + metadata)
    std::unordered_map<std::string, PsCacheEntry> m_ps_cache;

    // Named portal cache (portal_name → BIND packet + stmt_name)
    std::unordered_map<std::string, PortalCacheEntry> m_portal_cache;

    // Replay suppression state per backend
    std::unordered_map<PgBackend*, ReplayState> m_replay_states;

    // Extended Query routing helpers
    bool route_extended_query(GWBUF&& packet);
    PgBackend* get_stmt_backend(const std::string& stmt_name);
    PgBackend* get_portal_backend(const std::string& portal_name);
    void       record_stmt_backend(const std::string& stmt_name, PgBackend* backend);
    void       record_portal_backend(const std::string& portal_name, PgBackend* backend);
    void       clear_extended_query_state();
    void       remove_stmt_mapping(const std::string& stmt_name);
    void       remove_portal_mapping(const std::string& portal_name);

    void cache_parse_packet(const std::string& stmt_name, const GWBUF& packet,
                            uint32_t query_type, uint8_t target);
    void cache_bind_packet(const std::string& portal_name, const std::string& stmt_name,
                           const GWBUF& packet);
    void remove_ps_cache_entry(const std::string& stmt_name);
    void remove_portal_cache_entry(const std::string& portal_name);
    void clear_ps_cache();
    bool replay_parse_if_needed(const std::string& stmt_name, PgBackend* backend);
    bool replay_bind_if_needed(const std::string& portal_name, PgBackend* backend);
    bool replay_parse_and_bind(const std::string& portal_name, PgBackend* backend);
    void track_replay_state(PgBackend* backend, int parse_count, int bind_count);
    bool suppress_replay_response(PgBackend* backend, uint8_t cmd);

    // Extract statement name from Bind message
    std::string extract_bind_stmt_name(const GWBUF& buffer);

    // Extract portal name from Bind/Execute message
    std::string extract_portal_name(const GWBUF& buffer, uint8_t cmd);

    // Configuration reference
    std::shared_ptr<const PgRWSConfig::Values> m_config;

    // Grant access to explain functions
    friend json_t* explain_last_route(PgRWSplitSession* session);
};

} // namespace pgrwsplit
