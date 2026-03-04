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

namespace pgrwsplit
{

// Forward declarations
class PgBackend;

// Extended query state tracking
struct ExtendedQueryState
{
    enum State
    {
        IDLE,       // No extended query in progress
        PARSED,     // Parse received
        BOUND,      // Bind received
        EXECUTING   // Execute received
    };

    State state = IDLE;
    std::string prepared_stmt_name;
    std::string portal_name;
    bool is_extended_query = false;

    // Track which backends have received Parse for this statement
    std::set<PgBackend*> parse_sent_to;
    // Track which backends have received Bind for this portal
    std::set<PgBackend*> bind_sent_to;
    // Track which backends have received Execute
    std::set<PgBackend*> execute_sent_to;

    // Stored Parse message for lazy forwarding
    GWBUF stored_parse;
    // Stored Bind message for lazy forwarding
    GWBUF stored_bind;

    void reset()
    {
        state = IDLE;
        prepared_stmt_name.clear();
        portal_name.clear();
        is_extended_query = false;
        parse_sent_to.clear();
        bind_sent_to.clear();
        execute_sent_to.clear();
        stored_parse = GWBUF();
        stored_bind = GWBUF();
    }
};

// Prepared statement context tracking
struct PreparedStatementContext
{
    std::string name;                           // Statement name (empty for unnamed)
    std::string query;                          // SQL query string
    uint8_t route_target = TARGET_UNDEFINED;    // Logical routing target (MASTER/SLAVE)
    bool is_read_only = false;                  // Whether query is read-only
    PgBackend* parse_backend = nullptr;         // Backend where Parse was sent

    void reset()
    {
        name.clear();
        query.clear();
        route_target = TARGET_UNDEFINED;
        is_read_only = false;
        parse_backend = nullptr;
    }
};

// Backend connection wrapper
class PgBackend : public mxs::Backend
{
public:
    PgBackend(mxs::Endpoint* endpoint)
        : mxs::Backend(endpoint)
    {
    }

    // Track prepared statements on this backend
    bool has_prepared_statement(const std::string& name) const
    {
        return m_prepared_stmts.count(name) > 0;
    }

    void add_prepared_statement(const std::string& name)
    {
        m_prepared_stmts.insert(name);
    }

    void remove_prepared_statement(const std::string& name)
    {
        m_prepared_stmts.erase(name);
    }

    void clear_prepared_statements()
    {
        m_prepared_stmts.clear();
    }

private:
    std::set<std::string> m_prepared_stmts;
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
        return m_locked_to_master || m_has_tmp_tables;
    }

    // Check if session has temporary tables
    bool has_tmp_tables() const
    {
        return m_has_tmp_tables;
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
    void send_response(GWBUF&& buffer, const mxs::ReplyRoute& route, const mxs::Reply& reply);

    // Lock session to master
    void lock_to_master(std::string_view reason);

    // Get explain output for last route
    json_t* explain_last_route() const;

private:
    // Friend declaration for ExplainCtx to access private members
    friend class ExplainCtx;

    // Routing methods
    uint8_t resolve_route(const GWBUF& buffer, ExplainCtx& ctx);
    PgBackend* select_backend(uint8_t target, ExplainCtx& ctx);
    PgBackend* select_master();
    PgBackend* select_slave();
    bool route_to_backend(GWBUF&& buffer, PgBackend* backend);

    // Extended query handling
    bool handle_extended_query(GWBUF&& buffer);
    bool forward_extended_query(GWBUF&& buffer);
    void track_extended_query_state(uint8_t cmd);
    bool should_forward_immediately(uint8_t cmd) const;

    // Prepared statement management
    PreparedStatementContext* get_prepared_stmt(const std::string& name);
    PreparedStatementContext* create_prepared_stmt(const std::string& name,
                                                   const std::string& query);
    void remove_prepared_stmt(const std::string& name);
    void clear_unnamed_prepared_stmt();

    // Extended query routing helpers
    uint8_t resolve_eq_route(uint8_t cmd, const GWBUF& buffer, ExplainCtx& ctx);
    uint8_t handle_parse_command(const GWBUF& buffer);
    uint8_t handle_bind_command(const GWBUF& buffer);
    uint8_t handle_execute_command();
    uint8_t analyze_query_target(const std::string& query);

    // Response handling
    void handle_ready_for_query(const GWBUF& buffer);
    void update_trx_state_from_response(const mxs::Reply& reply);

    // Backend management
    PgBackend* get_backend_by_endpoint(mxs::Endpoint* ep);
    void close_backend(PgBackend* backend);
    bool prepare_backend(PgBackend* backend);
    void open_connections();

    // Error handling
    void handle_backend_error(PgBackend* backend, const std::string& message);

    // Generate detailed error message for master routing failure
    std::string get_master_routing_failure(bool found, PgBackend* old_master, PgBackend* curr_master) const;

    // Statistics
    void update_statistics(uint8_t target);

    // Explain last_route handling
    static bool is_explain_last_route(std::string_view sql);
    static bool is_set_enable_explain_route(std::string_view sql, bool& enabled);
    bool handle_explain_last_route(const GWBUF& packet);
    GWBUF create_explain_last_route_response(const std::string& json_data) const;

    // Send explain_last_route response asynchronously
    void send_explain_last_route_response(std::string json_data);

    // Connection state
    PgRWSplit*       m_router;
    PgBackends       m_backends;
    PPgBackends      m_raw_backends;
    PgBackend*       m_current_master = nullptr;

    // State tracking
    PgTrxTracker     m_trx_tracker;
    PgQueryClassifier m_query_classifier;
    ExtendedQueryState m_ext_query_state;

    // Prepared statement contexts (key: statement name, empty string for unnamed)
    std::unordered_map<std::string, PreparedStatementContext> m_prepared_stmts;

    // Routing state
    bool             m_locked_to_master = false;
    bool             m_has_tmp_tables = false;
    bool             m_enable_explain_route = false;  // Default: explain route disabled
    std::string      m_lock_reason;
    uint8_t          m_last_target = TARGET_UNDEFINED;
    PgBackend*       m_last_backend = nullptr;

    // Decision log for explain
    mutable std::vector<std::string> m_decision_log;
    mutable std::string m_last_query;

    // Statistics
    mxb::StopWatch   m_session_timer;
    int64_t          m_session_queries = 0;

    // Configuration reference
    std::shared_ptr<const PgRWSConfig::Values> m_config;
};

} // namespace pgrwsplit
