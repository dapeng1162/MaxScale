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

#include "pgrwsplitsession.hh"
#include "pgreadwritesplit.hh"
#include "pgrwsplit_explain.hh"

#include <maxscale/log.hh>
#include <maxscale/service.hh>
#include <maxscale/session.hh>
#include <maxscale/routingworker.hh>

using namespace pgrwsplit;

PgRWSplitSession::PgRWSplitSession(PgRWSplit* instance,
                                   MXS_SESSION* session,
                                   const mxs::Endpoints& endpoints)
    : mxs::RouterSession(session)
    , m_router(instance)
    , m_config(instance->config().get_ref())
{
    // Create backend wrappers
    for (auto* ep : endpoints)
    {
        auto backend = std::make_unique<PgBackend>(ep);
        m_raw_backends.push_back(backend.get());
        m_backends.push_back(std::move(backend));
    }

    open_connections();
    mxb::atomic::add(&m_router->stats().n_sessions, 1, mxb::atomic::RELAXED);
}

PgRWSplitSession::~PgRWSplitSession()
{
    MXB_INFO("pgreadwritesplit session ending, queries executed: %ld", m_session_queries);
}

bool PgRWSplitSession::routeQuery(GWBUF&& packet)
{
    if (packet.empty())
    {
        return true;
    }

    // Handle explain_last_route query (includes pg::QUERY check internally)
    if (pgrwsplit::handle_explain_last_route(this, packet))
    {
        return true;
    }

    // Get command type
    uint8_t cmd = packet.length() > 0 ? packet[0] : 0;

    // Normal processing with ExplainCtx for automatic log management
    // ExplainCtx constructor will derive query/cmd from packet, clear decision log
    ExplainCtx ctx(this, packet);

    // Handle extended query protocol (Parse/Bind/Execute/Sync)
    if (cmd == pg::PARSE || cmd == pg::BIND || cmd == pg::EXECUTE || cmd == pg::SYNC)
    {
        return handle_extended_query(std::move(packet));
    }

    // Handle simple query
    if (cmd == pg::QUERY)
    {
        // Determine routing target (logs decisions internally)
        uint8_t target = resolve_route(packet, ctx);

        // Select backend
        PgBackend* backend = select_backend(target, ctx);
        if (!backend)
        {
            MXB_ERROR("No backend available for target type %s", target_to_string(target));
            return false;
        }

        return route_to_backend(std::move(packet), backend);
    }

    // For all other commands, route to master for safety
    // Includes: CLOSE('C'), DESCRIBE('D'), FLUSH('H'), TERMINATE('X'),
    //           COPY_FAIL('f'), COPY_DATA('d'), COPY_DONE('c')
    // TODO: These commands have different protocol semantics:
    // - CLOSE/DESCRIBE should route to the backend where the statement/portal was created
    // - COPY_* commands must route to the backend with active COPY operation
    // - FLUSH can go to any backend, but typically the current one
    // - TERMINATE should be broadcast to all connected backends
    if (!m_current_master)
    {
        std::string errmsg = get_master_routing_failure(false, nullptr, nullptr);
        MXB_ERROR("%s", errmsg.c_str());
        return false;
    }

    return route_to_backend(std::move(packet), m_current_master);
}

bool PgRWSplitSession::clientReply(GWBUF&& packet,
                                   const mxs::ReplyRoute& down,
                                   const mxs::Reply& reply)
{
    auto* backend = get_backend_by_endpoint(down.endpoint());
    if (!backend)
    {
        MXB_ERROR("Received reply from unknown backend");
        return RouterSession::clientReply(std::move(packet), down, reply);
    }

    // Check for ReadyForQuery to update transaction state
    if (!packet.empty() && packet[0] == pg::READY_FOR_QUERY)
    {
        handle_ready_for_query(packet);
    }

    // Update transaction tracker from reply
    update_trx_state_from_response(reply);

    return RouterSession::clientReply(std::move(packet), down, reply);
}

