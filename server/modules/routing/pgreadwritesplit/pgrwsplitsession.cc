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
}

PgRWSplitSession::~PgRWSplitSession()
{
    MXB_INFO("pgreadwritesplit session ending, queries executed: %ld", m_session_queries);
}

bool PgRWSplitSession::init()
{
    // Find master
    for (auto* backend : m_raw_backends)
    {
        if (backend->is_master())
        {
            m_current_master = backend;
            break;
        }
    }

    if (!m_current_master)
    {
        MXB_ERROR("No master server found for pgreadwritesplit session");
        return false;
    }

    // Connect to master (required)
    if (!m_config->lazy_connect)
    {
        if (!prepare_backend(m_current_master))
        {
            MXB_ERROR("Failed to connect to master server '%s'", m_current_master->name());
            return false;
        }
    }

    // Select initial slave if not lazy connecting
    if (!m_config->lazy_connect)
    {
        m_current_slave = select_slave();
        // Don't connect if it's already in use (e.g., when master_accept_reads returns the master)
        if (m_current_slave && !m_current_slave->in_use() && !prepare_backend(m_current_slave))
        {
            MXB_WARNING("Failed to connect to slave server '%s'", m_current_slave->name());
            m_current_slave = nullptr;
        }
    }

    MXB_INFO("pgreadwritesplit session initialized: master='%s', slave='%s'",
             m_current_master ? m_current_master->name() : "none",
             m_current_slave ? m_current_slave->name() : "none");

    return true;
}

bool PgRWSplitSession::routeQuery(GWBUF&& packet)
{
    if (packet.empty())
    {
        return true;
    }

    clear_decision_log();

    // Get command type
    uint8_t cmd = 0;
    if (packet.length() > 0)
    {
        cmd = packet[0];
    }

    m_last_query = get_sql(packet);
    log_decision(mxb::cat("Command: ", pg::client_command_to_str(cmd)));

    // Handle extended query protocol (Parse/Bind/Execute/Sync)
    if (cmd == pg::PARSE || cmd == pg::BIND || cmd == pg::EXECUTE || cmd == pg::SYNC)
    {
        return handle_extended_query(std::move(packet));
    }

    // Handle simple query
    if (cmd == pg::QUERY)
    {
        // Classify the query
        auto query_type = m_query_classifier.classify(packet);
        log_decision(mxb::cat("Query type: ", query_type_to_string(query_type)));

        // Determine routing target
        uint8_t target = determine_route_target(packet);
        log_decision(mxb::cat("Target: ", target_to_string(target)));

        // Select backend
        PgBackend* backend = select_backend(target);
        if (!backend)
        {
            MXB_ERROR("No backend available for target type %s", target_to_string(target));
            return false;
        }

        log_decision(mxb::cat("Backend: ", backend->name()));

        return route_to_backend(std::move(packet), backend);
    }

    // For all other commands, route to master for safety
    log_decision("Routing non-query command to master");
    if (!m_current_master)
    {
        MXB_ERROR("No master available for command routing");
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
        if (!m_config->master_reconnection)
        {
            MXB_ERROR("Master connection lost and master_reconnection is disabled");
            return false; // Close session
        }

        // Try to find a new master
        m_current_master = nullptr;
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
            MXB_ERROR("No master available after master failure");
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

uint8_t PgRWSplitSession::determine_route_target(const GWBUF& buffer)
{
    // Build routing context
    RoutingContext ctx(buffer);
    ctx.query_type = m_query_classifier.classify(buffer);
    ctx.trx_open = m_trx_tracker.is_trx_open();
    ctx.trx_read_only = m_trx_tracker.is_trx_read_only();
    ctx.locked_to_master = is_locked_to_master();
    ctx.has_tmp_tables = m_has_tmp_tables;
    ctx.autocommit = m_trx_tracker.is_autocommit();

    // Execute rule chain
    RuleChain chain;
    chain.apply(ctx);

    return ctx.target;
}

PgBackend* PgRWSplitSession::select_backend(uint8_t target)
{
    if (target_is_master(target) || (target_is_all(target)))
    {
        return select_master();
    }
    else if (target_is_slave(target))
    {
        return select_slave();
    }

    return nullptr;
}

PgBackend* PgRWSplitSession::select_master()
{
    if (!m_current_master)
    {
        return nullptr;
    }

    // Ensure master is connected
    if (!m_current_master->in_use() && !prepare_backend(m_current_master))
    {
        MXB_ERROR("Failed to connect to master '%s'", m_current_master->name());
        return nullptr;
    }

    return m_current_master;
}

PgBackend* PgRWSplitSession::select_slave()
{
    // If master_accept_reads is enabled and there's no slave, use master
    if (m_config->master_accept_reads && !m_current_slave)
    {
        return select_master();
    }

    // Return current slave if available
    if (m_current_slave && m_current_slave->in_use())
    {
        return m_current_slave;
    }

    // Find a new slave
    m_current_slave = nullptr;

    std::vector<PgBackend*> candidates;
    int64_t max_lag = m_config->max_replication_lag.count();

    for (auto* backend : m_raw_backends)
    {
        if (backend->is_slave() && backend->can_connect())
        {
            if (max_lag > 0 && backend->target()->replication_lag() >= max_lag)
            {
                continue; // Skip lagging slaves
            }
            candidates.push_back(backend);
        }
    }

    if (candidates.empty())
    {
        if (m_config->master_accept_reads)
        {
            return select_master();
        }
        return nullptr;
    }

    // Select based on criteria
    switch (m_config->slave_selection_criteria)
    {
    case SelectCriteria::LEAST_GLOBAL_CONNECTIONS:
    {
        auto min_it = std::min_element(candidates.begin(), candidates.end(),
                                       [](PgBackend* a, PgBackend* b) {
                                           return a->target()->stats().n_current_conns()
                                                  < b->target()->stats().n_current_conns();
                                       });
        m_current_slave = *min_it;
        break;
    }

    case SelectCriteria::LEAST_BEHIND_MASTER:
    {
        auto min_it = std::min_element(candidates.begin(), candidates.end(),
                                       [](PgBackend* a, PgBackend* b) {
                                           return a->target()->replication_lag()
                                                  < b->target()->replication_lag();
                                       });
        m_current_slave = *min_it;
        break;
    }

    case SelectCriteria::LEAST_CURRENT_OPERATIONS:
    case SelectCriteria::ADAPTIVE_ROUTING:
    default:
        // Round-robin for now
        static size_t next_idx = 0;
        m_current_slave = candidates[next_idx % candidates.size()];
        ++next_idx;
        break;
    }

    if (m_current_slave && !m_current_slave->in_use())
    {
        if (!prepare_backend(m_current_slave))
        {
            MXB_WARNING("Failed to connect to slave '%s'", m_current_slave->name());
            m_current_slave = nullptr;
        }
    }

    return m_current_slave;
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

void PgRWSplitSession::log_decision(std::string_view decision)
{
    m_decision_log.emplace_back(decision);
}

void PgRWSplitSession::clear_decision_log()
{
    m_decision_log.clear();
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
