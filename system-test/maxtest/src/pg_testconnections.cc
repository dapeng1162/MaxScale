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

#include <maxtest/pg_testconnections.hh>
#include <maxbase/format.hh>
#include <maxbase/string.hh>
#include <libpq-fe.h>

#include <chrono>
#include <thread>
#include <cstdarg>
#include <cstdlib>

using std::string;
using std::unique_ptr;
using std::make_unique;
using mxb::QueryResult;

namespace maxtest
{

// PgServerInfo implementation
std::string PgServerInfo::status_to_string(bitfield status)
{
    std::vector<std::string> parts;
    if (status & RUNNING)
        parts.push_back("Running");
    if (status & MASTER)
        parts.push_back("Master");
    if (status & SLAVE)
        parts.push_back("Slave");
    if (status & MAINT)
        parts.push_back("Maintenance");
    if (status & DRAINING)
        parts.push_back("Draining");
    if (status & DRAINED)
        parts.push_back("Drained");
    if (status & DOWN)
        parts.push_back("Down");

    if (parts.empty())
        parts.push_back("Unknown");

    return mxb::join(parts, ", ");
}

std::string PgServerInfo::status_to_string() const
{
    return status_to_string(status);
}

// PgServersInfo implementation
PgServersInfo::PgServersInfo(TestLogger* log)
    : m_log(log)
{
}

void PgServersInfo::add(const PgServerInfo& info)
{
    m_servers.push_back(info);
}

void PgServersInfo::add(PgServerInfo&& info)
{
    m_servers.push_back(std::move(info));
}

const PgServerInfo& PgServersInfo::get(size_t i) const
{
    return m_servers.at(i);
}

PgServerInfo PgServersInfo::get(const std::string& name) const
{
    for (const auto& srv : m_servers)
    {
        if (srv.name == name)
        {
            return srv;
        }
    }
    return PgServerInfo{};
}

size_t PgServersInfo::size() const
{
    return m_servers.size();
}

std::vector<PgServerInfo>::iterator PgServersInfo::begin()
{
    return m_servers.begin();
}

std::vector<PgServerInfo>::iterator PgServersInfo::end()
{
    return m_servers.end();
}

PgServerInfo PgServersInfo::get_master() const
{
    for (const auto& srv : m_servers)
    {
        if (srv.is_master())
        {
            return srv;
        }
    }
    return PgServerInfo{};
}

void PgServersInfo::check_servers_status(const std::vector<PgServerInfo::bitfield>& expected_status)
{
    bool ok = true;
    if (expected_status.size() != m_servers.size())
    {
        m_log->add_failure("Expected %zu servers, got %zu",
                           expected_status.size(), m_servers.size());
        ok = false;
    }
    else
    {
        for (size_t i = 0; i < m_servers.size(); i++)
        {
            if (m_servers[i].status != expected_status[i])
            {
                m_log->add_failure("Server %s: expected status '%s', got '%s'",
                                   m_servers[i].name.c_str(),
                                   PgServerInfo::status_to_string(expected_status[i]).c_str(),
                                   m_servers[i].status_to_string().c_str());
                ok = false;
            }
        }
    }
}

void PgServersInfo::print()
{
    for (const auto& srv : m_servers)
    {
        m_log->log_msgf("  %s: %s (lag: %ld, conns: %ld)",
                        srv.name.c_str(),
                        srv.status_to_string().c_str(),
                        srv.rlag,
                        srv.connections);
    }
}

// PgNode implementation
PgNode::PgNode(const std::string& name,
               const std::string& host,
               int port,
               const std::string& user,
               const std::string& password)
    : m_name(name)
    , m_host(host)
    , m_port(port)
    , m_user(user)
    , m_password(password)
{
}

bool PgNode::connect(const std::string& db)
{
    auto& settings = m_conn.connection_settings();
    settings.user = m_user;
    settings.password = m_password;
    settings.connect_timeout = 10;
    settings.read_timeout = 30;
    settings.write_timeout = 30;
    return m_conn.open(m_host, m_port, db);
}

void PgNode::disconnect()
{
    m_conn.close();
}

bool PgNode::is_connected() const
{
    return m_conn.is_open();
}

bool PgNode::cmd(const std::string& query)
{
    return m_conn.cmd(query);
}

unique_ptr<QueryResult> PgNode::query(const std::string& query)
{
    return m_conn.query(query);
}

const char* PgNode::error() const
{
    return m_conn.error();
}

bool PgNode::block()
{
    // Use iptables to block PostgreSQL port (DROP - silent discard)
    char cmd[256];
    snprintf(cmd, sizeof(cmd),
             "sudo iptables -A INPUT -p tcp --dport %d -j DROP 2>/dev/null || true", m_port);
    int rc = system(cmd);
    m_blocked = (rc == 0);
    return m_blocked;
}

bool PgNode::block_with_rst()
{
    // First: actively kill existing established connections to this port using ss -K.
    // Then: install iptables REJECT rules to block new connection attempts.
    char cmd[512];
    snprintf(cmd, sizeof(cmd),
             "sudo ss -K dst 127.0.0.1 dport = %d 2>/dev/null || true && "
             "sudo iptables -I INPUT 1 -p tcp --dport %d -j REJECT --reject-with tcp-reset 2>/dev/null || true && "
             "sudo iptables -I OUTPUT 1 -p tcp --dport %d -j REJECT --reject-with tcp-reset 2>/dev/null || true",
             m_port, m_port, m_port);
    int rc = system(cmd);
    m_blocked = (rc == 0);
    return m_blocked;
}

bool PgNode::unblock()
{
    char cmd[256];
    snprintf(cmd, sizeof(cmd),
             "sudo iptables -F 2>/dev/null || true");
    int rc = system(cmd);
    m_blocked = (rc != 0);
    return !m_blocked;
}

// PgCluster implementation
void PgCluster::add_node(unique_ptr<PgNode> node)
{
    m_nodes.push_back(std::move(node));
}

bool PgCluster::connect(const std::string& db)
{
    bool ok = true;
    for (auto& node : m_nodes)
    {
        if (!node->connect(db))
        {
            ok = false;
        }
    }
    return ok;
}

void PgCluster::disconnect()
{
    for (auto& node : m_nodes)
    {
        node->disconnect();
    }
}

PgNode* PgCluster::master()
{
    // First node is master
    if (!m_nodes.empty())
    {
        return m_nodes[0].get();
    }
    return nullptr;
}

PgNode* PgCluster::slave(int idx)
{
    // Nodes 1+ are slaves
    if (idx + 1 < (int)m_nodes.size())
    {
        return m_nodes[idx + 1].get();
    }
    return nullptr;
}

PgNode* PgCluster::node(int idx)
{
    if (idx >= 0 && idx < (int)m_nodes.size())
    {
        return m_nodes[idx].get();
    }
    return nullptr;
}

bool PgCluster::block_node(int idx)
{
    if (auto* n = node(idx))
    {
        return n->block();
    }
    return false;
}

bool PgCluster::block_node_with_rst(int idx)
{
    if (auto* n = node(idx))
    {
        return n->block_with_rst();
    }
    return false;
}

bool PgCluster::unblock_node(int idx)
{
    if (auto* n = node(idx))
    {
        return n->unblock();
    }
    return false;
}

bool PgCluster::sync_slaves(int timeout_seconds)
{
    auto* m = master();
    if (!m)
        return false;

    // Ensure master is connected
    if (!m->is_connected())
    {
        if (!m->connect())
        {
            return false;
        }
    }

    auto master_result = m->query("SELECT pg_current_wal_lsn()");
    if (!master_result || !master_result->next_row())
        return false;

    string master_lsn = master_result->get_string(0);

    auto start = std::chrono::steady_clock::now();
    for (auto& slave_node : m_nodes)
    {
        if (slave_node.get() == m)
            continue;

        // Ensure slave is connected
        if (!slave_node->is_connected())
        {
            if (!slave_node->connect())
            {
                return false;
            }
        }

        while (true)
        {
            // Check if slave's received LSN has caught up with master's current LSN
            // Using pg_last_wal_receive_lsn is more appropriate here because:
            // 1. It reflects what WAL the slave has received from master
            // 2. It changes immediately when replication happens
            // 3. For DML sync check, we care about data being received, not necessarily replayed
            string query = "SELECT pg_wal_lsn_diff(pg_last_wal_receive_lsn(), '" + master_lsn + "')";
            auto slave_result = slave_node->query(query);
            if (slave_result && slave_result->next_row())
            {
                int64_t lsn_diff = slave_result->get_int(0);
                // lsn_diff >= 0 means slave has received all WAL up to master's position
                if (lsn_diff >= 0)
                {
                    break;
                }
            }

            auto elapsed = std::chrono::steady_clock::now() - start;
            if (std::chrono::duration_cast<std::chrono::seconds>(elapsed).count() >= timeout_seconds)
            {
                return false;  // Timeout
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
    }
    return true;
}

// PGTestConnections implementation
static const char* get_env_or_default(const char* name, const char* default_val)
{
    const char* val = getenv(name);
    return val ? val : default_val;
}

static int get_env_int_or_default(const char* name, int default_val)
{
    const char* val = getenv(name);
    if (val)
    {
        return atoi(val);
    }
    return default_val;
}

PGTestConnections::PGTestConnections()
    : global_result(m_global_result)
    , pg_cluster(new PgCluster())
{
}

PGTestConnections::PGTestConnections(int argc, char* argv[])
    : global_result(m_global_result)
    , m_argc(argc)
    , m_argv(argv)
    , pg_cluster(new PgCluster())
{
    read_env_variables();
    setup_cluster();
}

PGTestConnections::~PGTestConnections()
{
    disconnect_all();
    delete pg_cluster;
}

void PGTestConnections::read_env_variables()
{
    // MaxScale connection settings
    m_mxs_host = get_env_or_default("PG_MXS_HOST", "127.0.0.1");
    m_mxs_port = get_env_int_or_default("PG_MXS_PORT", 4008);
    m_mxs_user = get_env_or_default("PG_MXS_USER", "test");
    m_mxs_password = get_env_or_default("PG_MXS_PASSWORD", "test");

    // REST API settings
    m_rest_user = get_env_or_default("PG_MXS_REST_USER", "admin");
    m_rest_pw = get_env_or_default("PG_MXS_REST_PASSWORD", "mariadb");
    m_rest_port = get_env_or_default("PG_MXS_REST_PORT", "8989");

    // Backend settings
    m_backend_user = get_env_or_default("PG_BACKEND_USER", "test");
    m_backend_password = get_env_or_default("PG_BACKEND_PASSWORD", "test");

    // Backend nodes (support up to 4 nodes: 1 master + 3 slaves)
    const char* master_host = get_env_or_default("PG_MASTER_HOST", "127.0.0.1");
    int master_port = get_env_int_or_default("PG_MASTER_PORT", 5432);
    m_backend_hosts.push_back(master_host);
    m_backend_ports.push_back(master_port);

    // Slaves
    const char* slave1_host = getenv("PG_SLAVE1_HOST");
    if (slave1_host)
    {
        m_backend_hosts.push_back(slave1_host);
        m_backend_ports.push_back(get_env_int_or_default("PG_SLAVE1_PORT", 5433));
    }

    const char* slave2_host = getenv("PG_SLAVE2_HOST");
    if (slave2_host)
    {
        m_backend_hosts.push_back(slave2_host);
        m_backend_ports.push_back(get_env_int_or_default("PG_SLAVE2_PORT", 5434));
    }

    const char* slave3_host = getenv("PG_SLAVE3_HOST");
    if (slave3_host)
    {
        m_backend_hosts.push_back(slave3_host);
        m_backend_ports.push_back(get_env_int_or_default("PG_SLAVE3_PORT", 5435));
    }

    // Smoke mode
    const char* smoke_env = getenv("PG_SMOKE");
    if (smoke_env)
    {
        smoke = (strcmp(smoke_env, "1") == 0 || strcasecmp(smoke_env, "true") == 0
                 || strcasecmp(smoke_env, "yes") == 0);
    }
}

void PGTestConnections::setup_cluster()
{
    for (size_t i = 0; i < m_backend_hosts.size(); i++)
    {
        string name = (i == 0) ? "master" : mxb::string_printf("slave%zu", i);
        auto node = make_unique<PgNode>(name,
                                         m_backend_hosts[i],
                                         m_backend_ports[i],
                                         m_backend_user,
                                         m_backend_password);
        pg_cluster->add_node(std::move(node));
    }
}

int PGTestConnections::initialize()
{
    read_env_variables();
    setup_cluster();
    return 0;
}

void PGTestConnections::add_result(bool result, const char* format, ...)
{
    if (result)
    {
        va_list ap;
        va_start(ap, format);
        char buf[1024];
        vsnprintf(buf, sizeof(buf), format, ap);
        va_end(ap);
        logger().add_failure("%s", buf);
        m_global_result++;
    }
}

bool PGTestConnections::expect(bool result, const char* format, ...)
{
    if (!result)
    {
        va_list ap;
        va_start(ap, format);
        char buf[1024];
        vsnprintf(buf, sizeof(buf), format, ap);
        va_end(ap);
        logger().add_failure("%s", buf);
        m_global_result++;
    }
    return result;
}

void PGTestConnections::add_failure(const char* format, ...)
{
    va_list ap;
    va_start(ap, format);
    char buf[1024];
    vsnprintf(buf, sizeof(buf), format, ap);
    va_end(ap);
    logger().add_failure("%s", buf);
    m_global_result++;
}

void PGTestConnections::tprintf(const char* format, ...)
{
    va_list ap;
    va_start(ap, format);
    char buf[1024];
    vsnprintf(buf, sizeof(buf), format, ap);
    va_end(ap);
    logger().log_msgf("%s", buf);
}

void PGTestConnections::log_printf(const char* format, ...)
{
    va_list ap;
    va_start(ap, format);
    char buf[1024];
    vsnprintf(buf, sizeof(buf), format, ap);
    va_end(ap);

    // Use logger to log the message
    logger().log_msgf("[LOG] %s", buf);
}

void PGTestConnections::reset_timeout(uint32_t limit)
{
    // TODO: Implement timeout mechanism if needed
    (void)limit;
}

bool PGTestConnections::connect_maxscale(const std::string& db)
{
    if (!m_mxs_conn)
    {
        m_mxs_conn = make_unique<maxpgsql::PgSQL>();
    }
    auto& settings = m_mxs_conn->connection_settings();
    settings.user = m_mxs_user;
    settings.password = m_mxs_password;
    // Set reasonable timeouts for test environment
    settings.connect_timeout = 10;
    settings.read_timeout = 30;
    settings.write_timeout = 30;
    bool ok = m_mxs_conn->open(m_mxs_host, m_mxs_port, db);
    if (!ok)
    {
        tprintf("Failed to connect to MaxScale at %s:%d - %s",
                m_mxs_host.c_str(), m_mxs_port, m_mxs_conn->error());
    }
    return ok;
}

bool PGTestConnections::connect_master(const std::string& db)
{
    auto* master = pg_cluster->master();
    if (!master)
        return false;
    return master->connect(db);
}

bool PGTestConnections::connect_slave(const std::string& db)
{
    auto* slave = pg_cluster->slave(0);
    if (!slave)
        return false;
    return slave->connect(db);
}

void PGTestConnections::disconnect_maxscale()
{
    if (m_mxs_conn)
    {
        m_mxs_conn->close();
    }
}

void PGTestConnections::disconnect_all()
{
    disconnect_maxscale();
    if (pg_cluster)
    {
        pg_cluster->disconnect();
    }
}

bool PGTestConnections::cmd_maxscale(const std::string& query)
{
    if (!m_mxs_conn || !m_mxs_conn->is_open())
    {
        add_failure("Not connected to MaxScale");
        return false;
    }
    return m_mxs_conn->cmd(query);
}

unique_ptr<QueryResult> PGTestConnections::query_maxscale(const std::string& query)
{
    if (!m_mxs_conn)
    {
        add_failure("MaxScale connection object is null");
        return nullptr;
    }
    if (!m_mxs_conn->is_open())
    {
        add_failure("MaxScale connection is not open: %s", m_mxs_conn->error());
        return nullptr;
    }
    return m_mxs_conn->query(query);
}

unique_ptr<QueryResult> PGTestConnections::query_params_maxscale(const std::string& sql,
                                                                 int nParams,
                                                                 const char* const* params)
{
    if (!m_mxs_conn)
    {
        add_failure("MaxScale connection object is null");
        return nullptr;
    }
    if (!m_mxs_conn->is_open())
    {
        add_failure("MaxScale connection is not open: %s", m_mxs_conn->error());
        return nullptr;
    }
    return m_mxs_conn->query_params(sql, nParams, params);
}

bool PGTestConnections::cmd_params_maxscale(const std::string& sql,
                                            int nParams, const char* const* params)
{
    if (!m_mxs_conn || !m_mxs_conn->is_open())
    {
        add_failure("Not connected to MaxScale");
        return false;
    }
    return m_mxs_conn->cmd_params(sql, nParams, params);
}

bool PGTestConnections::prepare_maxscale(const std::string& stmt_name,
                                         const std::string& sql, int nParams)
{
    if (!m_mxs_conn || !m_mxs_conn->is_open())
    {
        add_failure("Not connected to MaxScale");
        return false;
    }
    return m_mxs_conn->prepare(stmt_name, sql, nParams);
}

unique_ptr<QueryResult> PGTestConnections::query_prepared_maxscale(const std::string& stmt_name,
                                                                   int nParams,
                                                                   const char* const* params)
{
    if (!m_mxs_conn)
    {
        add_failure("MaxScale connection object is null");
        return nullptr;
    }
    if (!m_mxs_conn->is_open())
    {
        add_failure("MaxScale connection is not open: %s", m_mxs_conn->error());
        return nullptr;
    }
    return m_mxs_conn->query_prepared(stmt_name, nParams, params);
}

bool PGTestConnections::cmd_prepared_maxscale(const std::string& stmt_name,
                                              int nParams, const char* const* params)
{
    if (!m_mxs_conn || !m_mxs_conn->is_open())
    {
        add_failure("Not connected to MaxScale");
        return false;
    }
    return m_mxs_conn->cmd_prepared(stmt_name, nParams, params);
}

bool PGTestConnections::cmd_master(const std::string& query)
{
    auto* master = pg_cluster->master();
    if (!master)
    {
        add_failure("No master node available");
        return false;
    }
    return master->cmd(query);
}

unique_ptr<QueryResult> PGTestConnections::query_master(const std::string& query)
{
    auto* master = pg_cluster->master();
    if (!master)
    {
        add_failure("No master node available");
        return nullptr;
    }
    return master->query(query);
}

bool PGTestConnections::cmd_slave(const std::string& query)
{
    auto* slave = pg_cluster->slave(0);
    if (!slave)
    {
        add_failure("No slave node available");
        return false;
    }
    return slave->cmd(query);
}

unique_ptr<QueryResult> PGTestConnections::query_slave(const std::string& query)
{
    auto* slave = pg_cluster->slave(0);
    if (!slave)
    {
        add_failure("No slave node available");
        return nullptr;
    }
    return slave->query(query);
}

bool PGTestConnections::is_connected_to_master()
{
    auto result = query_maxscale("SELECT pg_is_in_recovery()");
    if (result && result->next_row())
    {
        string val = result->get_string(0);
        return val == "f";  // false = master
    }
    return false;
}

bool PGTestConnections::is_connected_to_slave()
{
    auto result = query_maxscale("SELECT pg_is_in_recovery()");
    if (result && result->next_row())
    {
        string val = result->get_string(0);
        return val == "t";  // true = slave
    }
    return false;
}

std::string PGTestConnections::get_backend_node_type()
{
    auto result = query_maxscale("SELECT pg_is_in_recovery()");
    if (result && result->next_row())
    {
        string val = result->get_string(0);
        return (val == "t") ? "slave" : "master";
    }
    return "unknown";
}

PGTestConnections::CmdResult PGTestConnections::curl_rest_api(const std::string& path)
{
    CmdResult result;
    string cmd = mxb::string_printf(
        "curl -s -u %s:%s http://%s:%s%s",
        m_rest_user.c_str(),
        m_rest_pw.c_str(),
        m_mxs_host.c_str(),
        m_rest_port.c_str(),
        path.c_str());

    FILE* fp = popen(cmd.c_str(), "r");
    if (fp)
    {
        char buf[4096];
        while (fgets(buf, sizeof(buf), fp))
        {
            result.output += buf;
        }
        result.rc = pclose(fp);
    }
    else
    {
        result.rc = -1;
    }
    return result;
}

PgServersInfo PGTestConnections::get_servers()
{
    PgServersInfo info(&logger());
    auto result = curl_rest_api("/v1/servers");

    if (result.rc != 0)
    {
        logger().add_failure("Failed to get servers from REST API: %s", result.output.c_str());
        return info;
    }

    // Parse JSON response
    // Format: {"data": [{"id": "server1", "attributes": {"state": "Master,Running", ...}}, ...]}
    // Simple parsing - looking for server entries
    size_t pos = 0;
    while ((pos = result.output.find("\"id\":", pos)) != string::npos)
    {
        PgServerInfo srv;

        // Extract server name
        size_t name_start = result.output.find("\"", pos + 5);
        if (name_start != string::npos)
        {
            size_t name_end = result.output.find("\"", name_start + 1);
            if (name_end != string::npos)
            {
                srv.name = result.output.substr(name_start + 1, name_end - name_start - 1);
            }
        }

        // Find state field
        size_t state_pos = result.output.find("\"state\":", pos);
        if (state_pos != string::npos && state_pos < result.output.find("\"id\":", pos + 1))
        {
            size_t state_start = result.output.find("\"", state_pos + 8);
            if (state_start != string::npos)
            {
                size_t state_end = result.output.find("\"", state_start + 1);
                if (state_end != string::npos)
                {
                    string state = result.output.substr(state_start + 1, state_end - state_start - 1);
                    srv.status_from_string(state, "");
                }
            }
        }

        info.add(srv);
        pos++;
    }

    return info;
}

bool PgServerInfo::status_from_string(const std::string& source, const std::string& details)
{
    (void)details;
    status = UNKNOWN;

    if (source.find("Running") != string::npos)
        status |= RUNNING;
    if (source.find("Master") != string::npos)
        status |= MASTER;
    if (source.find("Slave") != string::npos)
        status |= SLAVE;
    if (source.find("Maintenance") != string::npos)
        status |= MAINT;
    if (source.find("Draining") != string::npos)
        status |= DRAINING;
    if (source.find("Drained") != string::npos)
        status |= DRAINED;
    if (source.find("Down") != string::npos)
        status |= DOWN;

    return true;
}

PGTestConnections::StringSet PGTestConnections::get_server_status(const std::string& name)
{
    StringSet status_set;
    auto result = curl_rest_api(mxb::string_printf("/v1/servers/%s", name.c_str()));

    if (result.rc != 0)
    {
        return status_set;
    }

    // Parse state from JSON
    size_t state_pos = result.output.find("\"state\":");
    if (state_pos != string::npos)
    {
        size_t state_start = result.output.find("\"", state_pos + 8);
        if (state_start != string::npos)
        {
            size_t state_end = result.output.find("\"", state_start + 1);
            if (state_end != string::npos)
            {
                string state = result.output.substr(state_start + 1, state_end - state_start - 1);
                // Split by comma
                size_t start = 0;
                size_t end = state.find(",");
                while (end != string::npos)
                {
                    status_set.insert(state.substr(start, end - start));
                    start = end + 1;
                    end = state.find(",", start);
                }
                status_set.insert(state.substr(start));
            }
        }
    }

    return status_set;
}

void PGTestConnections::wait_for_monitor(int intervals)
{
    // Wait for monitor intervals (default 2 seconds per interval)
    std::this_thread::sleep_for(std::chrono::seconds(2 * intervals));
}

static string find_maxctrl()
{
    // Try to locate maxctrl executable
    const char* paths[] = {
        "/workspaces/run/mxs/bin/maxctrl",
        "/workspaces/run2/bin/maxctrl",
        "/usr/local/bin/maxctrl",
        "/usr/bin/maxctrl",
        nullptr
    };

    for (int i = 0; paths[i]; ++i)
    {
        if (access(paths[i], X_OK) == 0)
        {
            return paths[i];
        }
    }

    // Fall back to PATH lookup
    FILE* fp = popen("which maxctrl 2>/dev/null", "r");
    if (fp)
    {
        char buf[256];
        if (fgets(buf, sizeof(buf), fp))
        {
            pclose(fp);
            string path = buf;
            // Trim trailing newline
            if (!path.empty() && path.back() == '\n')
            {
                path.pop_back();
            }
            if (!path.empty())
            {
                return path;
            }
        }
        else
        {
            pclose(fp);
        }
    }

    return "maxctrl";
}

PGTestConnections::CmdResult PGTestConnections::maxctrl(const std::string& cmd, bool sudo)
{
    CmdResult result;
    static string maxctrl_path = find_maxctrl();
    string full_cmd = sudo ? "sudo " + maxctrl_path + " " : maxctrl_path + " ";
    full_cmd += cmd;

    FILE* fp = popen(full_cmd.c_str(), "r");
    if (fp)
    {
        char buf[4096];
        while (fgets(buf, sizeof(buf), fp))
        {
            result.output += buf;
        }
        result.rc = pclose(fp);
    }
    else
    {
        result.rc = -1;
    }
    return result;
}

void PGTestConnections::check_maxctrl(const std::string& cmd, bool sudo)
{
    auto result = maxctrl(cmd, sudo);
    expect(result.rc == 0, "Command '%s' should work: %s", cmd.c_str(), result.output.c_str());
}

bool PGTestConnections::block_node(int node)
{
    return pg_cluster->block_node(node);
}

bool PGTestConnections::block_node_with_rst(int node)
{
    return pg_cluster->block_node_with_rst(node);
}

bool PGTestConnections::unblock_node(int node)
{
    return pg_cluster->unblock_node(node);
}

bool PGTestConnections::sync_slaves(int timeout_seconds)
{
    return pg_cluster->sync_slaves(timeout_seconds);
}

bool PGTestConnections::insert_select(int N)
{
    // Create table
    if (!cmd_maxscale("CREATE TABLE IF NOT EXISTS t1 (id INT PRIMARY KEY, data TEXT)"))
    {
        return false;
    }

    // Insert data
    for (int i = 0; i < N; i++)
    {
        string sql = mxb::string_printf(
            "INSERT INTO t1 (id, data) VALUES (%d, 'data%d') ON CONFLICT (id) DO NOTHING",
            i, i);
        if (!cmd_maxscale(sql))
        {
            return false;
        }
    }

    // Sync slaves and verify
    sync_slaves();

    // Verify on slave
    auto* slave = pg_cluster->slave(0);
    if (slave && slave->is_connected())
    {
        auto result = slave->query("SELECT COUNT(*) FROM t1");
        if (result && result->next_row())
        {
            int count = result->get_int(0);
            if (count != N)
            {
                add_failure("Expected %d rows on slave, got %d", N, count);
                return false;
            }
        }
    }

    return true;
}

int PGTestConnections::check_maxscale_alive()
{
    if (!connect_maxscale())
    {
        add_failure("Cannot connect to MaxScale at %s:%d - %s",
                    m_mxs_host.c_str(), m_mxs_port,
                    m_mxs_conn ? m_mxs_conn->error() : "no connection");
        return 1;
    }

    auto result = query_maxscale("SELECT 1");
    if (!result)
    {
        add_failure("Failed to execute test query on MaxScale: %s",
                    m_mxs_conn ? m_mxs_conn->error() : "no connection");
        disconnect_maxscale();
        return 1;
    }

    disconnect_maxscale();
    return 0;
}

mxt::TestLogger& PGTestConnections::logger() const
{
    if (!m_logger)
    {
        m_logger = make_unique<mxt::TestLogger>();
    }
    return *m_logger;
}

bool PGTestConnections::start_copy_maxscale(const std::string& query)
{
    if (!m_mxs_conn)
    {
        add_failure("start_copy_maxscale: not connected to MaxScale");
        return false;
    }

    int dir = m_mxs_conn->start_copy(query);
    if (dir == 0)
    {
        add_failure("start_copy_maxscale failed: %s", m_mxs_conn->error());
        return false;
    }
    return true;
}

bool PGTestConnections::put_copy_data_maxscale(const std::string& data)
{
    if (!m_mxs_conn)
    {
        add_failure("put_copy_data_maxscale: not connected to MaxScale");
        return false;
    }

    bool ok = m_mxs_conn->put_copy_data(data);
    if (!ok)
    {
        add_failure("put_copy_data_maxscale failed: %s", m_mxs_conn->error());
    }
    return ok;
}

bool PGTestConnections::put_copy_end_maxscale(const std::string& error_msg)
{
    if (!m_mxs_conn)
    {
        add_failure("put_copy_end_maxscale: not connected to MaxScale");
        return false;
    }

    bool ok = m_mxs_conn->put_copy_end(error_msg);
    if (!ok)
    {
        add_failure("put_copy_end_maxscale failed: %s", m_mxs_conn->error());
    }
    return ok;
}

std::string PGTestConnections::get_copy_data_maxscale(bool& is_error)
{
    is_error = false;
    if (!m_mxs_conn)
    {
        add_failure("get_copy_data_maxscale: not connected to MaxScale");
        is_error = true;
        return {};
    }

    return m_mxs_conn->get_copy_data(is_error);
}

bool PGTestConnections::finish_copy_maxscale()
{
    if (!m_mxs_conn)
    {
        add_failure("finish_copy_maxscale: not connected to MaxScale");
        return false;
    }

    bool ok = m_mxs_conn->finish_copy();
    if (!ok)
    {
        add_failure("finish_copy_maxscale failed: %s", m_mxs_conn->error());
    }
    return ok;
}

} // namespace maxtest
