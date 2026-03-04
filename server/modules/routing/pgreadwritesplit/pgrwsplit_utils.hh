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
#pragma once

#include <string>
#include <string_view>
#include <vector>
#include <cstdint>

// Forward declaration for GWBUF (defined in global namespace)
class GWBUF;

namespace pgrwsplit
{

// Forward declarations
class PgRWSplitSession;
class PgBackend;

/**
 * Token-based parser for "select explain_last_route" following SetParser pattern
 */
class TokenParser
{
public:
    enum token_t
    {
        TK_UNKNOWN = -2,
        TK_EOF = -1,
        TK_SELECT,
        TK_EXPLAIN_LAST_ROUTE
    };

    explicit TokenParser(std::string_view sql);

    token_t next_token();
    bool match_select_explain_last_route();

private:
    static char toupper(char c);
    void bypass_whitespace();
    token_t expect_token(const char* zWord, int len, token_t token);

    const char* m_pSql;
    const char* m_pI;
    const char* m_pEnd;
};

/**
 * RAII class for managing explain decision log lifecycle
 *
 * This class collects decision logs during query routing and automatically
 * transfers them to the session's decision log when the routing completes.
 */
class ExplainCtx
{
public:
    ExplainCtx(PgRWSplitSession* session, const GWBUF& packet);
    ~ExplainCtx();

    // Log a routing decision (takes ownership of the string)
    void log(std::string decision);

    // Set the query being executed
    void set_query(std::string query);

    // Set the routing target
    void set_target(uint8_t target);

    // Set the selected backend
    void set_backend(PgBackend* backend);

private:
    PgRWSplitSession* m_session;
    std::vector<std::string> m_local_log;
    std::string m_local_query;
    uint8_t m_local_target = 0x00;  // TARGET_UNDEFINED
    PgBackend* m_local_backend = nullptr;
};

} // namespace pgrwsplit
