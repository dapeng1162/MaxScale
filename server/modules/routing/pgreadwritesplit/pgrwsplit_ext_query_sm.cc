#include "pgrwsplit_ext_query_sm.hh"
#undef MXB_MODULE_NAME
#include "postgresprotocol.hh"
#undef MXB_MODULE_NAME
#define MXB_MODULE_NAME "pgreadwritesplit"
#include <maxscale/log.hh>

#undef MXB_MODULE_NAME
#define MXB_MODULE_NAME "pgreadwritesplit"

namespace pgrwsplit
{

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
}

void ExtQueryStateMachine::remove_portal(const std::string& name)
{
    m_portal_backends.erase(name);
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
}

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

} // namespace pgrwsplit
