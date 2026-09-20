# PGTestConnections 使用指南

## 概述

`PGTestConnections` 是一个用于 MaxScale PostgreSQL 读写分离测试的 C++ 框架，类似于 MariaDB 的 `TestConnections`。

## 环境变量配置

在使用测试框架前，需要设置以下环境变量：

```bash
# MaxScale 连接配置
export PG_MXS_HOST=127.0.0.1      # MaxScale 主机 (默认: 127.0.0.1)
export PG_MXS_PORT=4008           # MaxScale 端口 (默认: 4008)
export PG_MXS_USER=test           # MaxScale 用户 (默认: test)
export PG_MXS_PASSWORD=test       # MaxScale 密码 (默认: test)

# 后端 PostgreSQL 配置
export PG_MASTER_HOST=127.0.0.1   # 主库主机 (默认: 127.0.0.1)
export PG_MASTER_PORT=5432        # 主库端口 (默认: 5432)
export PG_SLAVE1_HOST=127.0.0.1   # 从库1主机
export PG_SLAVE1_PORT=5433        # 从库1端口 (默认: 5433)
export PG_SLAVE2_HOST=            # 从库2主机 (可选)
export PG_SLAVE2_PORT=5434        # 从库2端口
export PG_BACKEND_USER=test       # 后端用户 (默认: test)
export PG_BACKEND_PASSWORD=test   # 后端密码 (默认: test)

# REST API 配置
export PG_MXS_REST_USER=admin         # REST API 用户 (默认: admin)
export PG_MXS_REST_PASSWORD=mariadb   # REST API 密码 (默认: mariadb)
export PG_MXS_REST_PORT=8989          # REST API 端口 (默认: 8989)

# 测试模式
export PG_SMOKE=true              # 快速模式 (默认: true)
```

## 基本测试结构

```cpp
#include <maxtest/pg_testconnections.hh>

int main(int argc, char* argv[])
{
    // 初始化测试框架
    PGTestConnections test(argc, argv);
    test.initialize();
    test.reset_timeout();

    // 测试 1: 检查 MaxScale 是否可用
    test.tprintf("=== Test 1: Check MaxScale is alive ===");
    test.add_result(test.check_maxscale_alive() != 0, "MaxScale is not alive");
    if (test.failed()) {
        return test.global_result;
    }

    // 测试 2: 执行查询并验证结果
    test.connect_maxscale();
    auto result = test.query_maxscale("SELECT 1");
    test.expect(result != nullptr, "Query should succeed");
    if (result && result->next_row()) {
        int val = result->get_int(0);
        test.expect(val == 1, "Result should be 1, got %d", val);
    }
    test.disconnect_maxscale();

    // 返回测试结果 (0 = 通过, 非0 = 失败)
    return test.global_result;
}
```

## 核心类和方法

### PGTestConnections

#### 生命周期管理
- `PGTestConnections(int argc, char* argv[])` - 构造函数，自动读取环境变量
- `initialize()` - 手动初始化（如果使用默认构造函数）
- `~PGTestConnections()` - 析构函数，自动清理连接

#### 测试结果记录
- `add_result(bool result, const char* format, ...)` - 如果 result 为 true，记录失败
- `expect(bool result, const char* format, ...)` - 检查期望，失败时记录
- `add_failure(const char* format, ...)` - 直接记录失败
- `ok() const` - 检查测试是否通过
- `failed() const` - 检查测试是否失败
- `global_result` - 测试结果计数 (0 = 通过)

#### 连接管理
- `connect_maxscale(const std::string& db = "test")` - 连接 MaxScale
- `disconnect_maxscale()` - 断开 MaxScale 连接
- `connect_master(const std::string& db = "test")` - 连接主库
- `connect_slave(const std::string& db = "test")` - 连接从库
- `disconnect_all()` - 断开所有连接

#### 查询执行
- `query_maxscale(const std::string& sql)` - 通过 MaxScale 执行查询
- `cmd_maxscale(const std::string& sql)` - 通过 MaxScale 执行命令（无结果）
- `query_master(const std::string& sql)` - 在主库上执行查询
- `cmd_master(const std::string& sql)` - 在主库上执行命令
- `query_slave(const std::string& sql)` - 在从库上执行查询
- `cmd_slave(const std::string& sql)` - 在从库上执行命令

#### 路由验证
- `is_connected_to_master()` - 检查当前是否连接到主库
- `is_connected_to_slave()` - 检查当前是否连接到从库
- `get_backend_node_type()` - 获取后端节点类型 ("master"/"slave"/"unknown")

#### MaxScale API
- `get_servers()` - 通过 REST API 获取服务器状态
- `get_server_status(const std::string& name)` - 获取特定服务器状态
- `wait_for_monitor(int intervals = 1)` - 等待监控器轮询
- `maxctrl(const std::string& cmd)` - 执行 maxctrl 命令

#### 后端节点管理
- `pg_cluster->master()` - 获取主库节点
- `pg_cluster->slave(int idx = 0)` - 获取从库节点
- `block_node(int node)` - 阻断节点（模拟故障）
- `unblock_node(int node)` - 解除阻断
- `sync_slaves(int timeout_seconds = 30)` - 等待从库同步

