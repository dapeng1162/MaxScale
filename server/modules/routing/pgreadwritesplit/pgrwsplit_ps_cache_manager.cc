#include "pgrwsplit_ps_cache_manager.hh"
#undef MXB_MODULE_NAME
#include "postgresprotocol.hh"
#undef MXB_MODULE_NAME
#define MXB_MODULE_NAME "pgreadwritesplit"
#include <maxscale/log.hh>

#undef MXB_MODULE_NAME
#define MXB_MODULE_NAME "pgreadwritesplit"

namespace pgrwsplit
{

void PsCacheManager::cache_parse(const std::string& stmt_name, const GWBUF& packet,
                                 uint32_t query_type, uint8_t target)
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

void PsCacheManager::cache_bind(const std::string& portal_name, const std::string& stmt_name,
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

void PsCacheManager::remove_stmt(const std::string& stmt_name)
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

void PsCacheManager::remove_portal(const std::string& portal_name)
{
    m_portal_cache.erase(portal_name);
    MXB_INFO("Removed portal cache entry for portal '%s'", portal_name.c_str());
}

void PsCacheManager::clear()
{
    m_ps_cache.clear();
    m_portal_cache.clear();
    m_replay_states.clear();
}

const PsCacheManager::PsCacheEntry* PsCacheManager::find_ps(const std::string& stmt_name) const
{
    auto it = m_ps_cache.find(stmt_name);
    if (it != m_ps_cache.end())
    {
        return &it->second;
    }
    return nullptr;
}

const PsCacheManager::PortalCacheEntry* PsCacheManager::find_portal(const std::string& portal_name) const
{
    auto it = m_portal_cache.find(portal_name);
    if (it != m_portal_cache.end())
    {
        return &it->second;
    }
    return nullptr;
}

void PsCacheManager::track_replay(PgBackend* backend, int parse_count, int bind_count)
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

bool PsCacheManager::suppress_response(PgBackend* backend, uint8_t cmd)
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

void PsCacheManager::clear_replay_state(PgBackend* backend)
{
    m_replay_states.erase(backend);
}

} // namespace pgrwsplit
