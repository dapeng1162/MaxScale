/*
 * Copyright (c) 2026 MariaDB plc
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

/**
 * @file pg_testconnections.hh - PostgreSQL test framework for MaxScale
 *
 * This file provides PGTestConnections, a testing framework for PostgreSQL
 * read/write split testing in MaxScale.
 */

#include <maxtest/ccdefs.hh>
#include <maxpgsql/pg_connector.hh>
#include <maxtest/log.hh>
#include <maxtest/nodes.hh>

#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

namespace maxtest
{

/**
 * @brief Server status information as seen by MaxScale
 */
struct PgServerInfo
{
    using bitfield = uint32_t;
    static constexpr bitfield UNKNOWN = 0;
    static constexpr bitfield RUNNING = (1 << 0);
    static constexpr bitfield MASTER = (1 << 1);
    static constexpr bitfield SLAVE = (1 << 2);
    static constexpr bitfield MAINT = (1 << 3);
    static constexpr bitfield DRAINING = (1 << 4);
    static constexpr bitfield DRAINED = (1 << 5);
    static constexpr bitfield DOWN = (1 << 6);

    static constexpr bitfield master_st = MASTER | RUNNING;
    static constexpr bitfield slave_st = SLAVE | RUNNING;

    static std::string status_to_string(bitfield status);
    std::string        status_to_string() const;

    bool is_master() const { return (status & MASTER) != 0 && (status & RUNNING) != 0; }
    bool is_slave() const { return (status & SLAVE) != 0 && (status & RUNNING) != 0; }

    bool status_from_string(const std::string& source, const std::string& details);

    std::string name {"<unknown>"}; /**< Server name */
    bitfield    status {UNKNOWN};   /**< Status bitfield */
    int64_t     server_id {-1};     /**< Server ID */
    int64_t     rlag {-1};          /**< Replication lag in seconds */
    int64_t     connections {0};    /**< Number of connections */
};

/**
 * @brief Collection of server information
 */
class PgServersInfo
{
public:
    explicit PgServersInfo(TestLogger* log);

    void add(const PgServerInfo& info);
    void add(PgServerInfo&& info);

    const PgServerInfo& get(size_t i) const;
    PgServerInfo        get(const std::string& name) const;
    size_t              size() const;

    std::vector<PgServerInfo>::iterator begin();
    std::vector<PgServerInfo>::iterator end();

    PgServerInfo get_master() const;
    void         check_servers_status(const std::vector<PgServerInfo::bitfield>& expected_status);
    void         print();

private:
    std::vector<PgServerInfo> m_servers;
    TestLogger*               m_log {nullptr};
};

/**
 * @brief Manages a PostgreSQL backend node
 */
class PgNode
{
public:
    PgNode(const std::string& name,
           const std::string& host,
           int port,
           const std::string& user,
           const std::string& password);

    bool connect(const std::string& db = "test");
    void disconnect();
    bool is_connected() const;

    bool        cmd(const std::string& query);
    std::unique_ptr<mxb::QueryResult> query(const std::string& query);

    const std::string& name() const { return m_name; }
    const std::string& host() const { return m_host; }
    int                port() const { return m_port; }
    const char*        error() const;

    bool block();
    bool block_with_rst();
    bool unblock();
    bool is_blocked() const { return m_blocked; }

private:
    std::string        m_name;
    std::string        m_host;
    int                m_port;
    std::string        m_user;
    std::string        m_password;
    maxpgsql::PgSQL    m_conn;
    bool               m_blocked {false};
};

/**
 * @brief Manages a cluster of PostgreSQL nodes (master and slaves)
 */
class PgCluster
{
public:
    PgCluster() = default;
    ~PgCluster() = default;

    void add_node(std::unique_ptr<PgNode> node);

    bool connect(const std::string& db = "test");
    void disconnect();

    PgNode* master();
    PgNode* slave(int idx = 0);
    PgNode* node(int idx);

    size_t node_count() const { return m_nodes.size(); }

    bool block_node(int idx);
    bool block_node_with_rst(int idx);
    bool unblock_node(int idx);

    bool sync_slaves(int timeout_seconds = 30);

    std::vector<std::unique_ptr<PgNode>>::iterator begin() { return m_nodes.begin(); }
    std::vector<std::unique_ptr<PgNode>>::iterator end() { return m_nodes.end(); }

private:
    std::vector<std::unique_ptr<PgNode>> m_nodes;
};

/**
 * @brief Main test class for PostgreSQL read/write split testing
 */
class PGTestConnections
{
public:
    using StringSet = std::set<std::string>;

    PGTestConnections();
    PGTestConnections(int argc, char* argv[]);
    ~PGTestConnections();

    int&  global_result;    /**< Result of test, 0 if PASSED */
    bool  smoke {true};     /**< Quick mode flag */

    /**
     * @brief Initialize test connections
     * @return 0 on success
     */
    int initialize();

