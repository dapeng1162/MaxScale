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

    // If a session command is still being executed, queue the new query.
    // Session commands are executed serially: a new one cannot start until
    // the previous one has received its replier response.
    if (m_current_sescmd.has_value() || !m_query_queue.empty())
    {
        MXB_INFO("New query received while session command is active, queuing.");
        m_query_queue.emplace_back(std::move(packet));
        return true;
    }

    // Get command type
    uint8_t cmd = packet.length() > 0 ? packet[0] : 0;

    // Normal processing with ExplainCtx for automatic log management
    // ExplainCtx constructor will derive query/cmd from packet, clear decision log
    ExplainCtx ctx(this, packet);

    // Determine routing target (logs decisions internally)
    // Returns RoutingContext containing all routing decision info.
    // For non-QUERY commands, target is set to MASTER as a safe default.
    auto routing_ctx = resolve_route(packet, ctx);
    uint8_t target = routing_ctx->target;

    // Handle session-write broadcast (only possible for QUERY commands)
    if (target == TARGET_ALL)
    {
        return route_session_write(std::move(packet));
    }

    // Select backend based on routing target.
    // Non-QUERY commands resolve to TARGET_MASTER in resolve_route().
    PgBackend* backend = select_backend(target, ctx);
    if (!backend)
    {
        MXB_ERROR("No backend available for target type %s", target_to_string(target));
        return false;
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

    track_temporary_table_lifecycle(packet, routing_ctx->query_type);

    return route_to_backend(std::move(packet), backend);
}

void PgRWSplitSession::track_temporary_table_lifecycle(const GWBUF& packet, uint32_t query_type)
{
    if (PgQueryClassifier::creates_temporary_table(query_type))
    {
        auto table_names = m_query_classifier.get_table_names(packet, parser());
        for (const auto& tn : table_names)
        {
            m_tmp_table_names.insert(std::string(tn.table));
        }
        MXB_INFO("Created temp table(s), session now has %zu temp table(s)",
                 m_tmp_table_names.size());
    }
    else if (PgQueryClassifier::get_operation(packet, parser()) == mxs::sql::OP_DROP_TABLE)
    {
        auto table_names = m_query_classifier.get_table_names(packet, parser());
        for (const auto& tn : table_names)
        {
            m_tmp_table_names.erase(std::string(tn.table));
        }
        MXB_INFO("Dropped table(s), session now has %zu temp table(s)",
                 m_tmp_table_names.size());
    }
}

bool PgRWSplitSession::route_session_write(GWBUF&& buffer)
{
    // Session commands are executed STRICTLY SERIALLY.
    // A new session command can only start after the previous one has
    // fully completed (i.e. the replier's response has been received).
    // This invariant is enforced by routeQuery(), which queues any new
    // query while m_current_sescmd is active.
    mxb_assert(!m_current_sescmd.has_value());

    MXB_INFO("Session write, routing to all servers.");

    // Choose a replier: prefer master, then last used backend, then first in-use backend
    PgBackend* replier = nullptr;
    for (PgBackend* backend : m_raw_backends)
    {
        if (backend->in_use())
        {
            if (!replier || backend == m_current_master)
            {
                replier = backend;
            }
        }
    }

    if (!replier)
    {
        MXB_ERROR("No backend available for session command broadcast");
        return false;
    }

    // Build the active SessionCommand context
    SessionCommand cmd;
    cmd.sql = std::string(pg::get_sql(buffer));
    cmd.pg_command = buffer.empty() ? 0 : buffer[0];
    cmd.replier = replier;

    // Broadcast to all in-use backends
    bool ok = true;
    for (PgBackend* backend : m_raw_backends)
    {
        if (backend->in_use())
        {
            mxs::Backend::response_type type = (backend == replier)
                ? mxs::Backend::EXPECT_RESPONSE
                : mxs::Backend::IGNORE_RESPONSE;

            if (!backend->write(buffer.shallow_clone(), type))
            {
                MXB_ERROR("Failed to execute session command in %s", backend->name());
                backend->close();

                if (backend == replier)
                {
                    ok = false;
                }
            }
        }
    }

    if (ok)
    {
        // expected_responses must match the number of in-use backends we broadcast to,
        // so that clientReply() knows when all responses have arrived.
        int count = 0;
        for (PgBackend* backend : m_raw_backends)
        {
            if (backend->in_use())
            {
                ++count;
            }
        }
        cmd.expected_responses = count;
        m_current_sescmd = std::move(cmd);
        MXB_INFO("Session command broadcast started, expecting response from '%s'",
                 replier->name());
    }
    else
    {
        MXB_ERROR("Session command broadcast failed");
    }

    return ok;
}

