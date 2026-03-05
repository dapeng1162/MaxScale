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

    // Determine routing target (logs decisions internally)
    // Returns RoutingContext containing all routing decision info
    auto routing_ctx = resolve_route(packet, ctx);
    uint8_t target = routing_ctx->target;
    PgBackend* backend = nullptr;

    // Handle simple query
    if (cmd == pg::QUERY)
    {
        // Select backend based on routing target
        backend = select_backend(target, ctx);
        if (!backend)
        {
            MXB_ERROR("No backend available for target type %s", target_to_string(target));
            return false;
        }
    }
    else
    {
        // For all other commands (including Extended Query Protocol commands),
        // route to master for safety.
        // Extended Query Protocol (Parse/Bind/Execute/Sync/Close/Describe) is not
        // fully supported yet and will be routed to master.
        // TODO: Add full Extended Query Protocol support with proper routing logic.
        if (!m_current_master)
        {
            std::string errmsg = get_master_routing_failure(false, nullptr, nullptr);
            MXB_ERROR("%s", errmsg.c_str());
            return false;
        }
        backend = m_current_master;
    }
    
    // Log query info - only compute when info logging is enabled
    if (mxb_log_should_log(LOG_INFO))
    {
        std::string_view sql_view = pg::get_sql(packet);
        size_t sql_len = sql_view.length();
        std::string sql_str = sql_len == 0 ? "<empty>"
            : std::string(sql_view.substr(0, std::min(sql_len, size_t(1024))));
        MXB_INFO("Routing cmd:%s, len:%zu, trx:%s, target:%s to node:%s, sql[%s]",
                    pg::client_command_to_str(cmd),
                    sql_len,
                    routing_ctx ? (routing_ctx->trx_open
                        ? (routing_ctx->trx_read_only ? "readonly" : "active")
                        : "not_active") : "unknown",
                    target_to_str(target).c_str(),
                    backend->name(),
                    sql_str.c_str());
    }

    return route_to_backend(std::move(packet), backend);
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

std::unique_ptr<RoutingContext> PgRWSplitSession::resolve_route(const GWBUF& buffer, ExplainCtx& ctx)
{
    std::unique_ptr<RoutingContext> routing_ctx;
    uint8_t cmd = buffer.empty() ? 0 : buffer[0];
    routing_ctx = std::make_unique<RoutingContext>(buffer, this, &ctx, parser());
    // Only handle simple query commands
    if (cmd == pg::QUERY)
    {
        // Build routing context for simple queries
       
        RuleChain chain;
        chain.apply(*routing_ctx);
    }

    // Update statistics based on logical routing target
    update_statistics(routing_ctx ? routing_ctx->target : static_cast<uint8_t>(TARGET_UNDEFINED));

    return routing_ctx;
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
    // Read transaction state from reply variable set by postgres protocol module
    // The variable is set when ReadyForQuery message is received
    if (auto trx_state = reply.get_variable("trx_state"); !trx_state.empty())
    {
        // 'I' = Idle (not in a transaction), 'T' = In a transaction block, 'E' = In a failed transaction
        m_trx_tracker.update_from_ready_for_query(trx_state[0]);
    }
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

