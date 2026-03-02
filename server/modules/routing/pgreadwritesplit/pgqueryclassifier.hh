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

#include <maxscale/ccdefs.hh>
#include <maxscale/buffer.hh>
#include <maxscale/parser.hh>
#include <cstdint>
#include <string>
#include <map>
#include <set>

namespace pgrwsplit
{

/**
 * PostgreSQL-specific query classifier
 *
 * Uses the pp_pg_query parser plugin for SQL parsing and classification.
 * Independent from the MariaDB QueryClassifier.
 */
class PgQueryClassifier
{
public:
    /**
     * Query type bits - using mxs::sql::Type where applicable
     */
    enum QueryType : uint32_t
    {
        TYPE_UNKNOWN       = mxs::sql::TYPE_UNKNOWN,
        TYPE_READ          = mxs::sql::TYPE_READ,
        TYPE_WRITE         = mxs::sql::TYPE_WRITE,
        TYPE_SESSION_WRITE = mxs::sql::TYPE_SESSION_WRITE,
        TYPE_BEGIN_TRX     = mxs::sql::TYPE_BEGIN_TRX,
        TYPE_COMMIT        = mxs::sql::TYPE_COMMIT,
        TYPE_ROLLBACK      = mxs::sql::TYPE_ROLLBACK,
        TYPE_CREATE_TMP_TABLE = mxs::sql::TYPE_CREATE_TMP_TABLE,
    };

    PgQueryClassifier() = default;
    ~PgQueryClassifier() = default;

    /**
     * Classify a query buffer
     *
     * @param buffer The query buffer to classify
     * @return Query type bitmask
     */
    uint32_t classify(const GWBUF& buffer) const;

    /**
     * Check if a query type is a read query
     */
    static bool is_read_query(uint32_t type);

    /**
     * Check if a query type is a write query
     */
    static bool is_write_query(uint32_t type);

    /**
     * Check if a query type is a transaction command
     */
    static bool is_transaction_command(uint32_t type);

    /**
     * Check if query creates temporary tables
     */
    static bool creates_temporary_table(uint32_t type);

    /**
     * Get table names from query (if available)
     */
    mxs::Parser::TableNames get_table_names(const GWBUF& buffer) const;

    /**
     * Track prepared statement
     */
    void track_prepared_statement(const std::string& name, const GWBUF& stmt);

    /**
     * Get the SQL from a prepared statement
     */
    const GWBUF* get_prepared_statement(const std::string& name) const;

    /**
     * Remove a prepared statement from tracking
     */
    void remove_prepared_statement(const std::string& name);

private:
    // Prepared statement tracking - mutable because classify() is const
    mutable std::map<std::string, GWBUF> m_prepared_stmts;
};

/**
 * Convert query type to human-readable string
 */
const char* query_type_to_string(uint32_t type);

/**
 * Convert route target to human-readable string
 */
const char* target_to_string(uint8_t target);

/**
 * Simple SQL classification based on keywords (implementation internal)
 */
uint32_t classify_sql(std::string_view sql);

} // namespace pgrwsplit
