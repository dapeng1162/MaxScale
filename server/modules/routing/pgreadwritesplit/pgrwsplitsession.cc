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

    // Suppress auto-replayed ParseComplete / BindComplete responses
    uint8_t resp_cmd = packet.empty() ? 0 : packet[0];
    if (suppress_replay_response(backend, resp_cmd))
    {
        return true;
    }

    // Clear extended query state when ReadyForQuery is received.
    // This indicates the end of an Extended Query batch.
    if (reply.is_complete() && m_ext_state != ExtQueryState::IDLE)
    {
        MXB_INFO("Extended query batch complete on '%s'", backend->name());
        clear_extended_query_state();
    }

    return RouterSession::clientReply(std::move(packet), down, reply);
}

bool PgRWSplitSession::handle_master_failure(PgBackend* backend)
{
    PgBackend* old_master = m_current_master;
    m_current_master = nullptr;

    if (!m_config->master_reconnection)
    {
        std::string errmsg = get_master_routing_failure(false, old_master, nullptr);
        MXB_ERROR("%s", errmsg.c_str());
        return false;
    }

    // Try to find a new master among remaining backends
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
    return true;
}

void PgRWSplitSession::remove_backend_mappings(PgBackend* backend)
{
    // If the failing backend was our extended query backend, clear the state
    if (backend == m_ext_backend)
    {
        MXB_INFO("Extended query backend '%s' failed, clearing state", backend->name());
        clear_extended_query_state();
    }

    // Remove any statement/portal mappings pointing to the failed backend
    for (auto it = m_stmt_backends.begin(); it != m_stmt_backends.end();)
    {
        if (it->second == backend)
        {
            it = m_stmt_backends.erase(it);
        }
        else
        {
            ++it;
        }
    }

    for (auto it = m_portal_backends.begin(); it != m_portal_backends.end();)
    {
        if (it->second == backend)
        {
            it = m_portal_backends.erase(it);
        }
        else
        {
            ++it;
        }
    }

    // Clear any replay state for the failed backend
    m_replay_states.erase(backend);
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

    // Handle master failure first - may decide to close the session
    if (backend == m_current_master)
    {
        if (!handle_master_failure(backend))
        {
            return false;
        }
    }

    // Clean up any state tied to the failing backend
    remove_backend_mappings(backend);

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


// ===== Extended Query Protocol routing implementation =====

bool PgRWSplitSession::route_extended_query(GWBUF&& packet)
{
    uint8_t cmd = packet[0];
    PgBackend* backend = nullptr;

    switch (cmd)
    {
    case pg::PARSE:
        {
            std::unique_ptr<RoutingContext> routing_ctx;
            uint8_t target = TARGET_MASTER;

            // If already in an extended query sequence, route to the same backend.
            // This handles pipeline mode where multiple Parse/Bind/Execute sequences
            // are sent before a single Sync.
            if (m_ext_state == ExtQueryState::IN_EXTENDED_QUERY && m_ext_backend)
            {
                backend = m_ext_backend;
                MXB_INFO("PARSE routed to pinned backend '%s'", backend->name());
            }
            else
            {
                // Parse contains SQL text, classify it and route like a normal query
                ExplainCtx ctx(this, packet);
                routing_ctx = resolve_route(packet, ctx);
                target = routing_ctx->target;

                if (target == TARGET_ALL)
                {
                    return route_session_write(std::move(packet));
                }

                backend = select_backend(target, ctx);
                if (!backend)
                {
                    MXB_ERROR("No backend available for PARSE command");
                    return false;
                }

                // Use the temporary QUERY buffer for temp table tracking to avoid
                // CachingParser issues with Parse packet format (the ":P" suffix
                // convention for prepare packets doesn't match the PostgreSQL parser).
                if (routing_ctx->temp_buffer)
                {
                    track_temporary_table_lifecycle(*routing_ctx->temp_buffer, routing_ctx->query_type);
                }
                else
                {
                    track_temporary_table_lifecycle(packet, routing_ctx->query_type);
                }
            }

            // Extract statement name from Parse packet
            auto ptr = packet.data() + pg::HEADER_LEN;
            auto stmt_name = pg::get_string(ptr);

            if (stmt_name.empty())
            {
                // Unnamed prepared statement: pin backend for this extended query sequence
                m_ext_backend = backend;
                m_ext_state = ExtQueryState::IN_EXTENDED_QUERY;
                MXB_INFO("PARSE unnamed statement pinned to '%s'", backend->name());
            }
            else
            {
                // Named prepared statement: record mapping
                record_stmt_backend(std::string(stmt_name), backend);
                // Also pin for current extended query sequence in case client
                // sends Bind/Execute without an explicit Sync in between (pipeline-like)
                m_ext_backend = backend;
                m_ext_state = ExtQueryState::IN_EXTENDED_QUERY;
                MXB_INFO("PARSE named statement '%s' recorded on '%s'",
                         std::string(stmt_name).c_str(), backend->name());

                // Cache PARSE packet for auto-replay on backend change
                if (m_config->reuse_ps)
                {
                    uint32_t qt = routing_ctx ? routing_ctx->query_type : 0;
                    cache_parse_packet(std::string(stmt_name), packet, qt, target);
                }
            }
        }
        break;

    case pg::BIND:
        {
            std::string portal_name = extract_portal_name(packet, pg::BIND);
            std::string stmt_name = extract_bind_stmt_name(packet);

            if (!stmt_name.empty())
            {
                backend = get_stmt_backend(stmt_name);

                // Original backend gone? Try cache-driven routing
                if (!backend && m_config->reuse_ps)
                {
                    auto ps_it = m_ps_cache.find(stmt_name);
                    if (ps_it != m_ps_cache.end())
                    {
                        {
                            ExplainCtx ctx(this, packet);
                            backend = select_backend(ps_it->second.target, ctx);
                        }
                        if (backend && !replay_parse_if_needed(stmt_name, backend))
                        {
                            backend = nullptr;
                        }
                    }
                }
            }

            if (!backend && m_ext_state == ExtQueryState::IN_EXTENDED_QUERY)
            {
                backend = m_ext_backend;
            }

            if (!backend)
            {
                backend = select_master();
                MXB_INFO("BIND fallback to master (no statement mapping)");
            }

            // Record portal mapping (only for named portals)
            if (!portal_name.empty())
            {
                record_portal_backend(portal_name, backend);
            }

            // Cache BIND packet for auto-replay
            if (m_config->reuse_ps && !portal_name.empty())
            {
                cache_bind_packet(portal_name, stmt_name, packet);
            }

            // Ensure backend stays pinned
            m_ext_backend = backend;
            m_ext_state = ExtQueryState::IN_EXTENDED_QUERY;
            MXB_INFO("BIND portal '%s' to statement '%s' on '%s'",
                     portal_name.c_str(), stmt_name.c_str(), backend->name());
        }
        break;

    case pg::EXECUTE:
        {
            std::string portal_name = extract_portal_name(packet, pg::EXECUTE);

            if (!portal_name.empty())
            {
                backend = get_portal_backend(portal_name);

                // Original backend gone? Try cache-driven routing
                if (!backend && m_config->reuse_ps)
                {
                    auto portal_it = m_portal_cache.find(portal_name);
                    if (portal_it != m_portal_cache.end())
                    {
                        auto ps_it = m_ps_cache.find(portal_it->second.stmt_name);
                        if (ps_it != m_ps_cache.end())
                        {
                            {
                                ExplainCtx ctx(this, packet);
                                backend = select_backend(ps_it->second.target, ctx);
                            }
                            if (backend && !replay_parse_and_bind(portal_name, backend))
                            {
                                backend = nullptr;
                            }
                        }
                    }
                }
            }

            if (!backend && m_ext_state == ExtQueryState::IN_EXTENDED_QUERY)
            {
                backend = m_ext_backend;
            }

            if (!backend)
            {
                backend = select_master();
                MXB_INFO("EXECUTE fallback to master (no portal mapping)");
            }

            MXB_INFO("EXECUTE portal '%s' on '%s'", portal_name.c_str(), backend->name());
        }
        break;

    case pg::DESCRIBE:
        {
            std::string desc_name;
            char desc_type = 0;

            if (packet.length() > pg::HEADER_LEN)
            {
                desc_type = static_cast<char>(packet.data()[pg::HEADER_LEN]);
                auto ptr = packet.data() + pg::HEADER_LEN + 1;
                desc_name = std::string(pg::get_string(ptr));

                if (desc_type == 'S')
                {
                    backend = get_stmt_backend(desc_name);

                    // Original backend gone? Replay PARSE on new backend
                    if (!backend && m_config->reuse_ps)
                    {
                        auto ps_it = m_ps_cache.find(desc_name);
                        if (ps_it != m_ps_cache.end())
                        {
                            {
                                ExplainCtx ctx(this, packet);
                                backend = select_backend(ps_it->second.target, ctx);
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
                    backend = get_portal_backend(desc_name);

                    // Original backend gone? Replay PARSE+BIND on new backend
                    if (!backend && m_config->reuse_ps)
                    {
                        auto portal_it = m_portal_cache.find(desc_name);
                        if (portal_it != m_portal_cache.end())
                        {
                            auto ps_it = m_ps_cache.find(portal_it->second.stmt_name);
                            if (ps_it != m_ps_cache.end())
                            {
                                {
                                    ExplainCtx ctx(this, packet);
                                    backend = select_backend(ps_it->second.target, ctx);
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

            if (!backend && m_ext_state == ExtQueryState::IN_EXTENDED_QUERY)
            {
                backend = m_ext_backend;
            }

            if (!backend)
            {
                backend = select_master();
                MXB_INFO("DESCRIBE fallback to master (no mapping)");
            }
        }
        break;

    case pg::CLOSE:
        {
            if (packet.length() > pg::HEADER_LEN)
            {
                char type = static_cast<char>(packet.data()[pg::HEADER_LEN]);
                auto ptr = packet.data() + pg::HEADER_LEN + 1;
                auto name = pg::get_string(ptr);

                if (type == 'S')
                {
                    remove_stmt_mapping(std::string(name));
                    if (m_config->reuse_ps)
                    {
                        remove_ps_cache_entry(std::string(name));
                    }
                }
                else if (type == 'P')
                {
                    remove_portal_mapping(std::string(name));
                    if (m_config->reuse_ps)
                    {
                        remove_portal_cache_entry(std::string(name));
                    }
                }
            }

            if (m_ext_state == ExtQueryState::IN_EXTENDED_QUERY)
            {
                backend = m_ext_backend;
            }
            else
            {
                backend = select_master();
            }
        }
        break;

    case pg::FLUSH:
        {
            if (m_ext_state == ExtQueryState::IN_EXTENDED_QUERY)
            {
                backend = m_ext_backend;
            }
            else
            {
                backend = select_master();
            }
        }
        break;

    case pg::SYNC:
        {
            if (m_ext_state == ExtQueryState::IN_EXTENDED_QUERY)
            {
                backend = m_ext_backend;
            }
            else
            {
                backend = select_master();
            }
            // Don't clear state here - wait for ReadyForQuery response
        }
        break;

    default:
        backend = select_master();
        break;
    }

    if (!backend)
    {
        MXB_ERROR("No backend available for Extended Query command '%c'", static_cast<char>(cmd));
        return false;
    }

    return route_to_backend(std::move(packet), backend);
}

PgBackend* PgRWSplitSession::get_stmt_backend(const std::string& stmt_name)
{
    auto it = m_stmt_backends.find(stmt_name);
    if (it != m_stmt_backends.end())
    {
        return it->second;
    }
    return nullptr;
}

PgBackend* PgRWSplitSession::get_portal_backend(const std::string& portal_name)
{
    auto it = m_portal_backends.find(portal_name);
    if (it != m_portal_backends.end())
    {
        return it->second;
    }
    return nullptr;
}

void PgRWSplitSession::record_stmt_backend(const std::string& stmt_name, PgBackend* backend)
{
    m_stmt_backends[stmt_name] = backend;
}

void PgRWSplitSession::record_portal_backend(const std::string& portal_name, PgBackend* backend)
{
    m_portal_backends[portal_name] = backend;
}

void PgRWSplitSession::clear_extended_query_state()
{
    m_ext_state = ExtQueryState::IDLE;
    m_ext_backend = nullptr;
}

void PgRWSplitSession::remove_stmt_mapping(const std::string& stmt_name)
{
    m_stmt_backends.erase(stmt_name);
    if (m_config->reuse_ps)
    {
        remove_ps_cache_entry(stmt_name);
    }
}

void PgRWSplitSession::remove_portal_mapping(const std::string& portal_name)
{
    m_portal_backends.erase(portal_name);
    if (m_config->reuse_ps)
    {
        remove_portal_cache_entry(portal_name);
    }
}

std::string PgRWSplitSession::extract_bind_stmt_name(const GWBUF& buffer)
{
    std::string stmt_name;
    if (buffer.length() > pg::HEADER_LEN)
    {
        auto ptr = buffer.data() + pg::HEADER_LEN;
        // Skip portal name (first null-terminated string)
        auto portal_name = pg::get_string(ptr);
        ptr += portal_name.size() + 1;
        // Next is statement name
        if (ptr < buffer.end())
        {
            stmt_name = std::string(pg::get_string(ptr));
        }
    }
    return stmt_name;
}

std::string PgRWSplitSession::extract_portal_name(const GWBUF& buffer, uint8_t cmd)
{
    std::string portal_name;
    if (buffer.length() > pg::HEADER_LEN)
    {
        auto ptr = buffer.data() + pg::HEADER_LEN;
        if (cmd == pg::BIND || cmd == pg::EXECUTE)
        {
            portal_name = std::string(pg::get_string(ptr));
        }
    }
    return portal_name;
}

//
// PS Cache and auto-replay helpers
//

void PgRWSplitSession::cache_parse_packet(const std::string& stmt_name,
                                          const GWBUF& packet,
                                          uint32_t query_type,
                                          uint8_t target)
{
    if (stmt_name.empty())
    {
        return;
    }

    PsCacheEntry entry;
    entry.parse_packet = packet.deep_clone();
    entry.query_type = query_type;
    entry.target = target;
    m_ps_cache[stmt_name] = std::move(entry);

    MXB_INFO("Cached PARSE packet for statement '%s'", stmt_name.c_str());
}

void PgRWSplitSession::cache_bind_packet(const std::string& portal_name,
                                         const std::string& stmt_name,
                                         const GWBUF& packet)
{
    if (portal_name.empty())
    {
        return;
    }

    PortalCacheEntry entry;
    entry.stmt_name = stmt_name;
    entry.bind_packet = packet.deep_clone();
    m_portal_cache[portal_name] = std::move(entry);

    MXB_INFO("Cached BIND packet for portal '%s' (statement '%s')",
             portal_name.c_str(), stmt_name.c_str());
}

void PgRWSplitSession::remove_ps_cache_entry(const std::string& stmt_name)
{
    m_ps_cache.erase(stmt_name);

    // Also remove any portals associated with this statement
    for (auto it = m_portal_cache.begin(); it != m_portal_cache.end();)
    {
        if (it->second.stmt_name == stmt_name)
        {
            it = m_portal_cache.erase(it);
        }
        else
        {
            ++it;
        }
    }

    MXB_INFO("Removed PS cache entry for statement '%s'", stmt_name.c_str());
}

void PgRWSplitSession::remove_portal_cache_entry(const std::string& portal_name)
{
    m_portal_cache.erase(portal_name);
    MXB_INFO("Removed portal cache entry for portal '%s'", portal_name.c_str());
}

void PgRWSplitSession::clear_ps_cache()
{
    m_ps_cache.clear();
    m_portal_cache.clear();
    m_replay_states.clear();
}

bool PgRWSplitSession::replay_parse_if_needed(const std::string& stmt_name, PgBackend* backend)
{
    if (!backend || stmt_name.empty())
    {
        return false;
    }

    // Already present on this backend?
    if (get_stmt_backend(stmt_name) == backend)
    {
        return true;
    }

    auto it = m_ps_cache.find(stmt_name);
    if (it == m_ps_cache.end())
    {
        MXB_WARNING("Cannot replay PARSE for '%s': not in cache", stmt_name.c_str());
        return false;
    }

    MXB_INFO("Replaying PARSE for statement '%s' on backend '%s'",
             stmt_name.c_str(), backend->name());

    track_replay_state(backend, 1, 0);

    if (!route_to_backend(it->second.parse_packet.shallow_clone(), backend))
    {
        MXB_ERROR("Failed to replay PARSE for '%s' on '%s'",
                  stmt_name.c_str(), backend->name());
        return false;
    }

    // Update mapping: statement now exists on this backend too
    record_stmt_backend(stmt_name, backend);
    return true;
}

bool PgRWSplitSession::replay_bind_if_needed(const std::string& portal_name, PgBackend* backend)
{
    if (!backend || portal_name.empty())
    {
        return false;
    }

    // Already present on this backend?
    if (get_portal_backend(portal_name) == backend)
    {
        return true;
    }

    auto it = m_portal_cache.find(portal_name);
    if (it == m_portal_cache.end())
    {
        MXB_WARNING("Cannot replay BIND for '%s': not in cache", portal_name.c_str());
        return false;
    }

    MXB_INFO("Replaying BIND for portal '%s' on backend '%s'",
             portal_name.c_str(), backend->name());

    track_replay_state(backend, 0, 1);

    if (!route_to_backend(it->second.bind_packet.shallow_clone(), backend))
    {
        MXB_ERROR("Failed to replay BIND for '%s' on '%s'",
                  portal_name.c_str(), backend->name());
        return false;
    }

    // Update mapping: portal now exists on this backend too
    record_portal_backend(portal_name, backend);
    return true;
}

bool PgRWSplitSession::replay_parse_and_bind(const std::string& portal_name, PgBackend* backend)
{
    if (!backend || portal_name.empty())
    {
        return false;
    }

    auto portal_it = m_portal_cache.find(portal_name);
    if (portal_it == m_portal_cache.end())
    {
        MXB_WARNING("Cannot replay PARSE+BIND for portal '%s': not in cache", portal_name.c_str());
        return false;
    }

    const auto& stmt_name = portal_it->second.stmt_name;

    bool ok = replay_parse_if_needed(stmt_name, backend);
    if (ok)
    {
        ok = replay_bind_if_needed(portal_name, backend);
    }

    return ok;
}

void PgRWSplitSession::track_replay_state(PgBackend* backend, int parse_count, int bind_count)
{
    auto& state = m_replay_states[backend];
    state.pending_parse_completes += parse_count;
    state.pending_bind_completes += bind_count;

    MXB_INFO("Replay state for '%s': pending ParseComplete=%d, BindComplete=%d",
             backend->name(), state.pending_parse_completes, state.pending_bind_completes);
}

bool PgRWSplitSession::suppress_replay_response(PgBackend* backend, uint8_t cmd)
{
    auto it = m_replay_states.find(backend);
    if (it == m_replay_states.end())
    {
        return false;
    }

    auto& state = it->second;

    // Replay failed: clear state and let client see the error
    if (cmd == pg::ERROR_RESPONSE)
    {
        MXB_INFO("Replay failed on '%s', clearing replay state", backend->name());
        m_replay_states.erase(it);
        return false; // Don't suppress ErrorResponse
    }

    if (cmd == pg::PARSE_COMPLETE && state.pending_parse_completes > 0)
    {
        state.pending_parse_completes--;
        MXB_INFO("Suppressing ParseComplete from '%s'", backend->name());
        if (state.pending_parse_completes == 0 && state.pending_bind_completes == 0)
        {
            m_replay_states.erase(it);
        }
        return true;
    }

    if (cmd == pg::BIND_COMPLETE && state.pending_bind_completes > 0)
    {
        state.pending_bind_completes--;
        MXB_INFO("Suppressing BindComplete from '%s'", backend->name());
        if (state.pending_parse_completes == 0 && state.pending_bind_completes == 0)
        {
            m_replay_states.erase(it);
        }
        return true;
    }

    return false;
}