bool PgRWSplitSession::route_stored_query()
{
    if (m_query_queue.empty())
    {
        return true;
    }

    MXB_INFO(">>> Routing stored queries");

    while (!m_query_queue.empty())
    {
        auto query = std::move(m_query_queue.front());
        m_query_queue.pop_front();

        // Store the queue locally to prevent recursive calls
        decltype(m_query_queue) temp_storage;
        temp_storage.swap(m_query_queue);

        if (!routeQuery(std::move(query)))
        {
            return false;
        }

        if (m_query_queue.empty())
        {
            // Query successfully routed and no responses are expected
            m_query_queue.swap(temp_storage);
        }
        else
        {
            // Routing was stopped, wait for a response before retrying
            temp_storage.push_front(std::move(m_query_queue.front()));
            m_query_queue = std::move(temp_storage);
            break;
        }
    }

    MXB_INFO("<<< Stored queries routed");
    return true;
}

void PgRWSplitSession::replay_session_commands(PgBackend* backend)
{
    if (m_sescmd_history.empty() || !backend || !backend->in_use())
    {
        return;
    }

    MXB_INFO("Replaying %zu session commands to new backend '%s'",
             m_sescmd_history.size(), backend->name());

    for (const auto& cmd : m_sescmd_history)
    {
        GWBUF buffer = pg::create_query_packet(cmd.sql);
        if (!backend->write(std::move(buffer), mxs::Backend::IGNORE_RESPONSE))
        {
            MXB_ERROR("Failed to replay session command '%s' to %s",
                      cmd.sql.c_str(), backend->name());
            backend->close();
            break;
        }
    }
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

    // Update transaction tracker from reply variable set by postgres protocol module
    update_trx_state_from_response(reply);

    // Handle session command broadcast responses
    if (m_current_sescmd.has_value())
    {
        if (backend == m_current_sescmd->replier)
        {
            if (reply.is_complete())
            {
                --m_current_sescmd->expected_responses;
                backend->ack_write();

                // Session command completed, move to history and route any queued queries
                if (m_current_sescmd->expected_responses == 0)
                {
                    // Save completed command to history for future backend replay
                    SessionCommand completed = std::move(*m_current_sescmd);
                    completed.expected_responses = 0;
                    completed.replier = nullptr;
                    m_sescmd_history.push_back(std::move(completed));

                    if (m_sescmd_history.size() > MAX_SESCMD_HISTORY)
                    {
                        m_sescmd_history.erase(m_sescmd_history.begin());
                    }

                    m_current_sescmd.reset();

                    if (!m_query_queue.empty())
                    {
                        RouterSession::clientReply(std::move(packet), down, reply);
                        return route_stored_query();
                    }
                }
            }

            return RouterSession::clientReply(std::move(packet), down, reply);
        }
        else
        {
            // Discard response from non-replier backends
            if (reply.is_complete())
            {
                --m_current_sescmd->expected_responses;
                backend->ack_write();
            }
            return true;
        }
    }

    // For non-session-command responses, check if this should be ignored
    // (e.g., backlog replay of session commands).
    // This check must come after the broadcast handling above.
    if (backend->should_ignore_response())
    {
        if (reply.is_complete())
        {
            backend->ack_write();
        }
        return true;
    }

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
    else
    {
        // Non-QUERY commands (Extended Query Protocol, etc.) route to master for safety.
        // TODO: Add full Extended Query Protocol support with proper routing logic.
        routing_ctx->target = TARGET_MASTER;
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



void PgRWSplitSession::update_trx_state_from_response(const mxs::Reply& reply)
{
    // Read transaction state from reply using efficient char field.
    // This is PostgreSQL specific - MySQL uses server_status() with SERVER_STATUS_IN_TRANS flag instead.
    // PostgreSQL ReadyForQuery status:
    //   - 'I' = Idle (not in a transaction)
    //   - 'T' = In a transaction block
    //   - 'E' = In a failed transaction block
    if (char state = reply.trx_state(); state != 0)
    {
        m_trx_tracker.update_from_ready_for_query(state);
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

    if (!backend->connect())
    {
        return false;
    }

    // Replay session command history to new backend to synchronize state
    replay_session_commands(backend);

    return true;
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

