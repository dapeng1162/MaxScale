#pragma once

#include "pgreadwritesplit.hh"
#include <maxscale/buffer.hh>
#include <string>
#include <unordered_map>

namespace pgrwsplit
{

/**
 * Extended Query Protocol state machine.
 *
 * Manages the extended query lifecycle (IDLE → IN_EXTENDED_QUERY → IDLE)
 * and the statement/portal → backend mappings.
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
    void remove_backend(PgBackend* backend);

    // Packet extraction helpers
    static std::string extract_stmt_name(const GWBUF& packet);
    static std::string extract_bind_stmt_name(const GWBUF& packet);
    static std::string extract_portal_name(const GWBUF& packet, uint8_t cmd);

private:
    State       m_state = State::IDLE;
    PgBackend*  m_pinned = nullptr;

    std::unordered_map<std::string, PgBackend*> m_stmt_backends;
    std::unordered_map<std::string, PgBackend*> m_portal_backends;
};

} // namespace pgrwsplit
