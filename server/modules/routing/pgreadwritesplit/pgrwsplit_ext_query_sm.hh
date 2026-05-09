#pragma once

#include "pgreadwritesplit.hh"
#include <maxscale/buffer.hh>
#include <string>
#include <unordered_map>

namespace pgrwsplit
{

// Forward declarations
class BackendManager;
class PgRWSConfig;

/**
 * Extended Query Protocol state machine.
 *
 * Manages the extended query lifecycle (IDLE → IN_EXTENDED_QUERY → IDLE),
 * the statement/portal → backend mappings, and the PS cache for auto-replay.
 */
class ExtQueryStateMachine
{
public:
    enum class State
    {
        IDLE,               // No active extended query sequence
        IN_EXTENDED_QUERY,  // Inside Parse/Bind/Execute sequence, backend is pinned
    };

    ExtQueryStateMachine() = default;

    // State queries
    State state() const
    {
        return m_state;
    }

    bool is_idle() const
    {
        return m_state == State::IDLE;
    }

    bool is_in_extended_query() const
    {
        return m_state == State::IN_EXTENDED_QUERY;
    }

    PgBackend* pinned() const
    {
        return m_pinned;
    }

    // State transitions
    void pin(PgBackend* backend);
    void on_batch_complete();   // ReadyForQuery received → reset to IDLE
    void clear();               // Reset state and all mappings

    // Stmt/Portal mapping
    PgBackend* get_stmt(const std::string& name) const;
    PgBackend* get_portal(const std::string& name) const;
    void record_stmt(const std::string& name, PgBackend* backend);
    void record_portal(const std::string& name, PgBackend* backend);
    void remove_stmt(const std::string& name);
    void remove_portal(const std::string& name);

    // Remove all mappings pointing to a specific backend (e.g., on backend failure)
    // Also clears any replay state for the failed backend.
    void remove_backend(PgBackend* backend);

    // === Unified query resolution ===
    struct StmtResolution
    {
        PgBackend* backend = nullptr;       // Runtime mapping backend
        bool needs_replay = false;          // Whether auto-replay is needed
        uint8_t    replay_target = TARGET_UNDEFINED; // Target for select_backend when replay needed
    };
    StmtResolution resolve_stmt(const std::string& name,
                                const BackendManager& mgr,
                                const PgRWSConfig::Values& config);

    struct PortalResolution
    {
        PgBackend* backend = nullptr;
        bool needs_replay = false;
        uint8_t    replay_target = TARGET_UNDEFINED;
    };
    PortalResolution resolve_portal(const std::string& name,
                                    const BackendManager& mgr,
                                    const PgRWSConfig::Values& config);

    // === PS Cache facade methods (forwarded to internal PsCache) ===
    void cache_parse(const std::string& stmt_name, const GWBUF& packet,
                     uint32_t query_type, uint8_t target);
    void cache_bind(const std::string& portal_name, const std::string& stmt_name,
                    const GWBUF& packet);
    bool suppress_response(PgBackend* backend, uint8_t cmd);
    void track_replay(PgBackend* backend, int parse_count, int bind_count);
    void clear_replay_state(PgBackend* backend);

    // Packet extraction helpers
    static std::string extract_stmt_name(const GWBUF& packet);
    static std::string extract_bind_stmt_name(const GWBUF& packet);
    static std::string extract_portal_name(const GWBUF& packet, uint8_t cmd);

private:
    // === Nested class: PS Cache and Replay coordination ===
    class PsCache
    {
    public:
        struct PsEntry
        {
            GWBUF    parse_packet;
            uint32_t query_type = 0;
            uint8_t  target = TARGET_MASTER;
        };

        struct PortalEntry
        {
            std::string stmt_name;
            GWBUF       bind_packet;
        };

        struct ReplayState
        {
            int pending_parse_completes = 0;
            int pending_bind_completes = 0;
        };

        void cache_parse(const std::string& stmt_name, const GWBUF& packet,
                         uint32_t query_type, uint8_t target);
        void cache_bind(const std::string& portal_name, const std::string& stmt_name,
                        const GWBUF& packet);
        void remove_stmt(const std::string& stmt_name);
        void remove_portal(const std::string& portal_name);
        void clear();

        const PsEntry* find_ps(const std::string& stmt_name) const;
        const PortalEntry* find_portal(const std::string& portal_name) const;

        void track_replay(PgBackend* backend, int parse_count, int bind_count);
        bool suppress_response(PgBackend* backend, uint8_t cmd);
        void clear_replay_state(PgBackend* backend);

    private:
        std::unordered_map<std::string, PsEntry>      m_ps_cache;
        std::unordered_map<std::string, PortalEntry>  m_portal_cache;
        std::unordered_map<PgBackend*, ReplayState>   m_replay_states;
    };

public:
    // Expose cache lookup for replay helpers (after PsCache is defined)
    const PsCache::PsEntry* find_ps(const std::string& stmt_name) const;
    const PsCache::PortalEntry* find_portal(const std::string& portal_name) const;

private:

    // === Original state ===
    State       m_state = State::IDLE;
    PgBackend*  m_pinned = nullptr;

    std::unordered_map<std::string, PgBackend*> m_stmt_backends;
    std::unordered_map<std::string, PgBackend*> m_portal_backends;

    // === Contained PS cache ===
    PsCache m_ps_cache;
};

} // namespace pgrwsplit
