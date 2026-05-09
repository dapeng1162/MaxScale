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
#include "pgrwsplit_backend_manager.hh"
#include "pgrwsplit_ext_query_sm.hh"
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
        return m_backend_mgr.current_master();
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
    bool route_to_backend(GWBUF&& buffer, PgBackend* backend,
                          uint32_t query_type = 0, const GWBUF* track_buffer = nullptr);

    /**
     * Route a query that has been classified by resolve_route().
     * Encapsulates: TARGET_ALL check -> select_backend -> info-log -> route_to_backend.
     */
    bool route_classified_query(GWBUF&& packet,
                                const std::unique_ptr<RoutingContext>& routing_ctx,
                                ExplainCtx& ctx);

    /**
     * Resolve a backend for an Extended Query command using stmt/portal mapping.
     * Handles: mapping lookup -> replay target selection -> replay execution
     * -> fallback to pinned / master.
     */
    PgBackend* resolve_backend_for_extended_query(
        const GWBUF& packet,
        const ExtQueryStateMachine::StmtResolution& resolved,
        std::function<bool(PgBackend*)> replay_fn,
        const char* fallback_log);

    // Simple Query Protocol routing (non-extended query)
    bool route_simple_query(GWBUF&& packet);

    // Session command broadcast
    bool route_session_write(GWBUF&& buffer);
    void replay_session_commands(PgBackend* backend);
    bool route_stored_query();



    // Response handling
    void update_trx_state_from_response(const mxs::Reply& reply);

    /**
     * Handle a response during an active session command broadcast.
     */
    bool handle_session_command_reply(GWBUF&& packet,
                                      PgBackend* backend,
                                      const mxs::Reply& reply,
                                      const mxs::ReplyRoute& down);

    /**
     * Handle a response that should be ignored (e.g., backlog replay).
     */
    bool handle_ignored_reply(PgBackend* backend, const mxs::Reply& reply);

    /**
     * Post-process an Extended Query response before forwarding to client.
     * Strips suppressed ParseComplete/BindComplete messages and detects batch completion.
     */
    void process_extended_query_response(GWBUF& packet,
                                         PgBackend* backend,
                                         const mxs::Reply& reply);

    // Backend management
    bool prepare_backend(PgBackend* backend);
    void open_connections();

    // Error handling
    bool handle_master_failure(PgBackend* backend);

    // Generate detailed error message for master routing failure
    static std::string get_master_routing_failure(size_t backend_count,
                                                  PgBackend* old_master,
                                                  PgBackend* curr_master);

    // Statistics
    void update_statistics(uint8_t target);

    // Connection state
    PgRWSplit*       m_router;
    BackendManager   m_backend_mgr;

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

    // Extended Query Protocol state machine (includes PS cache)
    ExtQueryStateMachine m_ext_query_sm;

    // Extended Query Protocol routing
    bool route_extended_query(GWBUF&& packet);
    bool route_parse(GWBUF&& packet);
    bool route_bind(GWBUF&& packet);
    bool route_execute(GWBUF&& packet);
    bool route_describe(GWBUF&& packet);
    bool route_close(GWBUF&& packet);
    bool route_flush(GWBUF&& packet);
    bool route_sync(GWBUF&& packet);

    // PS Cache auto-replay helpers
    bool replay_parse_if_needed(const std::string& stmt_name, PgBackend* backend);
    bool replay_bind_if_needed(const std::string& portal_name, PgBackend* backend);
    bool replay_parse_and_bind(const std::string& portal_name, PgBackend* backend);

    // COPY sub-protocol state tracking
    enum class CopyMode { NONE, COPY_IN, COPY_OUT };
    CopyMode   m_copy_mode = CopyMode::NONE;
    PgBackend* m_copy_backend = nullptr;

    void enter_copy_mode(CopyMode mode, PgBackend* backend);
    void exit_copy_mode();
    bool is_in_copy_mode() const { return m_copy_mode != CopyMode::NONE; }

    // Configuration reference
    std::shared_ptr<const PgRWSConfig::Values> m_config;

    // Grant access to explain functions
    friend json_t* explain_last_route(PgRWSplitSession* session);
};

} // namespace pgrwsplit
