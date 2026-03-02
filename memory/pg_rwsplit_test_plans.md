# PostgreSQL ReadWriteSplit Router - Future Test Plans

This document contains test plans for future implementation phases.

## 1. Integration Tests

Located in `system-test/pg_rwsplit_integration_test.cc`

**Pattern**: Reference `system-test/readwritesplit.cc` but without mdbci dependency.

### Environment Configuration (env_config.json)
```json
{
  "maxscale": {
    "host": "127.0.0.1",
    "port": 4000,
    "admin_port": 8989,
    "admin_user": "admin",
    "admin_password": "mariadb"
  },
  "backend": {
    "primary": {
      "host": "127.0.0.1",
      "port": 5432,
      "user": "postgres",
      "password": "postgres"
    },
    "replicas": [
      {
        "host": "127.0.0.1",
        "port": 5433,
        "user": "postgres",
        "password": "postgres"
      },
      {
        "host": "127.0.0.1",
        "port": 5434,
        "user": "postgres",
        "password": "postgres"
      }
    ]
  },
  "test": {
    "max_replication_lag": 5,
    "test_database": "test_pg_rwsplit",
    "connection_timeout": 30
  }
}
```

### Test Framework
```cpp
// Test framework similar to system-test but using config file
class PgRWSplitIntegrationTest : public testing::Test {
protected:
    void SetUp() override {
        // Load env_config.json
        auto config = load_config("env_config.json");

        // Connect to MaxScale
        m_maxscale = std::make_unique<PgConnection>(
            config["maxscale"]["host"],
            config["maxscale"]["port"],
            config["backend"]["primary"]["user"],
            config["backend"]["primary"]["password"]
        );

        // Connect directly to backends for verification
        m_primary = std::make_unique<PgConnection>(...);
        for (auto& repl : config["backend"]["replicas"]) {
            m_replicas.push_back(std::make_unique<PgConnection>(...));
        }
    }

    std::unique_ptr<PgConnection> m_maxscale;
    std::unique_ptr<PgConnection> m_primary;
    std::vector<std::unique_ptr<PgConnection>> m_replicas;
};
```

### Test Cases

#### SimpleReadWriteSplit
```cpp
TEST_F(PgRWSplitIntegrationTest, SimpleReadWriteSplit) {
    // CREATE TABLE should go to primary
    m_maxscale->query("CREATE TABLE test_read_write (id INT PRIMARY KEY, data TEXT)");

    // Verify table exists on primary
    EXPECT_TRUE(m_primary->table_exists("test_read_write"));

    // INSERT should go to primary
    m_maxscale->query("INSERT INTO test_read_write VALUES (1, 'test')");

    // SELECT should go to replica (if available)
    auto result = m_maxscale->query("SELECT * FROM test_read_write");
    EXPECT_EQ(result->row_count(), 1);

    // Verify replica received replication
    for (auto& repl : m_replicas) {
        EXPECT_TRUE(repl->table_exists("test_read_write"));
    }
}
```

#### TransactionSticky
```cpp
TEST_F(PgRWSplitIntegrationTest, TransactionSticky) {
    // BEGIN should start transaction on primary
    m_maxscale->query("BEGIN");

    // SELECT inside transaction should stay on primary (not route to replica)
    m_maxscale->query("SELECT 1");

    // COMMIT should complete
    m_maxscale->query("COMMIT");

    // Verify transaction state tracking
    // (Check MaxScale diagnostics for routing decisions)
}
```

#### SessionCommandBroadcast
```cpp
TEST_F(PgRWSplitIntegrationTest, SessionCommandBroadcast) {
    // SET should be broadcast to all backends
    m_maxscale->query("SET application_name = 'test_session'");

    // Verify on all backends
    auto primary_val = m_primary->query("SHOW application_name");
    EXPECT_EQ(primary_val->get_string(0, 0), "test_session");

    for (auto& repl : m_replicas) {
        auto repl_val = repl->query("SHOW application_name");
        EXPECT_EQ(repl_val->get_string(0, 0), "test_session");
    }
}
```

