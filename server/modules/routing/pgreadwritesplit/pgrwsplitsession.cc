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
    m_backend_mgr.initialize(endpoints);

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

    // Extended Query Protocol messages need special routing
    if (cmd == pg::PARSE || cmd == pg::BIND || cmd == pg::EXECUTE
        || cmd == pg::DESCRIBE || cmd == pg::CLOSE || cmd == pg::FLUSH || cmd == pg::SYNC)
    {
        return route_extended_query(std::move(packet));
    }

    return route_simple_query(std::move(packet));
}

bool PgRWSplitSession::route_simple_query(GWBUF&& packet)
{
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
    PgBackend* backend = m_backend_mgr.select_backend(target, *m_config, ctx);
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
    for (PgBackend* backend : m_backend_mgr.all())
    {
        if (backend->in_use())
        {
            if (!replier || backend == m_backend_mgr.current_master())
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
    for (PgBackend* backend : m_backend_mgr.all())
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
        for (PgBackend* backend : m_backend_mgr.all())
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
    auto* backend = m_backend_mgr.get_by_endpoint(down.endpoint());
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

    // Suppress auto-replayed ParseComplete / BindComplete responses.
    // These are single-message packets (5 bytes each). If they are bundled with
    // other responses (e.g. RowDescription, CommandComplete), strip the
    // suppressed message and forward the rest so the client does not hang.
    uint8_t resp_cmd = packet.empty() ? 0 : packet[0];
    if (m_ps_cache_mgr.suppress_response(backend, resp_cmd))
    {
        if (packet.length() == pg::HEADER_LEN)
        {
            return true;
        }
        else if (packet.length() > pg::HEADER_LEN)
        {
            packet.split(pg::HEADER_LEN);
            resp_cmd = packet.empty() ? 0 : packet[0];
        }
    }

    // Clear extended query state when ReadyForQuery is received.
    // This indicates the end of an Extended Query batch.
    if (reply.is_complete() && !m_ext_query_sm.is_idle())
    {
        MXB_INFO("Extended query batch complete on '%s'", backend->name());
        m_ext_query_sm.on_batch_complete();
    }

    return RouterSession::clientReply(std::move(packet), down, reply);
}

bool PgRWSplitSession::handle_master_failure(PgBackend* backend)
{
    PgBackend* old_master = m_backend_mgr.current_master();
    m_backend_mgr.set_current_master(nullptr);

    if (!m_config->master_reconnection)
    {
        std::string errmsg = get_master_routing_failure(m_backend_mgr.count(), old_master, nullptr);
        MXB_ERROR("%s", errmsg.c_str());
        return false;
    }

    // Try to find a new master among remaining backends
    m_backend_mgr.set_current_master(m_backend_mgr.find_new_master(backend));

    if (!m_backend_mgr.current_master())
    {
        std::string errmsg = get_master_routing_failure(m_backend_mgr.count(), old_master, nullptr);
        MXB_ERROR("%s", errmsg.c_str());
        return false;
    }

    MXB_INFO("Switched to new master: %s", m_backend_mgr.current_master()->name());
    return true;
}

void PgRWSplitSession::remove_backend_mappings(PgBackend* backend)
{
    // Remove extended query state and mappings tied to the failing backend
    m_ext_query_sm.remove_backend(backend);

    // Clear any replay state for the failed backend
    m_ps_cache_mgr.clear_replay_state(backend);
}

bool PgRWSplitSession::handleError(mxs::ErrorType type,
                                   const std::string& message,
                                   mxs::Endpoint* pProblem,
                                   const mxs::Reply& reply)
{
    auto* backend = m_backend_mgr.get_by_endpoint(pProblem);
    if (!backend)
    {
        MXB_ERROR("Error from unknown backend: %s", message.c_str());
        return true;
    }

    MXB_ERROR("Backend '%s' error: %s", backend->name(), message.c_str());

    // Handle master failure first - may decide to close the session
    bool session_should_close = false;
    if (backend == m_backend_mgr.current_master())
    {
        session_should_close = !handle_master_failure(backend);
    }

    // Clean up mappings so subsequent routing doesn't use the failed backend.
    remove_backend_mappings(backend);

    // Always close the backend to clean up ServerEndpoint::m_conn.
    // Use CLOSE_FATAL to prevent immediate re-selection; Backend::recover()
    // will reset the state when the server comes back up.
    // PgBackendConnection::error() checks dcb->is_open() to avoid double-close.
    backend->close(mxs::Backend::CLOSE_FATAL);

    return !session_should_close;
}

void PgRWSplitSession::endpointConnReleased(mxs::Endpoint* down)
{
    // Called when a connection is returned to the pool
    auto* backend = m_backend_mgr.get_by_endpoint(down);
    if (backend)
    {
        MXB_INFO("Connection to '%s' released to pool", backend->name());
    }
}

std::unique_ptr<RoutingContext> PgRWSplitSession::resolve_route(const GWBUF& buffer, ExplainCtx& ctx)
{
    std::unique_ptr<RoutingContext> routing_ctx;
    uint8_t cmd = buffer.empty() ? 0 : buffer[0];

    if (cmd == pg::PARSE)
    {
        // Create a temporary Query packet for classification to avoid
        // caching parser issues with Parse packet format (the caching parser
        // adds ":P" suffix for prepare packets, but the PostgreSQL parser
        // plugin doesn't include it in the canonical form).
        auto sql = pg::get_sql(buffer);
        if (!sql.empty())
        {
            auto tmp = std::make_unique<GWBUF>(pg::create_query_packet(sql));
            routing_ctx = std::make_unique<RoutingContext>(*tmp, this, &ctx, parser());
            routing_ctx->temp_buffer = std::move(tmp);
        }
    }

    if (!routing_ctx)
    {
        routing_ctx = std::make_unique<RoutingContext>(buffer, this, &ctx, parser());
    }

    // Handle simple query commands and Parse messages
    if (cmd == pg::QUERY || cmd == pg::PARSE)
    {
        // Build routing context for simple queries and Parse messages
        RuleChain chain;
        chain.apply(*routing_ctx);
    }
    else
    {
        // Non-QUERY/PARSE commands route to master for safety.
        routing_ctx->target = TARGET_MASTER;
    }

    // Update statistics based on logical routing target
    update_statistics(routing_ctx ? routing_ctx->target : static_cast<uint8_t>(TARGET_UNDEFINED));

    return routing_ctx;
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
    m_last_target = (backend == m_backend_mgr.current_master()) ? TARGET_MASTER : TARGET_SLAVE;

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


// ===== Extended Query Protocol routing implementation =====

bool PgRWSplitSession::route_extended_query(GWBUF&& packet)
{
    uint8_t cmd = packet[0];

    switch (cmd)
    {
    case pg::PARSE:    return route_parse(std::move(packet));
    case pg::BIND:     return route_bind(std::move(packet));
    case pg::EXECUTE:  return route_execute(std::move(packet));
    case pg::DESCRIBE: return route_describe(std::move(packet));
    case pg::CLOSE:    return route_close(std::move(packet));
    case pg::FLUSH:    return route_flush(std::move(packet));
    case pg::SYNC:     return route_sync(std::move(packet));
    default:
        {
            auto* backend = m_backend_mgr.select_master();
            if (!backend)
            {
                MXB_ERROR("No backend available for Extended Query command '%c'", static_cast<char>(cmd));
                return false;
            }
            return route_to_backend(std::move(packet), backend);
        }
    }
}

bool PgRWSplitSession::route_parse(GWBUF&& packet)
{
    std::unique_ptr<RoutingContext> routing_ctx;
    uint8_t target = TARGET_MASTER;
    PgBackend* backend = nullptr;

    // If already in an extended query sequence, route to the same backend.
    // This handles pipeline mode where multiple Parse/Bind/Execute sequences
    // are sent before a single Sync.
    if (!m_ext_query_sm.is_idle() && m_ext_query_sm.pinned())
    {
        backend = m_ext_query_sm.pinned();
        MXB_INFO("PARSE routed to pinned backend '%s'", backend->name());
    }
    else
    {
        ExplainCtx ctx(this, packet);
        routing_ctx = resolve_route(packet, ctx);
        target = routing_ctx->target;

        if (target == TARGET_ALL)
        {
            return route_session_write(std::move(packet));
        }

        backend = m_backend_mgr.select_backend(target, *m_config, ctx);
        if (!backend)
        {
            MXB_ERROR("No backend available for PARSE command");
            return false;
        }

        if (routing_ctx->temp_buffer)
        {
            track_temporary_table_lifecycle(*routing_ctx->temp_buffer, routing_ctx->query_type);
        }
        else
        {
            track_temporary_table_lifecycle(packet, routing_ctx->query_type);
        }
    }

    auto stmt_name = ExtQueryStateMachine::extract_stmt_name(packet);

    if (stmt_name.empty())
    {
        m_ext_query_sm.pin(backend);
        MXB_INFO("PARSE unnamed statement pinned to '%s'", backend->name());
    }
    else
    {
        m_ext_query_sm.record_stmt(stmt_name, backend);
        m_ext_query_sm.pin(backend);
        MXB_INFO("PARSE named statement '%s' recorded on '%s'",
                 stmt_name.c_str(), backend->name());

        if (m_config->reuse_ps)
        {
            uint32_t qt = routing_ctx ? routing_ctx->query_type : 0;
            m_ps_cache_mgr.cache_parse(stmt_name, packet, qt, target);
        }
    }

    return route_to_backend(std::move(packet), backend);
}

bool PgRWSplitSession::route_bind(GWBUF&& packet)
{
    std::string portal_name = ExtQueryStateMachine::extract_portal_name(packet, pg::BIND);
    std::string stmt_name = ExtQueryStateMachine::extract_bind_stmt_name(packet);
    PgBackend* backend = nullptr;
    bool replay_needed = false;

    if (!stmt_name.empty())
    {
        backend = m_ext_query_sm.get_stmt(stmt_name);

        // If the cached statement is on master but a slave is available,
        // prefer the slave for reads. Only do this for read-target statements
        // to avoid unnecessary replay of write-target statements.
        if (backend && backend == m_backend_mgr.current_master())
        {
            auto ps_entry = m_ps_cache_mgr.find_ps(stmt_name);
            if (ps_entry && !target_is_master(ps_entry->target)
                && m_backend_mgr.select_slave(*m_config))
            {
                MXB_INFO("Statement '%s' cached on master but slave available, clearing mapping for re-route",
                         stmt_name.c_str());
                m_ext_query_sm.remove_stmt(stmt_name);
                backend = nullptr;
            }
        }

        if (!backend && m_config->reuse_ps)
        {
            auto ps_entry = m_ps_cache_mgr.find_ps(stmt_name);
            if (ps_entry)
            {
                {
                    ExplainCtx ctx(this, packet);
                    backend = m_backend_mgr.select_backend(ps_entry->target, *m_config, ctx);
                }
                replay_needed = true;
            }
        }
    }

    if (!backend && !m_ext_query_sm.is_idle())
    {
        backend = m_ext_query_sm.pinned();
    }

    if (!backend)
    {
        backend = m_backend_mgr.select_master();
        if (replay_needed && backend)
        {
            if (!replay_parse_if_needed(stmt_name, backend))
            {
                backend = nullptr;
            }
        }
        else
        {
            MXB_INFO("BIND fallback to master (no statement mapping)");
        }
    }
    else if (replay_needed)
    {
        if (!replay_parse_if_needed(stmt_name, backend))
        {
            backend = nullptr;
        }
    }

    if (!portal_name.empty())
    {
        m_ext_query_sm.record_portal(portal_name, backend);
    }

    if (m_config->reuse_ps && !portal_name.empty())
    {
        m_ps_cache_mgr.cache_bind(portal_name, stmt_name, packet);
    }

    if (!backend)
    {
        MXB_ERROR("BIND failed: no backend available for statement '%s'", stmt_name.c_str());
        return false;
    }

    m_ext_query_sm.pin(backend);
    MXB_INFO("BIND portal '%s' to statement '%s' on '%s'",
             portal_name.c_str(), stmt_name.c_str(), backend->name());

    return route_to_backend(std::move(packet), backend);
}

bool PgRWSplitSession::route_execute(GWBUF&& packet)
{
    std::string portal_name = ExtQueryStateMachine::extract_portal_name(packet, pg::EXECUTE);
    PgBackend* backend = nullptr;

    if (!portal_name.empty())
    {
        backend = m_ext_query_sm.get_portal(portal_name);

        // If the cached portal is on master but a slave is available,
        // prefer the slave for reads. Only do this for read-target statements.
        if (backend && backend == m_backend_mgr.current_master())
        {
            auto portal_entry = m_ps_cache_mgr.find_portal(portal_name);
            if (portal_entry)
            {
                auto ps_entry = m_ps_cache_mgr.find_ps(portal_entry->stmt_name);
                if (ps_entry && !target_is_master(ps_entry->target)
                    && m_backend_mgr.select_slave(*m_config))
                {
                    MXB_INFO("Portal '%s' cached on master but slave available, clearing mapping for re-route",
                             portal_name.c_str());
                    m_ext_query_sm.remove_portal(portal_name);
                    backend = nullptr;
                }
            }
        }

        if (!backend && m_config->reuse_ps)
        {
            auto portal_entry = m_ps_cache_mgr.find_portal(portal_name);
            if (portal_entry)
            {
                auto ps_entry = m_ps_cache_mgr.find_ps(portal_entry->stmt_name);
                if (ps_entry)
                {
                    {
                        ExplainCtx ctx(this, packet);
                        backend = m_backend_mgr.select_backend(ps_entry->target, *m_config, ctx);
                    }
                    if (backend && !replay_parse_and_bind(portal_name, backend))
                    {
                        backend = nullptr;
                    }
                }
            }
        }
    }

    if (!backend && !m_ext_query_sm.is_idle())
    {
        backend = m_ext_query_sm.pinned();
    }

    if (!backend)
    {
        backend = m_backend_mgr.select_master();
        MXB_INFO("EXECUTE fallback to master (no portal mapping)");
    }

    if (!backend)
    {
        MXB_ERROR("No backend available for EXECUTE");
        return false;
    }

    MXB_INFO("EXECUTE portal '%s' on '%s'", portal_name.c_str(), backend->name());
    return route_to_backend(std::move(packet), backend);
}

bool PgRWSplitSession::route_describe(GWBUF&& packet)
{
    std::string desc_name;
    char desc_type = 0;
    PgBackend* backend = nullptr;

    if (packet.length() > pg::HEADER_LEN)
    {
        desc_type = static_cast<char>(packet.data()[pg::HEADER_LEN]);
        auto ptr = packet.data() + pg::HEADER_LEN + 1;
        desc_name = std::string(pg::get_string(ptr));

        if (desc_type == 'S')
        {
            backend = m_ext_query_sm.get_stmt(desc_name);

            if (backend && backend == m_backend_mgr.current_master())
            {
                auto ps_entry = m_ps_cache_mgr.find_ps(desc_name);
                if (ps_entry && !target_is_master(ps_entry->target)
                    && m_backend_mgr.select_slave(*m_config))
                {
                    MXB_INFO("DESCRIBE stmt '%s' cached on master but slave available, clearing mapping",
                             desc_name.c_str());
                    m_ext_query_sm.remove_stmt(desc_name);
                    backend = nullptr;
                }
            }

            if (!backend && m_config->reuse_ps)
            {
                auto ps_entry = m_ps_cache_mgr.find_ps(desc_name);
                if (ps_entry)
                {
                    {
                        ExplainCtx ctx(this, packet);
                        backend = m_backend_mgr.select_backend(ps_entry->target, *m_config, ctx);
                    }
                    if (backend && !replay_parse_if_needed(desc_name, backend))
                    {
                        backend = nullptr;
                    }
                }
            }
        }
        else if (desc_type == 'P')
        {
            backend = m_ext_query_sm.get_portal(desc_name);

            if (backend && backend == m_backend_mgr.current_master())
            {
                auto portal_entry = m_ps_cache_mgr.find_portal(desc_name);
                if (portal_entry)
                {
                    auto ps_entry = m_ps_cache_mgr.find_ps(portal_entry->stmt_name);
                    if (ps_entry && !target_is_master(ps_entry->target)
                        && m_backend_mgr.select_slave(*m_config))
                    {
                        MXB_INFO("DESCRIBE portal '%s' cached on master but slave available, clearing mapping",
                                 desc_name.c_str());
                        m_ext_query_sm.remove_portal(desc_name);
                        backend = nullptr;
                    }
                }
            }

            if (!backend && m_config->reuse_ps)
            {
                auto portal_entry = m_ps_cache_mgr.find_portal(desc_name);
                if (portal_entry)
                {
                    auto ps_entry = m_ps_cache_mgr.find_ps(portal_entry->stmt_name);
                    if (ps_entry)
                    {
                        {
                            ExplainCtx ctx(this, packet);
                            backend = m_backend_mgr.select_backend(ps_entry->target, *m_config, ctx);
                        }
                        if (backend && !replay_parse_and_bind(desc_name, backend))
                        {
                            backend = nullptr;
                        }
                    }
                }
            }
        }
    }

    if (!backend && !m_ext_query_sm.is_idle())
    {
        backend = m_ext_query_sm.pinned();
    }

    if (!backend)
    {
        backend = m_backend_mgr.select_master();
        MXB_INFO("DESCRIBE fallback to master (no mapping)");
    }

    return route_to_backend(std::move(packet), backend);
}

bool PgRWSplitSession::route_close(GWBUF&& packet)
{
    PgBackend* backend = nullptr;

    if (packet.length() > pg::HEADER_LEN)
    {
        char type = static_cast<char>(packet.data()[pg::HEADER_LEN]);
        auto ptr = packet.data() + pg::HEADER_LEN + 1;
        auto name = pg::get_string(ptr);

        if (type == 'S')
        {
            m_ext_query_sm.remove_stmt(std::string(name));
            if (m_config->reuse_ps)
            {
                m_ps_cache_mgr.remove_stmt(std::string(name));
            }
        }
        else if (type == 'P')
        {
            m_ext_query_sm.remove_portal(std::string(name));
            if (m_config->reuse_ps)
            {
                m_ps_cache_mgr.remove_portal(std::string(name));
            }
        }
    }

    if (!m_ext_query_sm.is_idle())
    {
        backend = m_ext_query_sm.pinned();
    }
    else
    {
        backend = m_backend_mgr.select_master();
    }

    if (!backend)
    {
        MXB_ERROR("No backend available for CLOSE command");
        return false;
    }

    return route_to_backend(std::move(packet), backend);
}

bool PgRWSplitSession::route_flush(GWBUF&& packet)
{
    PgBackend* backend = nullptr;

    if (!m_ext_query_sm.is_idle())
    {
        backend = m_ext_query_sm.pinned();
    }
    else
    {
        backend = m_backend_mgr.select_master();
    }

    if (!backend)
    {
        MXB_ERROR("No backend available for FLUSH command");
        return false;
    }

    return route_to_backend(std::move(packet), backend);
}

bool PgRWSplitSession::route_sync(GWBUF&& packet)
{
    PgBackend* backend = nullptr;

    if (!m_ext_query_sm.is_idle())
    {
        backend = m_ext_query_sm.pinned();
    }
    else
    {
        backend = m_backend_mgr.select_master();
    }

    if (!backend)
    {
        MXB_ERROR("No backend available for SYNC command");
        return false;
    }

    // Don't clear state here - wait for ReadyForQuery response
    return route_to_backend(std::move(packet), backend);
}

//
// PS Cache and auto-replay helpers
//






bool PgRWSplitSession::replay_parse_if_needed(const std::string& stmt_name, PgBackend* backend)
{
    if (!backend || stmt_name.empty())
    {
        return false;
    }

    // Already present on this backend?
    if (m_ext_query_sm.get_stmt(stmt_name) == backend)
    {
        return true;
    }

    auto ps_entry = m_ps_cache_mgr.find_ps(stmt_name);
    if (!ps_entry)
    {
        MXB_WARNING("Cannot replay PARSE for '%s': not in cache", stmt_name.c_str());
        return false;
    }

    MXB_INFO("Replaying PARSE for statement '%s' on backend '%s'",
             stmt_name.c_str(), backend->name());

    m_ps_cache_mgr.track_replay(backend, 1, 0);

    if (!route_to_backend(ps_entry->parse_packet.shallow_clone(), backend))
    {
        MXB_ERROR("Failed to replay PARSE for '%s' on '%s'",
                  stmt_name.c_str(), backend->name());
        return false;
    }

    // Update mapping: statement now exists on this backend too
    m_ext_query_sm.record_stmt(stmt_name, backend);
    return true;
}

bool PgRWSplitSession::replay_bind_if_needed(const std::string& portal_name, PgBackend* backend)
{
    if (!backend || portal_name.empty())
    {
        return false;
    }

    // Already present on this backend?
    if (m_ext_query_sm.get_portal(portal_name) == backend)
    {
        return true;
    }

    auto portal_entry = m_ps_cache_mgr.find_portal(portal_name);
    if (!portal_entry)
    {
        MXB_WARNING("Cannot replay BIND for '%s': not in cache", portal_name.c_str());
        return false;
    }

    MXB_INFO("Replaying BIND for portal '%s' on backend '%s'",
             portal_name.c_str(), backend->name());

    m_ps_cache_mgr.track_replay(backend, 0, 1);

    if (!route_to_backend(portal_entry->bind_packet.shallow_clone(), backend))
    {
        MXB_ERROR("Failed to replay BIND for '%s' on '%s'",
                  portal_name.c_str(), backend->name());
        return false;
    }

    // Update mapping: portal now exists on this backend too
    m_ext_query_sm.record_portal(portal_name, backend);
    return true;
}

bool PgRWSplitSession::replay_parse_and_bind(const std::string& portal_name, PgBackend* backend)
{
    if (!backend || portal_name.empty())
    {
        return false;
    }

    auto portal_entry = m_ps_cache_mgr.find_portal(portal_name);
    if (!portal_entry)
    {
        MXB_WARNING("Cannot replay PARSE+BIND for portal '%s': not in cache", portal_name.c_str());
        return false;
    }

    const auto& stmt_name = portal_entry->stmt_name;

    bool ok = replay_parse_if_needed(stmt_name, backend);
    if (ok)
    {
        ok = replay_bind_if_needed(portal_name, backend);
    }

    return ok;
}


