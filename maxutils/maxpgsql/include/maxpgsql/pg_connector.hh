/*
 * Copyright (c) 2023 MariaDB plc, Finnish Branch
 *
 * Use of this software is governed by the Business Source License included
 * in the LICENSE.TXT file and at www.mariadb.com/bsl11.
 *
 * Change Date: 2026-09-21
 *
 * On the date above, in accordance with the Business Source License, use
 * of this software will be governed by version 2 or later of the General
 * Public License.
 */
#pragma once

#include <maxpgsql/ccdefs.hh>

#include <memory>
#include <string>
#include <maxbase/ssl.hh>
#include <maxbase/queryresult.hh>
#include <libpq-fe.h>

namespace maxpgsql
{
/**
 * Convenience class for working with Pg connections.
 */
class PgSQL final
{
public:
    PgSQL() = default;
    virtual ~PgSQL();
    PgSQL(const PgSQL& rhs) = delete;
    PgSQL& operator=(const PgSQL& rhs) = delete;

    PgSQL(PgSQL&& conn) noexcept;
    PgSQL& operator=(PgSQL&& rhs) noexcept;

    struct ConnectionSettings
    {
        std::string user;
        std::string password;

        int            connect_timeout {0};
        int            read_timeout {0};
        int            write_timeout {0};
        mxb::SSLConfig ssl;
    };
    /**
     * Open a new database connection.
     *
     * @param host Server host/ip
     * @param port Server port
     * @param db Database to connect to
     * @return True on success
     */
    bool open(const std::string& host, int port, const std::string& db);

    /**
     * Close connection.
     */
    void close();

    /**
     * Ping the server.
     * @return True on success
     */
    bool ping();

    bool        is_open() const;
    const char* error() const;

    struct VersionInfo
    {
        int         version {0};
        std::string info;
    };
    VersionInfo get_version_info();

    ConnectionSettings& connection_settings();

    /**
     * Run a query which returns no data.
     *
     * @param query SQL to run
     * @return True on success
     */
    bool cmd(const std::string& query);

    /**
     * Run a query which returns data.
     *
     * @param query SQL to run
     * @return Query results on success, null otherwise
     */
    std::unique_ptr<mxb::QueryResult> query(const std::string& query);

    /**
     * Run a query with parameters which returns data.
     * Uses PostgreSQL Extended Query Protocol (PQexecParams).
     *
     * @param sql SQL to run
     * @param nParams Number of parameters
     * @param params Parameter values
     * @return Query results on success, null otherwise
     */
    std::unique_ptr<mxb::QueryResult> query_params(const std::string& sql,
                                                   int nParams,
                                                   const char* const* params);

    /**
     * Run a query with parameters which returns no data.
     * Uses PostgreSQL Extended Query Protocol (PQexecParams).
     *
     * @param sql SQL to run
     * @param nParams Number of parameters
     * @param params Parameter values
     * @return True on success
     */
    bool cmd_params(const std::string& sql, int nParams, const char* const* params);

    /**
     * Prepare a named statement.
     * Uses PostgreSQL Extended Query Protocol (PQprepare).
     *
     * @param stmt_name Statement name
     * @param sql SQL to prepare
     * @param nParams Number of parameters
     * @return True on success
     */
    bool prepare(const std::string& stmt_name, const std::string& sql, int nParams);

    /**
     * Execute a prepared statement which returns data.
     * Uses PostgreSQL Extended Query Protocol (PQexecPrepared).
     *
     * @param stmt_name Statement name
     * @param nParams Number of parameters
     * @param params Parameter values
     * @return Query results on success, null otherwise
     */
    std::unique_ptr<mxb::QueryResult> query_prepared(const std::string& stmt_name,
                                                     int nParams,
                                                     const char* const* params);

    /**
     * Execute a prepared statement which returns no data.
     *
     * @param stmt_name Statement name
     * @param nParams Number of parameters
     * @param params Parameter values
     * @return True on success
     */
    bool cmd_prepared(const std::string& stmt_name, int nParams, const char* const* params);

private:
    PGconn*            m_conn {nullptr};
    ConnectionSettings m_settings;
    std::string        m_errormsg;

    void        move_helper(PgSQL&& other);
    std::string read_pg_error() const;
    PGresult*   PQexec_with_timeout(const std::string& query);
};
}
