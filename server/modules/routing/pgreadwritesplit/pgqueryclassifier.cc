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

uint32_t PgQueryClassifier::classify(const GWBUF& buffer) const
{
    uint32_t type_mask = TYPE_UNKNOWN;

    // Get the command type from the buffer
    if (buffer.empty())
    {
        return type_mask;
    }

    uint8_t cmd = buffer[0];

    // For simple queries, use the parser
    if (cmd == pg::QUERY || cmd == pg::PARSE)
    {
        // Get SQL from buffer
        std::string_view sql = pg::get_sql(buffer);
        if (sql.empty())
        {
            return type_mask;
        }

        // Get the parser from the session and classify
        // For now, we'll check common patterns if parser is not available
        type_mask = classify_sql(sql);
    }
    else if (cmd == pg::BIND)
    {
        // Bind doesn't change state, just binds parameters
        type_mask = TYPE_UNKNOWN;
    }
    else if (cmd == pg::EXECUTE)
    {
        // Execute - depends on what was parsed/bound
        // For now, mark as read to be safe
        type_mask = TYPE_READ;
    }
    else if (cmd == pg::SYNC)
    {
        // Sync is a transaction boundary marker
        type_mask = TYPE_UNKNOWN;
    }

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

mxs::Parser::TableNames PgQueryClassifier::get_table_names(const GWBUF& buffer) const
{
    // This would require parsing, for now return empty
    return mxs::Parser::TableNames{};
}

void PgQueryClassifier::track_prepared_statement(const std::string& name, const GWBUF& stmt)
{
    // GWBUF is not copyable - for now, just track the name
    // In a full implementation, we'd store the SQL string
}

const GWBUF* PgQueryClassifier::get_prepared_statement(const std::string& name) const
{
    auto it = m_prepared_stmts.find(name);
    if (it != m_prepared_stmts.end())
    {
        return &it->second;
    }
    return nullptr;
}

void PgQueryClassifier::remove_prepared_statement(const std::string& name)
{
    m_prepared_stmts.erase(name);
}

// Simple SQL classification based on keywords
uint32_t pgrwsplit::classify_sql(std::string_view sql)
{
    uint32_t type_mask = PgQueryClassifier::TYPE_UNKNOWN;

    // Handle empty string
    if (sql.empty())
    {
        return type_mask;
    }

    // Convert to uppercase for comparison
    std::string upper_sql;
    upper_sql.reserve(sql.size());
    for (char c : sql)
    {
        upper_sql.push_back(std::toupper(static_cast<unsigned char>(c)));
    }

    // Check for transaction commands first
    if (upper_sql.find("BEGIN") == 0 ||
        upper_sql.find("START TRANSACTION") == 0)
    {
        type_mask |= PgQueryClassifier::TYPE_BEGIN_TRX;

        // Check for READ ONLY / READ WRITE
        if (upper_sql.find("READ ONLY") != std::string::npos)
        {
            type_mask |= PgQueryClassifier::TYPE_READ;
        }
        else if (upper_sql.find("READ WRITE") != std::string::npos)
        {
            type_mask |= PgQueryClassifier::TYPE_WRITE;
        }
    }
    else if (upper_sql.find("COMMIT") == 0 ||
             upper_sql.find("END") == 0)
    {
        type_mask |= PgQueryClassifier::TYPE_COMMIT;
    }
    else if (upper_sql.find("ROLLBACK") == 0 ||
             upper_sql.find("ABORT") == 0)
    {
        type_mask |= PgQueryClassifier::TYPE_ROLLBACK;
    }
    // Check for SELECT - read query
    else if (upper_sql.find("SELECT") == 0 ||
             upper_sql.find("WITH") == 0)  // CTEs are typically read-only
    {
        type_mask |= PgQueryClassifier::TYPE_READ;

        // But check if it's SELECT INTO (write)
        if (upper_sql.find("INTO") != std::string::npos &&
            upper_sql.find("INTO TEMP") == std::string::npos)
        {
            type_mask |= PgQueryClassifier::TYPE_WRITE;
        }
    }
    // Check for INSERT, UPDATE, DELETE - write queries
    else if (upper_sql.find("INSERT") == 0 ||
             upper_sql.find("UPDATE") == 0 ||
             upper_sql.find("DELETE") == 0 ||
             upper_sql.find("MERGE") == 0)
    {
        type_mask |= PgQueryClassifier::TYPE_WRITE;
    }
    // Check for CREATE, ALTER, DROP - DDL (write)
    else if (upper_sql.find("CREATE") == 0 ||
             upper_sql.find("ALTER") == 0 ||
             upper_sql.find("DROP") == 0 ||
             upper_sql.find("TRUNCATE") == 0)
    {
        type_mask |= PgQueryClassifier::TYPE_WRITE;

        // Check for temporary tables
        if (upper_sql.find("CREATE TEMP") == 0 ||
            upper_sql.find("CREATE TEMPORARY") == 0)
        {
            type_mask |= PgQueryClassifier::TYPE_CREATE_TMP_TABLE;
        }
    }
    // Check for SET - session write
    else if (upper_sql.find("SET") == 0)
    {
        type_mask |= PgQueryClassifier::TYPE_SESSION_WRITE;
    }
    // Default to write for safety with unknown commands
    else
    {
        type_mask |= PgQueryClassifier::TYPE_WRITE;
    }

    return type_mask;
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
