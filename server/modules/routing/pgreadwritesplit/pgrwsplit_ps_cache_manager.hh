#pragma once

#include "pgreadwritesplit.hh"
#include <maxscale/buffer.hh>
#include <string>
#include <unordered_map>

namespace pgrwsplit
{

/**
 * Prepared Statement Cache Manager.
 *
 * Manages cached PARSE/BIND packets for auto-replay on backend change,
 * and tracks replay suppression state per backend.
 */
class PsCacheManager
{
public:
    struct PsCacheEntry
    {
        GWBUF    parse_packet;     //< Deep copy of original PARSE packet
        uint32_t query_type = 0;   //< Query type mask at PARSE time
        uint8_t  target = TARGET_MASTER; //< Routing target at PARSE time
    };

    struct PortalCacheEntry
    {
        std::string stmt_name;     //< Associated statement name
        GWBUF       bind_packet;   //< Deep copy of original BIND packet
    };

    struct ReplayState
    {
        int pending_parse_completes = 0;
        int pending_bind_completes = 0;
    };

    // Cache CRUD
    void cache_parse(const std::string& stmt_name, const GWBUF& packet,
                     uint32_t query_type, uint8_t target);
    void cache_bind(const std::string& portal_name, const std::string& stmt_name,
                    const GWBUF& packet);
    void remove_stmt(const std::string& stmt_name);
    void remove_portal(const std::string& portal_name);
    void clear();

    // Query (for routing decisions)
    const PsCacheEntry* find_ps(const std::string& stmt_name) const;
    const PortalCacheEntry* find_portal(const std::string& portal_name) const;

    // Replay state tracking
    void track_replay(PgBackend* backend, int parse_count, int bind_count);
    bool suppress_response(PgBackend* backend, uint8_t cmd);
    void clear_replay_state(PgBackend* backend);

private:
    std::unordered_map<std::string, PsCacheEntry>     m_ps_cache;
    std::unordered_map<std::string, PortalCacheEntry> m_portal_cache;
    std::unordered_map<PgBackend*, ReplayState>       m_replay_states;
};

} // namespace pgrwsplit
