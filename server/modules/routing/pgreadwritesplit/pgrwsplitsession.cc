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
    if (handle_explain_last_route(packet))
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
        uint8_t target = determine_route_target(packet, ctx);
        ctx.set_target(target);

        // Select backend (logs decisions internally)
        PgBackend* backend = select_backend(target, ctx);
        if (!backend)
        {
            MXB_ERROR("No backend available for target type %s", target_to_string(target));
            return false;
        }

        ctx.set_backend(backend);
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

    ctx.set_target(TARGET_MASTER);
    ctx.set_backend(m_current_master);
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
    else if (backend == m_current_slave)
    {
        // Slave failure - try to find another slave
        m_current_slave = nullptr;
        m_current_slave = select_slave();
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

uint8_t PgRWSplitSession::determine_route_target(const GWBUF& buffer, ExplainCtx& ctx)
{
    // Build routing context (initializes all fields from session state and logs initial context via ctx)
    RoutingContext routing_ctx(buffer, this, &ctx);

    // Execute rule chain (rules will log decisions via ctx)
    RuleChain chain;
    chain.apply(routing_ctx);

    // Log final target
    ctx.log(std::move(mxb::cat("Target: ", target_to_string(routing_ctx.target))));

    return routing_ctx.target;
}

PgBackend* PgRWSplitSession::select_backend(uint8_t target, ExplainCtx& ctx)
{
    PgBackend* backend = nullptr;

    if (target_is_master(target) || (target_is_all(target)))
    {
        backend = select_master();
        if (backend)
        {
            ctx.log(std::string("Target type: master"));
            ctx.log(std::move(mxb::cat("Selected backend: ", backend->name())));
        }
    }
    else if (target_is_slave(target))
    {
        backend = select_slave();
        if (backend)
        {
            ctx.log(std::string("Target type: slave"));
            if (backend == m_current_master)
            {
                ctx.log(std::string("Using master for reads (master_accept_reads enabled or no slave available)"));
            }
            else
            {
                ctx.log(std::move(mxb::cat("Selected slave: ", backend->name())));
            }
        }
    }

    if (!backend)
    {
        ctx.log(std::string("No backend available for target"));
    }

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

    // Update statistics
    if (backend == m_current_master)
    {
        update_statistics(TARGET_MASTER);
    }
    else
    {
        update_statistics(TARGET_SLAVE);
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

    // For Parse and Bind, we store and wait for Execute
    // For Execute, we determine routing and forward accumulated messages
    // For Sync, we need to broadcast to all backends that received prior messages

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
        return ok;
    }

    // For other extended query commands, route based on current state
    PgBackend* target = nullptr;

    if (cmd == pg::EXECUTE)
    {
        // Determine target based on the query type of the prepared statement
        // For simplicity, route to master if in transaction or locked, otherwise slave
        if (m_trx_tracker.is_trx_open() || is_locked_to_master())
        {
            target = select_master();
        }
        else
        {
            target = select_slave();
        }
    }
    else
    {
        // Parse/Bind: route to the same backend as Execute will use
        // For now, route to master to ensure consistency
        target = select_master();
    }

    if (!target)
    {
        MXB_ERROR("No backend available for extended query");
        return false;
    }

    return target->write(std::move(buffer));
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

    if (target_is_master(target))
    {
        mxb::atomic::add(&m_router->stats().n_master, 1, mxb::atomic::RELAXED);
    }
    else if (target_is_slave(target))
    {
        mxb::atomic::add(&m_router->stats().n_slave, 1, mxb::atomic::RELAXED);
    }
    else if (target_is_all(target))
    {
        mxb::atomic::add(&m_router->stats().n_all, 1, mxb::atomic::RELAXED);
    }

    mxb::atomic::add(&m_router->stats().n_queries, 1, mxb::atomic::RELAXED);
}

json_t* PgRWSplitSession::explain_last_route() const
{
    json_t* obj = json_object();

    json_object_set_new(obj, "query", json_string(m_last_query.c_str()));
    json_object_set_new(obj, "target", json_string(target_to_string(m_last_target)));
    json_object_set_new(obj, "backend", json_string(m_last_backend ? m_last_backend->name() : "none"));

    json_t* decisions = json_array();
    for (const auto& decision : m_decision_log)
    {
        json_array_append_new(decisions, json_string(decision.c_str()));
    }
    json_object_set_new(obj, "decisions", decisions);

    json_object_set_new(obj, "trx_open", json_boolean(m_trx_tracker.is_trx_open()));
    json_object_set_new(obj, "trx_read_only", json_boolean(m_trx_tracker.is_trx_read_only()));
    json_object_set_new(obj, "locked_to_master", json_boolean(m_locked_to_master));
    json_object_set_new(obj, "has_tmp_tables", json_boolean(m_has_tmp_tables));

    return obj;
}

bool PgRWSplitSession::is_explain_last_route(std::string_view sql)
{
    // Token-based parser for "select explain_last_route"
    // Uses first-character quick rejection following SetParser pattern

    // Quick rejection: minimum length is "select explain_last_route" = 6 + 1 + 18 = 25
    if (sql.length() < 25)
    {
        return false;
    }

    // First character quick rejection: must be 's' or 'S'
    char first = sql[0];
    if (first != 's' && first != 'S')
    {
        return false;
    }

    // Use TokenParser to match the two tokens
    TokenParser parser(sql);
    return parser.match_select_explain_last_route();
}

bool PgRWSplitSession::is_set_enable_explain_route(std::string_view sql, bool& enabled)
{
    // Token-based parser for "set enable_explain_route = true/false"
    // Uses first-character quick rejection following SetParser pattern

    // Quick rejection: minimum length is "set enable_explain_route = true" = 3 + 1 + 20 + 1 + 1 + 4 = 30
    if (sql.length() < 30)
    {
        return false;
    }

    // Use TokenParser to match the pattern
    TokenParser parser(sql);
    return parser.match_set_enable_explain_route(enabled);
}

bool PgRWSplitSession::handle_explain_last_route(const GWBUF& packet)
{
    // Check command type
    if (packet.empty() || packet[0] != pg::QUERY)
    {
        return false;
    }

    std::string_view sql = get_sql(packet);
    if (sql.empty())
    {
        return false;
    }

    // First check if this is a set enable_explain_route command
    bool enabled = false;
    if (is_set_enable_explain_route(sql, enabled))
    {
        set_explain_route_enabled(enabled);
        send_set_command_response("SET");
        return true;
    }

    // Check if this is a select explain_last_route query
    if (!is_explain_last_route(sql))
    {
        return false;
    }

    // If explain route is not enabled, return empty JSON
    if (!is_explain_route_enabled())
    {
        send_explain_last_route_response("{}");
        return true;
    }

    // Get JSON immediately - do NOT clear decision log, we want to show previous query's decisions
    json_t* json_obj = explain_last_route();
    char* json_str = json_dumps(json_obj, JSON_COMPACT);
    std::string response_data = json_str ? json_str : "{}";
    json_decref(json_obj);
    free(json_str);

    // Send response asynchronously after routeQuery returns
    send_explain_last_route_response(std::move(response_data));
    return true;
}

GWBUF PgRWSplitSession::create_explain_last_route_response(const std::string& json_data) const
{
    const std::string& response_data = json_data;

    // Build PostgreSQL response packet sequence:
    // 1. RowDescription 'T'
    // 2. DataRow 'D'
    // 3. CommandComplete 'C'
    // 4. ReadyForQuery 'Z'

    // Column name for the result
    const std::string col_name = "explain_last_route";
    const uint32_t TEXT_OID = 25;  // PostgreSQL TEXT type OID

    // Calculate message body sizes (not including 1-byte type, but including 4-byte length)
    // Format: int32 length + message_body

    // RowDescription body: int16 field_count + per-field data
    // Per-field: string name + int32 table_oid + int16 col_num + int32 type_oid + int16 type_size + int32 type_mod + int16 format
    size_t row_desc_body_size =
        2                               // field count (int16)
        + (col_name.length() + 1)       // field name (null-terminated)
        + 4                             // table OID (int32)
        + 2                             // column number (int16)
        + 4                             // type OID (int32)
        + 2                             // type size (int16) - use -1 for variable
        + 4                             // type modifier (int32) - use -1
        + 2;                            // format code (int16)
    // Length field value includes itself: 4 + body_size
    size_t row_desc_len_value = 4 + row_desc_body_size;

    // DataRow body: int16 col_count + int32 data_len + data
    size_t data_row_body_size =
        2                               // column count (int16)
        + 4                             // column data length (int32)
        + response_data.length();       // actual data
    size_t data_row_len_value = 4 + data_row_body_size;

    // CommandComplete body: string tag + null
    const std::string cmd_tag = "SELECT 1";
    size_t cmd_complete_body_size = cmd_tag.length() + 1;  // string tag + null
    size_t cmd_complete_len_value = 4 + cmd_complete_body_size;

    // ReadyForQuery body: 1 byte status
    size_t rfq_body_size = 1;  // status byte
    size_t rfq_len_value = 4 + rfq_body_size;

    // Total size: 1 byte type + 4 bytes length + body for each message
    size_t total_size =
        (1 + row_desc_len_value) +
        (1 + data_row_len_value) +
        (1 + cmd_complete_len_value) +
        (1 + rfq_len_value);

    // Create buffer
    GWBUF buf(total_size);
    uint8_t* ptr = buf.data();
    uint8_t* start = ptr;

    // 1. RowDescription 'T'
    *ptr++ = pg::ROW_DESCRIPTION;
    ptr += pg::set_uint32(ptr, row_desc_len_value);
    ptr += pg::set_uint16(ptr, 1);                           // 1 field
    ptr += pg::set_string(ptr, col_name);                    // Field name
    ptr += pg::set_uint32(ptr, 0);                           // Table OID (0 = no table)
    ptr += pg::set_uint16(ptr, 0);                           // Column number (0 = not a real column)
    ptr += pg::set_uint32(ptr, TEXT_OID);                    // Type OID (TEXT)
    ptr += pg::set_uint16(ptr, static_cast<uint16_t>(-1));   // Type size (-1 = variable)
    ptr += pg::set_uint32(ptr, static_cast<uint32_t>(-1));   // Type modifier
    ptr += pg::set_uint16(ptr, 0);                           // Format (0 = text)

    // 2. DataRow 'D'
    *ptr++ = pg::DATA_ROW;
    ptr += pg::set_uint32(ptr, data_row_len_value);
    ptr += pg::set_uint16(ptr, 1);                           // 1 column
    ptr += pg::set_uint32(ptr, response_data.length());      // Column data length
    memcpy(ptr, response_data.data(), response_data.length());
    ptr += response_data.length();

    // 3. CommandComplete 'C'
    *ptr++ = pg::COMMAND_COMPLETE;
    ptr += pg::set_uint32(ptr, cmd_complete_len_value);
    ptr += pg::set_string(ptr, cmd_tag);

    // 4. ReadyForQuery 'Z' - status 'I' (Idle)
    *ptr++ = pg::READY_FOR_QUERY;
    ptr += pg::set_uint32(ptr, rfq_len_value);
    *ptr++ = 'I';

    // Verify we wrote the expected number of bytes
    mxb_assert(static_cast<size_t>(ptr - start) == total_size);

    return buf;
}

void PgRWSplitSession::send_explain_last_route_response(std::string json_data)
{
    // Schedule a callback to send the response via the event loop
    // This ensures the response is sent after routeQuery returns
    auto* worker = mxs::RoutingWorker::get_current();
    worker->execute(
        [this, json_data = std::move(json_data)]() {
            MXB_INFO("Sending explain_last_route response asynchronously");
            GWBUF response = create_explain_last_route_response(json_data);
            mxs::ReplyRoute route;
            mxs::Reply reply;
            reply.set_reply_state(mxs::ReplyState::DONE);
            // Call through the upstream component (filter chain -> client connection)
            // This is the proper way to send a response back to the client
            RouterSession::clientReply(std::move(response), route, reply);
        },
        mxb::Worker::EXECUTE_QUEUED);
}

void PgRWSplitSession::send_set_command_response(const char* command_tag)
{
    // Schedule a callback to send the response via the event loop
    auto* worker = mxs::RoutingWorker::get_current();
    worker->execute(
        [this, command_tag = std::string(command_tag)]() {
            MXB_INFO("Sending SET command response asynchronously");

            // Build PostgreSQL response packet sequence for SET command:
            // 1. CommandComplete 'C'
            // 2. ReadyForQuery 'Z'

            // CommandComplete body: string tag + null
            size_t cmd_complete_body_size = command_tag.length() + 1;
            size_t cmd_complete_len_value = 4 + cmd_complete_body_size;

            // ReadyForQuery body: 1 byte status
            size_t rfq_len_value = 4 + 1;

            // Total size
            size_t total_size = (1 + cmd_complete_len_value) + (1 + rfq_len_value);

            GWBUF buf(total_size);
            uint8_t* ptr = buf.data();

            // 1. CommandComplete 'C'
            *ptr++ = pg::COMMAND_COMPLETE;
            ptr += pg::set_uint32(ptr, cmd_complete_len_value);
            ptr += pg::set_string(ptr, command_tag);

            // 2. ReadyForQuery 'Z' - status 'I' (Idle)
            *ptr++ = pg::READY_FOR_QUERY;
            ptr += pg::set_uint32(ptr, rfq_len_value);
            *ptr++ = 'I';

            mxs::ReplyRoute route;
            mxs::Reply reply;
            reply.set_reply_state(mxs::ReplyState::DONE);
            RouterSession::clientReply(std::move(buf), route, reply);
        },
        mxb::Worker::EXECUTE_QUEUED);
}
