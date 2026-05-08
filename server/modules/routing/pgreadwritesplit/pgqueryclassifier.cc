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

// Must include pgreadwritesplit first to set MXB_MODULE_NAME before other headers
#include "pgreadwritesplit.hh"
#include "pgqueryclassifier.hh"

#include <maxscale/log.hh>
#include <maxscale/parser.hh>

// Include postgresprotocol without MXB_MODULE_NAME conflict
#pragma push_macro("MXB_MODULE_NAME")
#undef MXB_MODULE_NAME
#include "postgresprotocol.hh"
#pragma pop_macro("MXB_MODULE_NAME")

using namespace pgrwsplit;

uint32_t PgQueryClassifier::classify(const GWBUF& buffer, mxs::Parser& parser) const
{
    uint32_t type_mask = TYPE_UNKNOWN;

    // Get the command type from the buffer
    if (buffer.empty())
    {
        return type_mask;
    }

    uint8_t cmd = buffer[0];

    // Classify simple queries (Q command) and Parse messages (P command)
    // Extended query protocol Bind/Execute/Sync/Describe/Close/Flush are not classified here
    if (cmd == pg::QUERY || cmd == pg::PARSE)
    {
        // Use the parser to get the type mask
        // The parser (pp_pg_query) already handles all SQL classification including:
        // - READ/WRITE query types
        // - Transaction commands (BEGIN/COMMIT/ROLLBACK)
        // - Temporary table creation (TYPE_CREATE_TMP_TABLE)
        type_mask = parser.get_type_mask(buffer);
    }
    // For all other commands (Bind/Execute/Sync/Describe/Close/Flush), return TYPE_UNKNOWN
    // The router will handle routing for these commands based on statement/portal mappings

    return type_mask;
}

bool PgQueryClassifier::is_read_query(uint32_t type)
{
    return type & TYPE_READ;
}

bool PgQueryClassifier::is_write_query(uint32_t type)
{
    return type & TYPE_WRITE;
}

bool PgQueryClassifier::is_transaction_command(uint32_t type)
{
    return (type & (TYPE_BEGIN_TRX | TYPE_COMMIT | TYPE_ROLLBACK)) != 0;
}

bool PgQueryClassifier::creates_temporary_table(uint32_t type)
{
    return type & TYPE_CREATE_TMP_TABLE;
}

bool PgQueryClassifier::is_session_write_query(uint32_t type)
{
    return type & TYPE_SESSION_WRITE;
}

mxs::Parser::TableNames PgQueryClassifier::get_table_names(const GWBUF& buffer, mxs::Parser& parser) const
{
    return parser.get_table_names(buffer);
}

mxs::sql::OpCode PgQueryClassifier::get_operation(const GWBUF& buffer, mxs::Parser& parser)
{
    return parser.get_operation(buffer);
}

const char* pgrwsplit::query_type_to_string(uint32_t type)
{
    if (type == PgQueryClassifier::TYPE_UNKNOWN)
        return "UNKNOWN";

    static std::string result;
    result.clear();

    if (type & PgQueryClassifier::TYPE_READ)
        result += "READ ";
    if (type & PgQueryClassifier::TYPE_WRITE)
        result += "WRITE ";
    if (type & PgQueryClassifier::TYPE_SESSION_WRITE)
        result += "SESSION_WRITE ";
    if (type & PgQueryClassifier::TYPE_BEGIN_TRX)
        result += "BEGIN_TRX ";
    if (type & PgQueryClassifier::TYPE_COMMIT)
        result += "COMMIT ";
    if (type & PgQueryClassifier::TYPE_ROLLBACK)
        result += "ROLLBACK ";
    if (type & PgQueryClassifier::TYPE_CREATE_TMP_TABLE)
        result += "CREATE_TMP_TABLE";

    if (result.empty())
        return "UNKNOWN";

    // Remove trailing space
    if (!result.empty() && result.back() == ' ')
    {
        result.pop_back();
    }

    return result.c_str();
}

const char* pgrwsplit::target_to_string(uint8_t target)
{
    if (pgrwsplit::target_is_master(target))
        return "MASTER";
    if (pgrwsplit::target_is_slave(target))
        return "SLAVE";
    if (pgrwsplit::target_is_all(target))
        return "ALL";
    return "UNDEFINED";
}