#### MasterFailureFailOnWrite
```cpp
TEST_F(PgRWSplitIntegrationTest, MasterFailureFailOnWrite) {
    // Configure master_failure_mode=fail_on_write
    // Stop primary

    // Read should still work (routed to replica)
    auto result = m_maxscale->query("SELECT 1");
    EXPECT_TRUE(result->success());

    // Write should fail
    EXPECT_THROW(m_maxscale->query("INSERT INTO test_read_write VALUES (2, 'fail')"), PgError);
}
```

#### ReplicationLagFiltering
```cpp
TEST_F(PgRWSplitIntegrationTest, ReplicationLagFiltering) {
    // Configure max_replication_lag
    // Simulate lag on one replica (pause replication)

    // Reads should only go to non-lagging replica
    // Verify via MaxScale diagnostics
}
```

## 2. Protocol Tests

Located in `system-test/pg_rwsplit_protocol_test.cc`

```cpp
// Extended Query Protocol Tests
class PgRWSplitProtocolTest : public testing::Test {
protected:
    // Helper to send raw PostgreSQL protocol messages
    void send_parse(const std::string& stmt_name, const std::string& sql);
    void send_bind(const std::string& portal_name, const std::string& stmt_name);
    void send_execute(const std::string& portal_name);
    void send_sync();

    // Verify message routing
    void expect_parse_on(const std::string& backend);
    void expect_bind_on(const std::string& backend);
    void expect_execute_on(const std::string& backend);
    void expect_sync_on_all();
};
```

### Test Cases

#### LazyParseSelect
```cpp
TEST_F(PgRWSplitProtocolTest, LazyParseSelect) {
    // Parse a SELECT statement
    send_parse("stmt_select", "SELECT * FROM test_read_write WHERE id = $1");

    // Parse should NOT be sent to backend yet (lazy parse)
    expect_no_backend_traffic();

    // Bind
    send_bind("portal1", "stmt_select");

    // Bind should NOT be sent yet
    expect_no_backend_traffic();

    // Execute
    send_execute("portal1");

    // Now P/B/E should be sent together to replica (SELECT)
    expect_parse_on("replica1");
    expect_bind_on("replica1");
    expect_execute_on("replica1");
}
```

#### LazyParseInsert
```cpp
TEST_F(PgRWSplitProtocolTest, LazyParseInsert) {
    // Parse an INSERT statement
    send_parse("stmt_insert", "INSERT INTO test_read_write VALUES ($1, $2)");
    send_bind("portal1", "stmt_insert");
    send_execute("portal1");

    // Should be routed to primary (WRITE)
    expect_parse_on("primary");
    expect_bind_on("primary");
    expect_execute_on("primary");
}
```

#### SyncBroadcast
```cpp
TEST_F(PgRWSplitProtocolTest, SyncBroadcast) {
    // Execute on multiple backends
    send_parse("stmt1", "SELECT 1");
    send_bind("portal1", "stmt1");
    send_execute("portal1");

    send_parse("stmt2", "SELECT 2");
    send_bind("portal2", "stmt2");
    send_execute("portal2");

    // Sync should be broadcast to all backends that received Execute
    send_sync();
    expect_sync_on("backend1");
    expect_sync_on("backend2");
}
```

#### PreparedStatementReuse
```cpp
TEST_F(PgRWSplitProtocolTest, PreparedStatementReuse) {
    // Parse on first use
    send_parse("stmt1", "SELECT * FROM test_read_write");
    send_bind("portal1", "stmt1");
    send_execute("portal1");

    // Remember which backend got the Parse
    auto first_backend = get_parse_backend();

    // Second execute should use same backend
    send_bind("portal2", "stmt1");
    send_execute("portal2");

    // Should reuse prepared statement on same backend
    expect_no_parse();  // Parse already sent
    expect_execute_on(first_backend);
}
```

