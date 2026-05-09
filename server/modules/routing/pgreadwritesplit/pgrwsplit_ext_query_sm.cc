#include "pgrwsplit_ext_query_sm.hh"
#include "pgrwsplit_backend_manager.hh"
#undef MXB_MODULE_NAME
#include "postgresprotocol.hh"
#undef MXB_MODULE_NAME
#define MXB_MODULE_NAME "pgreadwritesplit"
#include <maxscale/log.hh>

#undef MXB_MODULE_NAME
#define MXB_MODULE_NAME "pgreadwritesplit"

namespace pgrwsplit
{

// ============================================================================
// ExtQueryStateMachine core methods
// ============================================================================

void ExtQueryStateMachine::pin(PgBackend* backend)
{
    m_pinned = backend;
    m_state = State::IN_EXTENDED_QUERY;
}

void ExtQueryStateMachine::on_batch_complete()
{
    m_state = State::IDLE;
    m_pinned = nullptr;
}

void ExtQueryStateMachine::clear()
{
    m_state = State::IDLE;
    m_pinned = nullptr;
    m_stmt_backends.clear();
    m_portal_backends.clear();
    m_ps_cache.clear();
}

PgBackend* ExtQueryStateMachine::get_stmt(const std::string& name) const
{
    auto it = m_stmt_backends.find(name);
    if (it != m_stmt_backends.end())
    {
        return it->second;
    }
    return nullptr;
}

PgBackend* ExtQueryStateMachine::get_portal(const std::string& name) const
{
    auto it = m_portal_backends.find(name);
    if (it != m_portal_backends.end())
    {
        return it->second;
    }
    return nullptr;
}

void ExtQueryStateMachine::record_stmt(const std::string& name, PgBackend* backend)
{
    m_stmt_backends[name] = backend;
}

void ExtQueryStateMachine::record_portal(const std::string& name, PgBackend* backend)
{
    m_portal_backends[name] = backend;
}

void ExtQueryStateMachine::remove_stmt(const std::string& name)
{
    m_stmt_backends.erase(name);
    m_ps_cache.remove_stmt(name);
}

void ExtQueryStateMachine::remove_portal(const std::string& name)
{
    m_portal_backends.erase(name);
    m_ps_cache.remove_portal(name);
}

void ExtQueryStateMachine::remove_backend(PgBackend* backend)
{
    // If the failing backend was our pinned backend, clear the state
    if (backend == m_pinned)
    {
        MXB_INFO("Extended query backend '%s' failed, clearing state", backend->name());
        on_batch_complete();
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
    m_ps_cache.clear_replay_state(backend);
}

// ============================================================================
// PS Cache facade methods
// ============================================================================

void ExtQueryStateMachine::cache_parse(const std::string& stmt_name, const GWBUF& packet,
                                       uint32_t query_type, uint8_t target)
{
    m_ps_cache.cache_parse(stmt_name, packet, query_type, target);
}

void ExtQueryStateMachine::cache_bind(const std::string& portal_name, const std::string& stmt_name,
                                      const GWBUF& packet)
{
    m_ps_cache.cache_bind(portal_name, stmt_name, packet);
}

bool ExtQueryStateMachine::suppress_response(PgBackend* backend, uint8_t cmd)
{
    return m_ps_cache.suppress_response(backend, cmd);
}

void ExtQueryStateMachine::track_replay(PgBackend* backend, int parse_count, int bind_count)
{
    m_ps_cache.track_replay(backend, parse_count, bind_count);
}

void ExtQueryStateMachine::clear_replay_state(PgBackend* backend)
{
    m_ps_cache.clear_replay_state(backend);
}

const ExtQueryStateMachine::PsCache::PsEntry* ExtQueryStateMachine::find_ps(
    const std::string& stmt_name) const
{
    return m_ps_cache.find_ps(stmt_name);
}

const ExtQueryStateMachine::PsCache::PortalEntry* ExtQueryStateMachine::find_portal(
    const std::string& portal_name) const
{
    return m_ps_cache.find_portal(portal_name);
}

// ============================================================================
// Packet extraction helpers
// ============================================================================

std::string ExtQueryStateMachine::extract_stmt_name(const GWBUF& packet)
{
    std::string stmt_name;
    if (packet.length() > pg::HEADER_LEN)
    {
        auto ptr = packet.data() + pg::HEADER_LEN;
        stmt_name = std::string(pg::get_string(ptr));
    }
    return stmt_name;
}

std::string ExtQueryStateMachine::extract_bind_stmt_name(const GWBUF& buffer)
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

std::string ExtQueryStateMachine::extract_portal_name(const GWBUF& buffer, uint8_t cmd)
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

// ============================================================================
// PsCache implementation (nested class)
// ============================================================================

void ExtQueryStateMachine::PsCache::cache_parse(const std::string& stmt_name, const GWBUF& packet,
                                                uint32_t query_type, uint8_t target)
{
    if (stmt_name.empty())
    {
        return;
    }

    PsEntry entry;
    entry.parse_packet = packet.deep_clone();
    entry.query_type = query_type;
    entry.target = target;
    m_ps_cache[stmt_name] = std::move(entry);

    MXB_INFO("Cached PARSE packet for statement '%s'", stmt_name.c_str());
}

void ExtQueryStateMachine::PsCache::cache_bind(const std::string& portal_name, const std::string& stmt_name,
                                               const GWBUF& packet)
{
    if (portal_name.empty())
    {
        return;
    }

    PortalEntry entry;
    entry.stmt_name = stmt_name;
    entry.bind_packet = packet.deep_clone();
    m_portal_cache[portal_name] = std::move(entry);

    MXB_INFO("Cached BIND packet for portal '%s' (statement '%s')",
             portal_name.c_str(), stmt_name.c_str());
}

void ExtQueryStateMachine::PsCache::remove_stmt(const std::string& stmt_name)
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

void ExtQueryStateMachine::PsCache::remove_portal(const std::string& portal_name)
{
    m_portal_cache.erase(portal_name);
    MXB_INFO("Removed portal cache entry for portal '%s'", portal_name.c_str());
}

void ExtQueryStateMachine::PsCache::clear()
{
    m_ps_cache.clear();
    m_portal_cache.clear();
    m_replay_states.clear();
}

const ExtQueryStateMachine::PsCache::PsEntry* ExtQueryStateMachine::PsCache::find_ps(
    const std::string& stmt_name) const
{
    auto it = m_ps_cache.find(stmt_name);
    if (it != m_ps_cache.end())
    {
        return &it->second;
    }
    return nullptr;
}

const ExtQueryStateMachine::PsCache::PortalEntry* ExtQueryStateMachine::PsCache::find_portal(
    const std::string& portal_name) const
{
    auto it = m_portal_cache.find(portal_name);
    if (it != m_portal_cache.end())
    {
        return &it->second;
    }
    return nullptr;
}

void ExtQueryStateMachine::PsCache::track_replay(PgBackend* backend, int parse_count, int bind_count)
{
    if (!backend)
    {
        return;
    }

    auto& state = m_replay_states[backend];
    state.pending_parse_completes += parse_count;
    state.pending_bind_completes += bind_count;

    MXB_INFO("Replay state for '%s': pending ParseComplete=%d, BindComplete=%d",
             backend->name(), state.pending_parse_completes, state.pending_bind_completes);
}

bool ExtQueryStateMachine::PsCache::suppress_response(PgBackend* backend, uint8_t cmd)
{
    if (!backend)
    {
        return false;
    }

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

void ExtQueryStateMachine::PsCache::clear_replay_state(PgBackend* backend)
{
    m_replay_states.erase(backend);
}

// ============================================================================
// Unified statement/portal resolution
// ============================================================================

ExtQueryStateMachine::StmtResolution ExtQueryStateMachine::resolve_stmt(
    const std::string& name, const BackendManager& mgr, const PgRWSConfig::Values& config)
{
    auto* backend = get_stmt(name);
    if (backend) {
        bool ok = backend->can_connect();
        MXB_INFO("resolve_stmt: backend='%s' can_connect=%d status=%lu",
                 backend->name(), ok, (unsigned long)backend->target()->status());
        if (!ok) {
            MXB_INFO("Statement '%s' mapped to backend '%s' which is no longer connectable, clearing mapping",
                     name.c_str(), backend->name());
            remove_stmt(name);
            backend = nullptr;
        } else if (backend == mgr.current_master()) {
            auto* ps_entry = m_ps_cache.find_ps(name);
            if (ps_entry && !target_is_master(ps_entry->target)) {
                auto* slave = mgr.select_slave(config);
                if (slave && slave != backend) {
                    MXB_INFO("Statement '%s' cached on master but slave available, clearing mapping",
                             name.c_str());
                    m_stmt_backends.erase(name);
                    backend = nullptr;
                }
            }
        }
        if (backend) {
            return {backend, false, TARGET_UNDEFINED};
        }
    }

    auto* ps_entry = m_ps_cache.find_ps(name);
    if (ps_entry) {
        return {nullptr, true, ps_entry->target};
    }

    return {nullptr, false, TARGET_UNDEFINED};
}

ExtQueryStateMachine::PortalResolution ExtQueryStateMachine::resolve_portal(
    const std::string& name, const BackendManager& mgr, const PgRWSConfig::Values& config)
{
    auto* backend = get_portal(name);
    if (backend) {
        if (!backend->can_connect()) {
            MXB_INFO("Portal '%s' mapped to backend '%s' which is no longer connectable, clearing mapping",
                     name.c_str(), backend->name());
            remove_portal(name);
            backend = nullptr;
        } else if (backend == mgr.current_master()) {
            auto* portal_entry = m_ps_cache.find_portal(name);
            if (portal_entry) {
                auto* ps_entry = m_ps_cache.find_ps(portal_entry->stmt_name);
                if (ps_entry && !target_is_master(ps_entry->target)) {
                    auto* slave = mgr.select_slave(config);
                    if (slave && slave != backend) {
                        MXB_INFO("Portal '%s' cached on master but slave available, clearing mapping",
                                 name.c_str());
                        m_portal_backends.erase(name);
                        backend = nullptr;
                    }
                }
            }
        }
        if (backend) {
            return {backend, false, TARGET_UNDEFINED};
        }
    }

    auto* portal_entry = m_ps_cache.find_portal(name);
    if (portal_entry) {
        auto* ps_entry = m_ps_cache.find_ps(portal_entry->stmt_name);
        if (ps_entry) {
            return {nullptr, true, ps_entry->target};
        }
    }

    return {nullptr, false, TARGET_UNDEFINED};
}

} // namespace pgrwsplit