#### 测试辅助
- `tprintf(const char* format, ...)` - 打印带时间戳的日志
- `log_printf(const char* format, ...)` - 输出到 MaxScale 日志
- `reset_timeout(uint32_t limit = 300)` - 重置超时计时器
- `check_maxscale_alive()` - 检查 MaxScale 是否可用

### PgCluster

管理 PostgreSQL 后端集群：

```cpp
// 获取节点
PgNode* master = test.pg_cluster->master();
PgNode* slave = test.pg_cluster->slave(0);
PgNode* node = test.pg_cluster->node(0);

// 连接/断开
bool ok = test.pg_cluster->connect("test");
test.pg_cluster->disconnect();

// 节点管理
bool blocked = test.pg_cluster->block_node(0);
bool unblocked = test.pg_cluster->unblock_node(0);
bool synced = test.pg_cluster->sync_slaves(10);
```

### QueryResult

查询结果处理：

```cpp
auto result = test.query_maxscale("SELECT id, name FROM t1");
if (result && result->next_row()) {
    int id = result->get_int(0);
    std::string name = result->get_string(1);
}
```

常用方法：
- `next_row()` - 移动到下一行
- `get_int(int column)` - 获取整数值
- `get_string(int column)` - 获取字符串值
- `get_row_count()` - 获取行数
- `get_col_count()` - 获取列数

## 典型测试场景

### 1. 验证读请求路由到从库

```cpp
test.connect_maxscale();
auto result = test.query_maxscale("SELECT pg_is_in_recovery()");
if (result && result->next_row()) {
    std::string is_recovery = result->get_string(0);
    test.expect(is_recovery == "t",
                "Read should be routed to slave");
}
test.disconnect_maxscale();
```

### 2. 验证写请求路由到主库

```cpp
test.connect_maxscale();
bool create_ok = test.cmd_maxscale("CREATE TABLE t1 (id INT)");
test.expect(create_ok, "CREATE should succeed on master");

bool insert_ok = test.cmd_maxscale("INSERT INTO t1 VALUES (1)");
test.expect(insert_ok, "INSERT should succeed on master");
test.disconnect_maxscale();
```

### 3. 验证复制同步

```cpp
// 在主库插入数据
test.connect_maxscale();
test.cmd_maxscale("INSERT INTO t1 VALUES (1)");
test.disconnect_maxscale();

// 等待同步
bool synced = test.sync_slaves(10);
test.expect(synced, "Slaves should sync within 10 seconds");

// 验证从库数据
test.connect_slave();
auto result = test.query_slave("SELECT * FROM t1");
test.expect(result && result->get_row_count() == 1,
            "Data should be replicated to slave");
test.disconnect_all();
```

### 4. 测试节点故障

```cpp
// 阻断主库
test.block_node(0);
test.wait_for_monitor(2);

// 验证故障转移后的行为
auto status = test.get_server_status("server1");
test.expect(status.count("Down") > 0, "Master should be down");

// 恢复主库
test.unblock_node(0);
test.wait_for_monitor(2);
```

### 5. 事务处理测试

```cpp
test.connect_maxscale();

// BEGIN 应该路由到主库
test.cmd_maxscale("BEGIN");

// 事务中的查询应该保持在同一后端
auto result = test.query_maxscale("SELECT pg_is_in_recovery()");
if (result && result->next_row()) {
    std::string is_recovery = result->get_string(0);
    test.expect(is_recovery == "f",
                "Transaction should be on master");
}

test.cmd_maxscale("COMMIT");
test.disconnect_maxscale();
```

## 编译测试

CMakeLists.txt 中注册测试：

```cmake
add_test_executable(pg_my_test.cc pg_my_test pg_rwsplit_basic LABELS POSTGRESQL)
```

编译命令：

```bash
cmake .build/ -DBUILD_TESTS=Y
make -j8 -C .build pg_my_test
```

运行测试：

```bash
# 设置环境变量
export PG_MXS_HOST=127.0.0.1
export PG_MXS_PORT=4008
export PG_MXS_USER=test
export PG_MXS_PASSWORD=test
export PG_MASTER_HOST=127.0.0.1
export PG_MASTER_PORT=5432
export PG_SLAVE1_HOST=127.0.0.1
export PG_SLAVE1_PORT=5433
export PG_BACKEND_USER=test
export PG_BACKEND_PASSWORD=test

# 运行测试
LD_LIBRARY_PATH=/workspaces/maxscale/.build/system-test/maxtest/src:$LD_LIBRARY_PATH \
  ./.build/system-test/pg_my_test
```

## 注意事项

1. **连接超时**：框架默认设置了 10 秒连接超时和 30 秒读写超时
2. **add_result 语义**：`add_result(result, msg)` 在 `result` 为 **true** 时记录失败
3. **资源清理**：析构函数会自动清理连接，但建议显式调用 `disconnect_all()`
4. **复制延迟**：`sync_slaves()` 使用 LSN 比较，可能需要根据实际环境调整超时时间