bool PgRWSplitSession::handleError(mxs::ErrorType type,
                                   const std::string& message,
                                   mxs::Endpoint* pProblem,
                                   const mxs::Reply& reply)
{
    auto* backend = get_backend_by_endpoint(pProblem);
    if (!backend)
    {
        MXB_ERROR("Error from unknown backend: %s", message.c_str());
        return true;
    }

    MXB_ERROR("Backend '%s' error: %s", backend->name(), message.c_str());

    if (backend == m_current_master)
    {
        // Master failure is critical
        PgBackend* old_master = m_current_master;
        m_current_master = nullptr;

        if (!m_config->master_reconnection)
        {
            std::string errmsg = get_master_routing_failure(false, old_master, nullptr);
            MXB_ERROR("%s", errmsg.c_str());
            return false; // Close session
        }

        // Try to find a new master
        for (auto* b : m_raw_backends)
        {
            if (b->is_master() && b != backend)
            {
                m_current_master = b;
                break;
            }
        }

        if (!m_current_master)
        {
            std::string errmsg = get_master_routing_failure(false, old_master, nullptr);
            MXB_ERROR("%s", errmsg.c_str());
            return false;
        }

        MXB_INFO("Switched to new master: %s", m_current_master->name());
    }

    return true;
}

void PgRWSplitSession::endpointConnReleased(mxs::Endpoint* down)
{
    // Called when a connection is returned to the pool
    auto* backend = get_backend_by_endpoint(down);
    if (backend)
    {
        MXB_INFO("Connection to '%s' released to pool", backend->name());
    }
}

uint8_t PgRWSplitSession::resolve_route(const GWBUF& buffer, ExplainCtx& ctx)
{
    uint8_t target = TARGET_UNDEFINED;
    uint8_t cmd = buffer.empty() ? 0 : buffer[0];

    // Handle extended query commands (Parse, Bind, Execute)
    switch (cmd)
    {
    case pg::PARSE:
    case pg::BIND:
    case pg::EXECUTE:
        target = resolve_eq_route(cmd, buffer, ctx);
        break;

    case pg::QUERY:
        // Build routing context for simple queries
        {
            RoutingContext routing_ctx(buffer, this, &ctx);
            RuleChain chain;
            chain.apply(routing_ctx);
            target = routing_ctx.target;
        }
        break;

    default:
        mxb_assert(!true);
        break;
    }

    // Update statistics based on logical routing target
    update_statistics(target);

    return target;
}

uint8_t PgRWSplitSession::resolve_eq_route(uint8_t cmd,
                                          const GWBUF& buffer,
                                          ExplainCtx& ctx)
{
    uint8_t target = TARGET_MASTER;  // Default to master for safety

    switch (cmd)
    {
    case pg::PARSE:
        target = handle_parse_command(buffer);
        break;

    case pg::BIND:
        target = handle_bind_command(buffer);
        break;

    case pg::EXECUTE:
        target = handle_execute_command();
        break;
    }

    return target;
}

uint8_t PgRWSplitSession::handle_parse_command(const GWBUF& buffer)
{
    uint8_t target = TARGET_MASTER;

    if (buffer.length() <= pg::HEADER_LEN)
    {
        return target;
    }

    // Parse message format: 'P' + length(4) + stmt_name + '\0' + query + '\0' + param_types...
    const uint8_t* ptr = buffer.data() + pg::HEADER_LEN;
    size_t remaining = buffer.length() - pg::HEADER_LEN;

    // Read statement name (null-terminated)
    std::string stmt_name;
    while (remaining > 0 && *ptr != '\0')
    {
        stmt_name += static_cast<char>(*ptr++);
        remaining--;
    }
    if (remaining > 0)
    {
        ptr++;  // Skip null terminator
        remaining--;
    }

    // Read query string (null-terminated)
    std::string query;
    while (remaining > 0 && *ptr != '\0')
    {
        query += static_cast<char>(*ptr++);
        remaining--;
    }

    if (!query.empty())
    {
        target = analyze_query_target(query);

        // Store or update prepared statement context
        auto* stmt_ctx = create_prepared_stmt(stmt_name, query);
        if (stmt_ctx)
        {
            stmt_ctx->route_target = target;
            stmt_ctx->is_read_only = (target == TARGET_SLAVE);
        }
    }

    return target;
}