    /**
     * @brief Check if test is still ok
     */
    bool ok() const { return m_global_result == 0; }

    /**
     * @brief Check if test has failed
     */
    bool failed() const { return m_global_result != 0; }

    /**
     * @brief Add test result
     */
    void add_result(bool result, const char* format, ...) mxb_attribute((format(printf, 3, 4)));

    /**
     * @brief Check expectation
     */
    bool expect(bool result, const char* format, ...) mxb_attribute((format(printf, 3, 4)));

    void add_failure(const char* format, ...) mxb_attribute((format(printf, 2, 3)));

    /**
     * @brief Print with timestamp
     */
    void tprintf(const char* format, ...) mxb_attribute((format(printf, 2, 3)));

    /**
     * @brief Inject message into maxscale.log
     */
    void log_printf(const char* format, ...) mxb_attribute((format(printf, 2, 3)));

    /**
     * @brief Reset timeout counter
     */
    void reset_timeout(uint32_t limit = 300);

    // Connection management
    bool connect_maxscale(const std::string& db = "test");
    bool connect_master(const std::string& db = "test");
    bool connect_slave(const std::string& db = "test");
    void disconnect_maxscale();
    void disconnect_all();

    // Query execution (Simple Query Protocol)
    bool                              cmd_maxscale(const std::string& query);
    std::unique_ptr<mxb::QueryResult> query_maxscale(const std::string& query);
    bool                              cmd_master(const std::string& query);
    std::unique_ptr<mxb::QueryResult> query_master(const std::string& query);
    bool                              cmd_slave(const std::string& query);
    std::unique_ptr<mxb::QueryResult> query_slave(const std::string& query);

    // Query execution (Extended Query Protocol)
    std::unique_ptr<mxb::QueryResult> query_params_maxscale(const std::string& sql,
                                                            int nParams,
                                                            const char* const* params);
    bool cmd_params_maxscale(const std::string& sql, int nParams, const char* const* params);
    bool prepare_maxscale(const std::string& stmt_name, const std::string& sql, int nParams);
    std::unique_ptr<mxb::QueryResult> query_prepared_maxscale(const std::string& stmt_name,
                                                              int nParams,
                                                              const char* const* params);
    bool cmd_prepared_maxscale(const std::string& stmt_name, int nParams, const char* const* params);

    // Routing verification
    bool is_connected_to_master();
    bool is_connected_to_slave();

    /**
     * @brief Get the backend node type currently connected to
     * @return "master", "slave", or "unknown"
     */
    std::string get_backend_node_type();

    // MaxScale API
    PgServersInfo get_servers();
    StringSet     get_server_status(const std::string& name);
    void          wait_for_monitor(int intervals = 1);

    // MaxCtrl commands
    struct CmdResult
    {
        int         rc {0};
        std::string output;
    };
    CmdResult maxctrl(const std::string& cmd, bool sudo = true);
    void      check_maxctrl(const std::string& cmd, bool sudo = true);

    // REST API
    CmdResult curl_rest_api(const std::string& path);

    // Backend node management
    bool block_node(int node);
    bool block_node_with_rst(int node);
    bool unblock_node(int node);
    bool sync_slaves(int timeout_seconds = 30);

    // Test helpers
    bool insert_select(int N);
    int  check_maxscale_alive();

    // COPY helpers
    bool start_copy_maxscale(const std::string& query);
    bool put_copy_data_maxscale(const std::string& data);
    bool put_copy_end_maxscale(const std::string& error_msg = "");
    std::string get_copy_data_maxscale(bool& is_error);
    bool finish_copy_maxscale();

    mxt::TestLogger& logger() const;

private:
    int m_global_result {0};
    int m_argc {0};
    char** m_argv {nullptr};

    // Move pg_cluster declaration here to fix initialization order
    // (it was public before, but we can keep it accessible)
public:
    PgCluster* pg_cluster;

private:

    // Configuration
    std::string m_mxs_host;
    int         m_mxs_port {4008};
    std::string m_mxs_user;
    std::string m_mxs_password;

    std::string m_rest_user;
    std::string m_rest_pw;
    std::string m_rest_port;

    std::string m_backend_user;
    std::string m_backend_password;

    std::vector<std::string> m_backend_hosts;
    std::vector<int>         m_backend_ports;

    // Connections
    std::unique_ptr<maxpgsql::PgSQL> m_mxs_conn;
    std::unique_ptr<maxpgsql::PgSQL> m_master_conn;
    std::unique_ptr<maxpgsql::PgSQL> m_slave_conn;

    mutable std::unique_ptr<mxt::TestLogger> m_logger;

    void read_env_variables();
    void setup_cluster();
};

} // namespace maxtest

using maxtest::PGTestConnections;
using maxtest::PgCluster;
using maxtest::PgNode;
using maxtest::PgServersInfo;
using maxtest::PgServerInfo;
