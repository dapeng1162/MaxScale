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

#include "pgrwsplit_utils.hh"
#include "pgrwsplitsession.hh"
#include "pgreadwritesplit.hh"

using namespace pgrwsplit;

// TokenParser implementation
TokenParser::TokenParser(std::string_view sql)
    : m_pSql(sql.data())
    , m_pI(m_pSql)
    , m_pEnd(m_pSql + sql.length())
{
}

TokenParser::token_t TokenParser::next_token()
{
    bypass_whitespace();

    if (m_pI >= m_pEnd)
    {
        return TK_EOF;
    }

    token_t token = TK_UNKNOWN;

    switch (*m_pI)
    {
        case 's':
        case 'S':
            token = expect_token("SELECT", 6, TK_SELECT);
            if (token == TK_UNKNOWN)
            {
                token = expect_token("SET", 3, TK_SET);
            }
            break;

        case 'e':
        case 'E':
            token = expect_token("EXPLAIN_LAST_ROUTE", 18, TK_EXPLAIN_LAST_ROUTE);
            if (token == TK_UNKNOWN)
            {
                token = expect_token("ENABLE_EXPLAIN_ROUTE", 20, TK_ENABLE_EXPLAIN_ROUTE);
            }
            break;

        case 't':
        case 'T':
            token = expect_token("TRUE", 4, TK_TRUE);
            break;

        case 'f':
        case 'F':
            token = expect_token("FALSE", 5, TK_FALSE);
            break;

        case '=':
            ++m_pI;
            token = TK_EQUAL;
            break;

        default:
            break;
    }

    return token;
}

bool TokenParser::match_select_explain_last_route()
{
    // First token must be TK_SELECT
    if (next_token() != TK_SELECT)
    {
        return false;
    }

    // Second token must be TK_EXPLAIN_LAST_ROUTE
    if (next_token() != TK_EXPLAIN_LAST_ROUTE)
    {
        return false;
    }

    // After second token, only whitespace or semicolon allowed
    bypass_whitespace();
    if (m_pI < m_pEnd && *m_pI == ';')
    {
        ++m_pI;
        bypass_whitespace();
    }

    return m_pI >= m_pEnd;
}

bool TokenParser::match_set_enable_explain_route(bool& enabled)
{
    // First token must be TK_SET
    if (next_token() != TK_SET)
    {
        return false;
    }

    // Second token must be TK_ENABLE_EXPLAIN_ROUTE
    if (next_token() != TK_ENABLE_EXPLAIN_ROUTE)
    {
        return false;
    }

    // Third token must be TK_EQUAL
    if (next_token() != TK_EQUAL)
    {
        return false;
    }

    // Fourth token must be TK_TRUE or TK_FALSE
    token_t value_token = next_token();
    if (value_token == TK_TRUE)
    {
        enabled = true;
    }
    else if (value_token == TK_FALSE)
    {
        enabled = false;
    }
    else
    {
        return false;
    }

    // After value token, only whitespace or semicolon allowed
    bypass_whitespace();
    if (m_pI < m_pEnd && *m_pI == ';')
    {
        ++m_pI;
        bypass_whitespace();
    }

    return m_pI >= m_pEnd;
}

char TokenParser::toupper(char c)
{
    return (c >= 'a' && c <= 'z') ? c - ('a' - 'A') : c;
}

void TokenParser::bypass_whitespace()
{
    while (m_pI < m_pEnd && isspace(static_cast<unsigned char>(*m_pI)))
    {
        ++m_pI;
    }
}

TokenParser::token_t TokenParser::expect_token(const char* zWord, int len, token_t token)
{
    const char* pI = m_pI;
    const char* pEnd = zWord + len;

    while ((pI < m_pEnd) && (zWord < pEnd) && (toupper(*pI) == *zWord))
    {
        ++pI;
        ++zWord;
    }

    if (zWord == pEnd)
    {
        // Full match found, check that it's not a prefix of a longer word
        if ((pI == m_pEnd) || (!isalpha(static_cast<unsigned char>(*pI))))
        {
            m_pI = pI;
        }
        else
        {
            token = TK_UNKNOWN;
        }
    }
    else
    {
        token = TK_UNKNOWN;
    }

    return token;
}

// ExplainCtx implementation
ExplainCtx::ExplainCtx(PgRWSplitSession* session, const GWBUF& packet)
    : m_session(session)
    , m_enabled(session && session->is_explain_route_enabled())
{
    // If explain route is not enabled, skip all logging
    if (!m_enabled)
    {
        return;
    }

    // Clear previous decision log when starting a new query
    if (m_session)
    {
        m_session->m_decision_log.clear();
    }

    // Store the query
    m_local_query = std::string(pg::get_sql(packet));

    // Log the command being executed
    uint8_t cmd = packet.length() > 0 ? packet[0] : 0;
    log(mxb::cat("Command: ", pg::client_command_to_str(cmd)));
}

ExplainCtx::~ExplainCtx()
{
    // If explain route is not enabled, skip all updates
    if (!m_enabled || !m_session)
    {
        return;
    }

    // Transfer local log to session's decision log using move
    m_session->m_decision_log = std::move(m_local_log);

    // Transfer query to session
    m_session->m_last_query = std::move(m_local_query);
}

void ExplainCtx::log(std::string decision)
{
    // If explain route is not enabled, skip logging
    if (!m_enabled)
    {
        return;
    }
    m_local_log.emplace_back(std::move(decision));
}

void ExplainCtx::set_query(std::string query)
{
    m_local_query = std::move(query);
}


void ExplainCtx::log_backend(PgBackend* backend)
{
    // Early return if explain route is not enabled - avoids any string construction
    if (!m_enabled || !backend)
    {
        return;
    }

    // Only generate the log string when enabled
    const char* role = backend->is_slave() ? "slave" : "master";
    m_local_log.emplace_back(mxb::cat("Routed to ", role, ": ", backend->name()));
}

namespace pgrwsplit {

GWBUF create_set_command_response(const char* command_tag, char rfq_status)
{
    // Build PostgreSQL response packet sequence for SET command:
    // 1. CommandComplete 'C'
    // 2. ReadyForQuery 'Z'

    // CommandComplete body: string tag + null
    size_t cmd_complete_body_size = strlen(command_tag) + 1;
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

    // 2. ReadyForQuery 'Z' - reflect current transaction state
    *ptr++ = pg::READY_FOR_QUERY;
    ptr += pg::set_uint32(ptr, rfq_len_value);
    *ptr++ = rfq_status;

    return buf;
}

template<typename Session>
void ExplainCtx::send_set_command_response(Session* session, const char* command_tag)
{
    // Schedule a callback to send the response via the event loop
    auto* worker = mxs::RoutingWorker::get_current();
    worker->execute(
        [session, command_tag = std::string(command_tag)]() {
            MXB_INFO("Sending SET command response asynchronously");

            GWBUF buf = create_set_command_response(command_tag.c_str(),
                                                    session->trx_tracker().ready_for_query_status());

            mxs::ReplyRoute route;
            mxs::Reply reply;
            reply.set_reply_state(mxs::ReplyState::DONE);
            // Use session's public wrapper to send response
            session->send_response(std::move(buf), route, reply);
        },
        mxb::Worker::EXECUTE_QUEUED);
}

// Explicit template instantiation
template void ExplainCtx::send_set_command_response<PgRWSplitSession>(PgRWSplitSession*, const char*);

} // namespace pgrwsplit