uint8_t PgRWSplitSession::handle_bind_command(const GWBUF& buffer)
{
    uint8_t target = TARGET_MASTER;

    if (buffer.length() <= pg::HEADER_LEN)
    {
        return target;
    }

    // Bind message format: 'B' + length(4) + portal_name + '\0' + stmt_name + '\0' + ...
    const uint8_t* ptr = buffer.data() + pg::HEADER_LEN;
    size_t remaining = buffer.length() - pg::HEADER_LEN;

    // Skip portal name (null-terminated)
    while (remaining > 0 && *ptr != '\0')
    {
        ptr++;
        remaining--;
    }
    if (remaining > 0)
    {
        ptr++;  // Skip null terminator
        remaining--;
    }

    // Read statement name (null-terminated)
    std::string stmt_name;
    while (remaining > 0 && *ptr != '\0')
    {
        stmt_name += static_cast<char>(*ptr++);
        remaining--;
    }

    auto* stmt_ctx = get_prepared_stmt(stmt_name);
    if (stmt_ctx)
    {
        target = stmt_ctx->route_target;
    }
    // Statement not found, default to master

    return target;
}

uint8_t PgRWSplitSession::handle_execute_command()
{
    uint8_t target;

    // Execute message format: 'E' + length(4) + portal_name + '\0' + max_rows(4)
    // For now, use transaction state to determine target
    if (m_trx_tracker.is_trx_open() || is_locked_to_master())
    {
        target = TARGET_MASTER;
    }
    else
    {
        // Default to slave for Execute (assuming read-heavy workload)
        target = TARGET_SLAVE;
    }

    return target;
}

uint8_t PgRWSplitSession::analyze_query_target(const std::string& query)
{
    uint8_t target;

    if (m_trx_tracker.is_trx_open() || is_locked_to_master())
    {
        target = TARGET_MASTER;
    }
    else
    {
        // Use query classifier to determine if read-only
        uint32_t query_type = classify_sql(query);
        if (PgQueryClassifier::is_read_query(query_type))
        {
            target = TARGET_SLAVE;
        }
        else
        {
            target = TARGET_MASTER;
        }
    }

    return target;
}

PgBackend* PgRWSplitSession::select_backend(uint8_t target, ExplainCtx& ctx)
{
    PgBackend* backend = nullptr;

    if (target_is_master(target) || target_is_all(target))
    {
        backend = select_master();
    }
    else if (target_is_slave(target))
    {
        backend = select_slave();
    }

    ctx.log_backend(backend);
    return backend;
}

bool PgRWSplitSession::route_to_backend(GWBUF&& buffer, PgBackend* backend)
{
    if (!backend)
    {
        return false;
    }

    // Ensure backend is connected
    if (!backend->in_use() && !prepare_backend(backend))
    {
        MXB_ERROR("Failed to connect to backend '%s'", backend->name());
        return false;
    }

    m_last_backend = backend;
    m_last_target = (backend == m_current_master) ? TARGET_MASTER : TARGET_SLAVE;

    MXB_INFO("Routing to '%s': %s", backend->name(), protocol().describe(buffer).c_str());

    return backend->write(std::move(buffer));
}

bool PgRWSplitSession::handle_extended_query(GWBUF&& buffer)
{
    uint8_t cmd = buffer[0];
    track_extended_query_state(cmd);

    // Handle Sync command: broadcast to all backends and clear state
    if (cmd == pg::SYNC)
    {
        // Broadcast Sync to all backends that have been used in this extended query batch
        bool ok = true;
        for (auto* backend : m_raw_backends)
        {
            if (backend->in_use() && !backend->is_idle())
            {
                if (!backend->write(buffer.shallow_clone(), mxs::Backend::EXPECT_RESPONSE))
                {
                    ok = false;
                }
            }
        }
        m_ext_query_state = ExtendedQueryState{};
        // Per PostgreSQL protocol: clear unnamed prepared statement on Sync
        clear_unnamed_prepared_stmt();
        return ok;
    }

    // Use resolve_route for unified routing decision (handles Parse/Bind/Execute)
    // Note: ctx is not used here but could be added if needed
    ExplainCtx ctx(this, buffer);
    uint8_t target = resolve_route(buffer, ctx);

    // Select backend based on routing target
    PgBackend* backend = select_backend(target, ctx);
    if (!backend)
    {
        MXB_ERROR("No backend available for extended query");
        return false;
    }

    // Route to backend (handles connection and writing)
    return route_to_backend(std::move(buffer), backend);
}