#### MultipleExecuteSameParse
```cpp
TEST_F(PgRWSplitProtocolTest, MultipleExecuteSameParse) {
    // Parse once
    send_parse("stmt1", "SELECT $1::int");

    // Multiple binds/executes
    for (int i = 0; i < 5; i++) {
        send_bind("portal" + std::to_string(i), "stmt1");
        send_execute("portal" + std::to_string(i));
    }

    // Should route all to same backend where Parse was sent
    expect_single_backend_traffic();
}
```

#### PipelinePBEReordering
```cpp
TEST_F(PgRWSplitProtocolTest, PipelinePBEReordering) {
    // Client can send: P1, P2, B1, B2, E1, E2, S
    // MaxScale should handle correctly

    send_parse("stmt1", "SELECT 1");
    send_parse("stmt2", "SELECT 2");
    send_bind("portal1", "stmt1");
    send_bind("portal2", "stmt2");
    send_execute("portal1");
    send_execute("portal2");
    send_sync();

    // Verify responses in correct order
    expect_response_order({"1", "2", "ready"});
}
```

## 3. Load Tests

Located in `system-test/pg_rwsplit_load_test.cc`

```cpp
// Load and stress tests
class PgRWSplitLoadTest : public testing::Test {
protected:
    void run_concurrent_load(int num_threads, int queries_per_thread);
    void simulate_failover_during_load();
    void measure_routing_latency();
};
```

### Test Cases

#### ConcurrentReadWrite
```cpp
TEST_F(PgRWSplitLoadTest, ConcurrentReadWrite) {
    // Spawn multiple threads
    // - 80% reads, 20% writes
    // - Verify no errors
    // - Check load distribution via MaxScale stats

    auto stats_before = get_maxscale_stats();
    run_concurrent_load(100, 1000);
    auto stats_after = get_maxscale_stats();

    // Verify reads went to replicas, writes to primary
    EXPECT_GT(stats_after.replica_queries, stats_before.replica_queries);
    EXPECT_GT(stats_after.primary_queries, stats_before.primary_queries);
}
```

#### ConnectionPoolStress
```cpp
TEST_F(PgRWSplitLoadTest, ConnectionPoolStress) {
    // Rapid connect/disconnect
    // Verify no connection leaks
    // Check MaxScale connection pool stats
}
```

#### FailoverUnderLoad
```cpp
TEST_F(PgRWSplitLoadTest, FailoverUnderLoad) {
    // Start load
    std::thread load_thread([&]() { run_concurrent_load(50, 10000); });

    // Mid-test: stop primary
    sleep(5);
    stop_primary();

    // Verify:
    // - Some queries may fail during failover
    // - Eventually continues with new primary
    // - No hanging connections

    load_thread.join();
}
```

#### ExtendedQueryLoad
```cpp
TEST_F(PgRWSplitLoadTest, ExtendedQueryLoad) {
    // High volume of P/B/E/S messages
    // Test with prepared statement caching enabled
    // Verify no memory leaks
}
```

#### ReplicationLagHandling
```cpp
TEST_F(PgRWSplitLoadTest, ReplicationLagHandling) {
    // Induce replication lag
    // Verify MaxScale filters out lagging replicas
    // Measure query latency impact
}
```

## 4. Failover Tests

### MasterFailureDetection
- Stop primary abruptly
- Verify detection within configured timeout
- Verify read queries continue on replicas

### SlaveFailureDetection
- Stop replica during load
- Verify queries redistributed to remaining replicas
- No errors for read queries

### MasterRecovery
- Restart primary
- Verify monitor detects recovery
- Verify write queries resume on new primary

### TopologyChange
- Promote replica to primary
- Verify MaxScale updates routing
- Verify writes go to new primary
