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
            break;

        case 'e':
        case 'E':
            token = expect_token("EXPLAIN_LAST_ROUTE", 18, TK_EXPLAIN_LAST_ROUTE);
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
    , m_local_query(std::string(pg::get_sql(packet)))
{
    // Clear previous decision log when starting a new query
    if (m_session)
    {
        m_session->m_decision_log.clear();
    }
    // Log the command being executed
    uint8_t cmd = packet.length() > 0 ? packet[0] : 0;
    log(mxb::cat("Command: ", pg::client_command_to_str(cmd)));
}

ExplainCtx::~ExplainCtx()
{
    if (m_session)
    {
        // Transfer local log to session's decision log using move
        m_session->m_decision_log = std::move(m_local_log);

        // Update session's tracking fields
        if (!m_local_query.empty())
        {
            m_session->m_last_query = std::move(m_local_query);
        }
        if (m_local_target != TARGET_UNDEFINED)
        {
            m_session->m_last_target = m_local_target;
        }
        if (m_local_backend)
        {
            m_session->m_last_backend = m_local_backend;
        }
    }
}

void ExplainCtx::log(std::string decision)
{
    m_local_log.emplace_back(std::move(decision));
}

void ExplainCtx::set_query(std::string query)
{
    m_local_query = std::move(query);
}

void ExplainCtx::set_target(uint8_t target)
{
    m_local_target = target;
}

void ExplainCtx::set_backend(PgBackend* backend)
{
    m_local_backend = backend;
}