void PgRWSplitSession::track_extended_query_state(uint8_t cmd)
{
    m_ext_query_state.is_extended_query = true;

    switch (cmd)
    {
    case pg::PARSE:
        m_ext_query_state.state = ExtendedQueryState::PARSED;
        break;
    case pg::BIND:
        m_ext_query_state.state = ExtendedQueryState::BOUND;
        break;
    case pg::EXECUTE:
        m_ext_query_state.state = ExtendedQueryState::EXECUTING;
        break;
    case pg::SYNC:
        m_ext_query_state.state = ExtendedQueryState::IDLE;
        break;
    default:
        break;
    }
}

void PgRWSplitSession::handle_ready_for_query(const GWBUF& buffer)
{
    // Parse ReadyForQuery message to get transaction state
    // Format: 'Z' (1 byte) + length (4 bytes) + status (1 byte)
    if (buffer.length() >= 6)
    {
        char status = buffer[5];
        m_trx_tracker.update_from_ready_for_query(status);
    }
}

void PgRWSplitSession::update_trx_state_from_response(const mxs::Reply& reply)
{
    // Additional transaction state tracking if needed
}

PgBackend* PgRWSplitSession::get_backend_by_endpoint(mxs::Endpoint* ep)
{
    for (auto* backend : m_raw_backends)
    {
        if (backend->backend() == ep)
        {
            return backend;
        }
    }
    return nullptr;
}

bool PgRWSplitSession::prepare_backend(PgBackend* backend)
{
    if (!backend->can_connect())
    {
        return false;
    }

    return backend->connect();
}

void PgRWSplitSession::lock_to_master(std::string_view reason)
{
    m_locked_to_master = true;
    m_lock_reason = reason;
    MXB_INFO("Session locked to master: %s", std::string(reason).c_str());
}

void PgRWSplitSession::update_statistics(uint8_t target)
{
    ++m_session_queries;

    // Note: Statistics record the logical routing target determined by routing rules,
    // not the actual backend used. For example, if the target is SLAVE but no slave
    // is available and the query falls back to master, the statistic will still
    // count as SLAVE (the logical decision).
    if (target_is_master(target) || target_is_all(target))
    {
        mxb::atomic::add(&m_router->stats().n_master, 1, mxb::atomic::RELAXED);
    }
    else if (target_is_slave(target))
    {
        mxb::atomic::add(&m_router->stats().n_slave, 1, mxb::atomic::RELAXED);
    }

    mxb::atomic::add(&m_router->stats().n_queries, 1, mxb::atomic::RELAXED);
}


void PgRWSplitSession::send_response(GWBUF&& buffer, const mxs::ReplyRoute& route, const mxs::Reply& reply)
{
    RouterSession::clientReply(std::move(buffer), route, reply);
}

// Prepared statement management methods
PreparedStatementContext* PgRWSplitSession::get_prepared_stmt(const std::string& name)
{
    auto it = m_prepared_stmts.find(name);
    if (it != m_prepared_stmts.end())
    {
        return &it->second;
    }
    return nullptr;
}

PreparedStatementContext* PgRWSplitSession::create_prepared_stmt(const std::string& name,
                                                                 const std::string& query)
{
    auto& ctx = m_prepared_stmts[name];
    ctx.name = name;
    ctx.query = query;
    ctx.route_target = TARGET_UNDEFINED;
    ctx.is_read_only = false;
    ctx.parse_backend = nullptr;
    return &ctx;
}

void PgRWSplitSession::remove_prepared_stmt(const std::string& name)
{
    m_prepared_stmts.erase(name);
}

void PgRWSplitSession::clear_unnamed_prepared_stmt()
{
    // Per PostgreSQL protocol: unnamed prepared statements are cleared on Sync
    m_prepared_stmts.erase("");
}
