# MaxScale MySQL 读写分离实现分析

## 1. 架构概览

MaxScale 的读写分离架构采用模块化设计，主要包含以下核心组件：

```
┌─────────────────────────────────────────────────────────────────────────────┐
│                              MaxScale 架构                                   │
├─────────────────────────────────────────────────────────────────────────────┤
│                                                                             │
│  ┌─────────────┐     ┌─────────────┐     ┌─────────────┐     ┌───────────┐ │
│  │   Client    │────▶│  Protocol   │────▶│   Router    │────▶│  Backend  │ │
│  │ (MySQL)     │◀────│ (MariaDB)   │◀────│(ReadWrite  │◀────│ (MySQL)   │ │
│  └─────────────┘     └─────────────┘     │   Split)    │     └───────────┘ │
│                                          └──────┬──────┘                   │
│                                                 │                          │
│                                          ┌──────▼──────┐                   │
│                                          │   Monitor   │                   │
│                                          │(mariadbmon) │                   │
│                                          └─────────────┘                   │
│                                                                             │
└─────────────────────────────────────────────────────────────────────────────┘
```

## 2. 核心模块分工

### 2.1 Protocol 模块 (`server/modules/protocol/MariaDB/`)

负责 MySQL/MariaDB 协议的处理，包括客户端连接和与后端服务器的通信。

**核心类：**
- **`MariaDBClientConnection`**: 处理客户端连接
  - 接收客户端 SQL 查询
  - 管理连接状态（握手、认证、就绪）
  - 将查询路由给 Router
  - 将后端响应返回给客户端

- **`MariaDBBackendConnection`**: 处理后端服务器连接
  - 与后端 MySQL 服务器建立连接
  - 发送查询到后端
  - 接收后端响应并传递给 Router

**关键文件：**
- `mariadb_client.cc`: 客户端协议实现
- `mariadb_backend.cc`: 后端协议实现

### 2.2 Router 模块 (`server/modules/routing/readwritesplit/`)

实现读写分离的核心逻辑，决定查询应该路由到主库还是从库。

**核心类：**
- **`RWSplit`**: 路由器实例（每个服务一个）
  - 管理路由器配置
  - 收集统计信息
  - 创建会话

- **`RWSplitSession`**: 每个客户端会话的路由器状态
  - 管理后端连接池
  - 执行查询路由决策
  - 跟踪事务状态

**关键文件：**
- `rwsplitsession.cc`: 会话管理和主路由入口
- `rwsplit_route_stmt.cc`: 查询路由逻辑
- `rwsplit_select_backends.cc`: 后端服务器选择

### 2.3 Monitor 模块 (`server/modules/monitor/mariadbmon/`)

监控后端服务器状态，提供主从拓扑信息。

**核心类：**
- **`MariaDBMonitor`**: 监控主从复制拓扑
  - 检测主库（Master）和从库（Slave）
  - 监控复制延迟
  - 执行故障转移
  - 设置服务器状态位（SERVER_MASTER/SERVER_SLAVE）

### 2.4 SQL 分类器 (`server/core/queryclassifier.cc`)

解析 SQL 查询，确定查询类型和路由目标。

**核心类：**
- **`QueryClassifier`**: 查询分类
  - 解析 SQL 类型（SELECT/INSERT/UPDATE/DELETE/DDL）
  - 判断事务状态
  - 确定路由目标（MASTER/SLAVE/ALL）

## 3. 核心数据结构分析

### 3.1 Session (`server/core/session.cc`)

**`MXS_SESSION`** 是客户端会话的基类，管理客户端连接的生命周期。

```cpp
class MXS_SESSION : public mxb::Worker::Callable {
    State       m_state;           // CREATED -> STARTED -> STOPPING
    uint64_t    m_id;              // 唯一会话ID
    std::string m_user;            // 连接用户
    std::string m_host;            // 客户端主机

public:
    ClientDCB*  client_dcb;        // 客户端连接描述符
    SERVICE*    service;           // 所属服务
    int         refcount;          // 引用计数
};
```

**职责：**
- 管理会话生命周期状态
- 维护客户端连接和后端连接列表
- 提供协议特定的会话数据存储（`ProtocolData`）
- 支持延迟路由和会话变量管理

### 3.2 Target (`server/core/target.cc`)

**`Target`** 是可路由目标的抽象基类，被 `SERVER` 和 `Service` 继承。

```cpp
class Target {
    // 服务器状态位
    static constexpr uint64_t SERVER_RUNNING = 1 << 0;
    static constexpr uint64_t SERVER_MAINT   = 1 << 1;
    static constexpr uint64_t SERVER_MASTER  = 1 << 3;
    static constexpr uint64_t SERVER_SLAVE   = 1 << 4;
    static constexpr uint64_t SERVER_DRAINING= 1 << 5;

    Stats       m_stats;           // 连接统计
    EMAverage   m_response_time;   // 响应时间跟踪
    RLagState   m_rlag_state;      // 复制延迟状态
};

class Endpoint : public Component {
public:
    virtual bool connect() = 0;
    virtual void close() = 0;
    virtual bool routeQuery(GWBUF&& buffer) = 0;
    virtual bool clientReply(GWBUF&& buffer, const ReplyRoute& down, const Reply& reply) = 0;
};
```

**职责：**
- 定义服务器状态位（Master/Slave/Running/Maintenance）
- 跟踪响应时间和复制延迟
- 提供路由端点接口（`Endpoint`）

### 3.3 Backend (`server/core/backend.cc`)

**`Backend`** 封装了到后端服务器的连接，管理连接状态和响应跟踪。

```cpp
class Backend {
    Endpoint*   m_backend;         // 下游端点
    Target*     m_target;          // 目标服务器
    backend_state m_state;         // CLOSED/IN_USE/FATAL_FAILURE

    // 响应跟踪队列
    small_vector<response_type> m_responses;

public:
    bool connect();                // 建立连接
    bool write(GWBUF&& buffer, response_type type);  // 发送查询
    void close(close_type type);   // 关闭连接
    void ack_write();              // 确认收到响应

    bool is_master() const;        // 是否主库
    bool is_slave() const;         // 是否从库
};
```

**职责：**
- 管理后端连接的生命周期
- 跟踪预期的响应（支持多查询管道）
- 提供主/从/中继服务器的快捷判断
- 统计 SELECT 查询性能

**响应类型：**
- `EXPECT_RESPONSE`: 响应将返回给客户端
- `IGNORE_RESPONSE`: 响应将被丢弃（如会话命令）
- `NO_RESPONSE`: 不期望响应

### 3.4 Server (`server/core/server.cc`)

**`SERVER`** 是 `Target` 的具体实现，代表一个后端数据库服务器。

```cpp
class SERVER : public mxs::Target {
    // 服务器配置
    char   m_address[256];         // 服务器地址
    int    m_port;                 // 端口（默认3306）
    char   m_monitor_user[128];    // 监控用户名
    char   m_monitor_password[128];// 监控密码

    // 连接池配置
    int    m_persistpoolmax;       // 持久连接池最大大小
    int    m_persistmaxtime;       // 连接在池中最长时间

    // 服务器状态
    VersionInfo m_version;         // 服务器版本信息
    uint64_t    m_status;          // 状态位
    int64_t     m_replication_lag; // 复制延迟（秒）
};
```

**职责：**
- 存储服务器连接信息（地址、端口、认证）
- 管理持久连接池
- 提供服务器版本和类型检测
- 监控磁盘空间和 SSL 配置

## 4. MySQL 协议处理流程

### 4.1 查询处理主流程

```
┌──────────────────────────────────────────────────────────────────────────────┐
│                         MySQL 查询处理流程                                    │
└──────────────────────────────────────────────────────────────────────────────┘

    Client              Protocol Layer              Router Layer              Backend
      │                       │                          │                      │
      │  ┌─────────────────┐  │                          │                      │
      │  │ 1. COM_QUERY    │  │                          │                      │
      ├──┤    (SQL)        ├──┤                          │                      │
      │  └─────────────────┘  │                          │                      │
      │                       │  ┌────────────────────┐  │                      │
      │                       │  │ 2. Parse & Classify│  │                      │
      │                       ├──┤    SQL Type        ├──┤                      │
      │                       │  └────────────────────┘  │                      │
      │                       │                          │  ┌────────────────┐  │
      │                       │                          │  │ 3. Determine   │  │
      │                       │◀─────────────────────────┤  │    Route Target│  │
      │                       │                          │  │    (MASTER/    │  │
      │                       │                          │  │     SLAVE/ALL) │  │
      │                       │                          │  └────────────────┘  │
      │                       │                          │                      │
      │                       │                          │  ┌────────────────┐  │
      │                       │                          │  │ 4. Select      │  │
      │                       │◀─────────────────────────┤  │    Backend     │  │
      │                       │                          │  │    (Master or  │  │
      │                       │                          │  │     Slave)     │  │
      │                       │                          │  └────────────────┘  │
      │                       │                          │                      │
      │                       │  ┌────────────────────┐  │                      │
      │                       │  │ 5. Send Query      │  │                      │
      │                       ├──┤    to Backend      ├────────────────────────▶│
      │                       │  └────────────────────┘  │                      │
      │                       │                          │                      │
      │                       │  ┌────────────────────┐  │                      │
      │                       │  │ 6. Receive         │  │                      │
      │                       │◀─┤    Response        │◀────────────────────────┤
      │                       │  └────────────────────┘  │                      │
      │                       │                          │                      │
      │  ┌─────────────────┐  │                          │                      │
      │  │ 7. Return       │  │                          │                      │
      │◀─┤    Result to    ├──┘                          │                      │
      │  │    Client       │                             │                      │
      │  └─────────────────┘                             │                      │
```

### 4.2 详细处理流程

#### 步骤 1: 接收客户端查询

```
MariaDBClientConnection::process_normal_packet()
    │
    ├── 如果是 COM_QUERY (SQL 查询)
    │   └── route_statement(buffer)
    │       └── 准备路由上下文
    │       └── m_downstream->routeQuery() → RWSplitSession::routeQuery()
    │
    └── 其他命令（COM_QUIT, COM_INIT_DB 等）
        └── 相应处理
```

#### 步骤 2: SQL 解析与分类

```
QueryClassifier::update_route_info(GWBUF& buffer)
    │
    ├── Parser::parse()  → 解析 SQL 语法
    │   └── 提取：查询类型、表名、函数等
    │
    ├── 确定查询类型掩码 (type_mask)
    │   ├── TYPE_READ       - SELECT 查询
    │   ├── TYPE_WRITE      - INSERT/UPDATE/DELETE/DDL
    │   ├── TYPE_MASTER_READ- 必须在主库执行的读（如 LAST_INSERT_ID）
    │   ├── TYPE_SESSION_WRITE - 会话修改（SET 语句）
    │   └── TYPE_BEGIN_TRX  - 事务开始
    │
    └── 调用 get_route_target() 确定路由目标
```

#### 步骤 3: 路由目标确定

```
get_route_target(type_mask, trx_tracker)
    │
    ├── 如果是 PREPARE_STMT / PREPARE_NAMED_STMT
    │   └── 返回 TARGET_ALL（所有服务器）
    │
    ├── 如果是 SET TRANSACTION（影响下一个事务）
    │   └── 返回 TARGET_MASTER
    │
    ├── 如果是 SESSION_WRITE / GSYSVAR_WRITE / AUTOCOMMIT 变更
    │   └── 返回 TARGET_ALL
    │
    ├── 如果是只读查询 AND 无活动事务
    │   └── 返回 TARGET_SLAVE
    │
    ├── 如果是只读事务
    │   └── 返回 TARGET_SLAVE
    │
    └── 其他情况（写操作、事务中）
        └── 返回 TARGET_MASTER
```

#### 步骤 4: 后端服务器选择

```
RWSplitSession::get_target(buffer, route_target)
    │
    ├── 如果事务已打开且有有效目标
    │   └── 继续使用当前事务目标
    │
    ├── 如果是 PREPARED STATEMENT 继续
    │   └── 获取 PS 对应的后端
    │
    ├── 如果有路由提示（hint）
    │   └── 按提示选择服务器
    │
    ├── 如果是 TARGET_SLAVE
    │   └── get_slave_backend(max_replication_lag)
    │       ├── 收集候选从库（状态=SLAVE/RELAY，延迟<max_rlag）
    │       ├── 按 slave_selection_criteria 排序
    │       │   ├── least_current_operations - 最少当前操作
    │       │   ├── least_behind_master      - 最小复制延迟
    │       │   ├── least_global_connections - 最少全局连接
    │       │   └── least_router_connections - 最少路由连接
    │       └── 返回最佳从库
    │
    └── 如果是 TARGET_MASTER
        └── get_master_backend()
            └── 返回当前主库（get_root_master()）
```

#### 步骤 5: 查询发送

```
route_single_stmt(buffer, plan)
    │
    ├── prepare_connection(target)  [如果需要]
    │   └── target->connect()
    │       └── 建立到后端的新连接
    │       └── 发送会话历史（SET 语句等）
    │
    ├── target->write(buffer, response_type)
    │   └── Endpoint::routeQuery()
    │       └── MariaDBBackendConnection::routeQuery()
    │           └── 发送 MySQL 协议包到后端
    │
    └── 更新统计信息
```

#### 步骤 6: 响应处理

```
MariaDBBackendConnection::ready_for_reading()
    │
    ├── normal_read()
    │   └── 读取后端响应数据
    │
    ├── track_response()
    │   └── 解析 OK/ERROR/ResultSet
    │
    └── m_upstream->clientReply()
        └── RWSplitSession::clientReply()
            ├── Backend::ack_write()  [确认收到响应]
            ├── 处理事务状态变更
            └── 转发响应到上层
                └── MariaDBClientConnection::clientReply()
                    └── 发送给客户端
```

## 5. SQL 类型路由规则

### 5.1 查询类型与路由目标映射

| SQL 类型 | 示例 | 路由目标 | 说明 |
|---------|------|---------|------|
| SELECT (纯读) | `SELECT * FROM t` | SLAVE | 路由到从库 |
| SELECT (用户变量) | `SELECT @var` | ALL/master | 取决于 `use_sql_variables_in` |
| SELECT (函数) | `SELECT LAST_INSERT_ID()` | MASTER | 必须在主库执行 |
| INSERT/UPDATE/DELETE | `INSERT INTO t VALUES...` | MASTER | 写操作路由到主库 |
| DDL | `CREATE TABLE...` / `DROP...` | MASTER | 数据定义语句 |
| BEGIN/START TRANSACTION | `BEGIN` | MASTER | 事务开始 |
| COMMIT/ROLLBACK | `COMMIT` | 当前事务后端 | 路由到事务所在后端 |
| SET (会话变量) | `SET @var = 1` | ALL | 发送到所有服务器 |
| SET (系统变量) | `SET autocommit=0` | ALL | 影响所有连接 |
| USE db | `USE test` | ALL | 数据库切换 |
| PREPARE | `PREPARE stmt FROM...` | ALL |  prepared statement |
| EXECUTE | `EXECUTE stmt` | 原PREPARE后端 | 在相同后端执行 |

### 5.2 事务状态对路由的影响

```
┌─────────────────────────────────────────────────────────────────┐
│                    事务状态流转图                                │
└─────────────────────────────────────────────────────────────────┘

  无事务 (autocommit=1)
       │
       ├── 只读查询 ──────▶ SLAVE
       │
       ├── 写操作/DDL ────▶ MASTER
       │
       └── BEGIN/START TRANSACTION
               │
               ▼
        事务活动中 (autocommit=0 或 BEGIN)
               │
               ├── 所有查询 ──────▶ 事务所在后端（通常是 MASTER）
               │
               ├── COMMIT/ROLLBACK
               │       │
               ▼       ▼
            回到无事务状态
```

### 5.3 特殊处理规则

#### 会话命令（Session Commands）

以下命令会被路由到 **ALL** 服务器，以保持会话状态一致：

- `SET @user_var = value` - 用户变量设置
- `SET SESSION ...` - 会话级系统变量
- `SET AUTOCOMMIT=0/1` - 自动提交设置
- `SET TRANSACTION ISOLATION LEVEL` - 事务隔离级别
- `PREPARE/DEALLOCATE PREPARE` - 预编译语句

#### 必须在主库执行的查询

以下查询类型强制路由到 **MASTER**：

- `SELECT LAST_INSERT_ID()` - 最后插入ID
- `SELECT FOUND_ROWS()` - 匹配行数
- `SELECT ROW_COUNT()` - 影响行数
- 涉及临时表的查询
- 在事务中的查询（一旦事务在主库开始）

## 6. 核心数据结构交互关系

### 6.1 对象关系图

```
┌─────────────────────────────────────────────────────────────────────────────┐
│                          读写分离数据流关系                                  │
└─────────────────────────────────────────────────────────────────────────────┘

  MXS_SESSION (1 per client)
  │
  ├── client_dcb ──────▶ MariaDBClientConnection
  │                         │
  │                         └── protocol_data (MariaDBSessionData)
  │                              ├── trx_tracker (事务状态)
  │                              └── current_db (当前数据库)
  │
  ├── service ─────────▶ Service
  │                         │
  │                         └── router_instance (RWSplit)
  │
  └── backend_connections() ──▶ vector<BackendConnection*>
                                  │
                                  └── MariaDBBackendConnection
                                       │
                                       ├── m_server ──▶ SERVER (Target)
                                       │                    │
                                       │                    ├── status (MASTER/SLAVE/RUNNING)
                                       │                    ├── replication_lag
                                       │                    └── stats (连接统计)
                                       │
                                       └── m_state (HANDSHAKING/ROUTING/FAILED)


  RWSplitSession (每个 MXS_SESSION 有一个)
  │
  ├── m_backends ──────▶ vector<RWBackend>
  │                         │
  │                         ├── Backend (封装基类)
  │                         │     │
  │                         │     ├── m_backend (Endpoint)
  │                         │     │     └── routeQuery() / clientReply()
  │                         │     │
  │                         │     └── m_target (SERVER*)
  │                         │           └── is_master() / is_slave()
  │                         │
  │                         └── RWBackend 特有方法
  │                               ├── is_slave()
  │                               ├── is_master()
  │                               └── can_connect()
  │
  ├── m_qc ────────────▶ QueryClassifier
  │                         │
  │                         ├── Parser (SQL 解析器)
  │                         │
  │                         └── get_route_target()
  │
  └── m_current_master ──▶ RWBackend* (指向当前主库)


  数据流向：
  ┌────────────────────────────────────────────────────────────────────┐
  │                                                                    │
  │   SQL Query                                                        │
  │      │                                                             │
  │      ▼                                                             │
  │   QueryClassifier::update_route_info()                             │
  │      │                                                             │
  │      ├──▶ Parser::parse() ────▶ 解析 SQL 类型                      │
  │      │                                                             │
  │      └──▶ get_route_target() ──▶ 确定路由目标 (MASTER/SLAVE/ALL)   │
  │                     │                                              │
  │                     ▼                                              │
  │            RWSplitSession::get_target()                            │
  │                     │                                              │
  │      ┌──────────────┼──────────────┐                               │
  │      ▼              ▼              ▼                               │
  │   TARGET_MASTER  TARGET_SLAVE   TARGET_ALL                         │
  │      │              │              │                               │
n  │      ▼              ▼              ▼                               │
  │   get_master_    get_slave_    发送到所有                          │
  │   backend()      backend()     已连接后端                          │
  │      │              │                                              │
  │      ▼              ▼                                              │
  │   SERVER*       SERVER*                                            │
  │   (status=      (status=                                           │
  │    MASTER)       SLAVE)                                            │
  │      │              │                                              │
  │      └──────────────┴──▶ Backend::write()                          │
  │                             │                                      │
  │                             ▼                                      │
  │                        Endpoint::routeQuery()                      │
  │                             │                                      │
  │                             ▼                                      │
  │                        MySQL Server                                │
  │                                                                    │
  └────────────────────────────────────────────────────────────────────┘
```

### 6.2 关键交互流程

#### 查询路由完整流程

```
1. 接收阶段
   MariaDBClientConnection::process_normal_packet()
   └── route_statement(buffer)
       └── m_downstream->routeQuery() ────────┐
                                              │
2. 路由决策阶段                               │
   RWSplitSession::routeQuery()               │
   └── route_query(buffer)                    │
       ├── m_qc.update_route_info(buffer)     │
       │   └── 解析 SQL 类型                   │
       │                                      │
       ├── resolve_route(buffer, route_info)  │
       │   └── 确定 route_target              │
       │                                      │
       └── get_target(buffer, route_target)   │
           ├── 检查事务状态                   │
           ├── 检查 hint                      │
           └── 选择后端 (Master/Slave)        │
                                              │
3. 发送阶段                                   │
   route_single_stmt(buffer, plan) ◀─────────┘
   ├── prepare_connection(target)
   │   └── target->connect()
   │       └── 建立物理连接
   │
   └── target->write(buffer, expect_response)
       └── Endpoint::routeQuery()
           └── MariaDBBackendConnection::routeQuery()
               └── 发送 MySQL 数据包

4. 响应阶段
   MariaDBBackendConnection::ready_for_reading()
   └── normal_read()
       └── m_upstream->clientReply()
           └── RWSplitSession::clientReply()
               ├── Backend::ack_write()
               └── 转发到客户端
```

## 7. 关键流程总结

### 7.1 连接建立流程

```
Client connects
    │
    ▼
Listener accepts connection
    │
    ▼
MariaDBClientConnection created
    │
    ▼
MySQL Handshake + Authentication
    │
    ▼
MXS_SESSION created and started
    │
    ▼
RWSplitSession created
    │
    ├── open_connections()
    │   ├── 连接 Master（如果需要）
    │   └── 连接部分 Slave（根据 slave_connections 配置）
    │
    └── Session ready for queries
```

### 7.2 查询路由决策树

```
                    Query Received
                          │
                          ▼
              ┌─────────────────────┐
              │  Parse SQL & Classify │
              └──────────┬──────────┘
                         │
         ┌───────────────┼───────────────┐
         ▼               ▼               ▼
    TYPE_WRITE    TYPE_READ         TYPE_SESSION
    (INSERT/      (SELECT)          (SET/etc)
     UPDATE/
     DDL)
         │               │               │
         ▼               ▼               ▼
   ┌─────────┐    ┌─────────────┐   ┌─────────┐
   │ MASTER  │    │ In Transaction?│   │  ALL   │
   └─────────┘    └──────┬──────┘   └─────────┘
                         │
              ┌──────────┴──────────┐
              ▼                     ▼
            Yes                    No
              │                     │
              ▼                     ▼
       ┌────────────┐         ┌──────────┐
       │ Transaction │         │  SLAVE   │
       │  Backend    │         │(if slave │
       │ (usually    │         │ available)
       │  MASTER)    │         └──────────┘
       └────────────┘
```

### 7.3 后端选择策略

```
get_slave_backend()
    │
    ├── 1. 收集候选服务器
    │   └── 条件：
    │       - status & SERVER_SLAVE (或 SERVER_RELAY)
    │       - status & SERVER_RUNNING
    │       - replication_lag < max_replication_lag
    │       - 不是 maintenance/draining 状态
    │
    ├── 2. 按 slave_selection_criteria 排序
    │   ├── least_current_operations: 最少当前操作数
    │   ├── least_behind_master:      最小复制延迟
    │   ├── least_global_connections: 最少全局连接数
    │   └── least_router_connections: 最少路由层连接数
    │
    └── 3. 返回最佳从库
```

## 8. 文件索引

### 8.1 核心框架文件

| 文件路径 | 说明 |
|---------|------|
| `server/core/session.cc` | 会话管理实现 |
| `include/maxscale/session.hh` | 会话接口定义 |
| `server/core/target.cc` | 路由目标实现 |
| `include/maxscale/target.hh` | Target/Endpoint 接口 |
| `server/core/backend.cc` | 后端连接封装 |
| `include/maxscale/backend.hh` | Backend 类定义 |
| `server/core/server.cc` | 服务器定义实现 |
| `include/maxscale/server.hh` | SERVER 类接口 |
| `server/core/queryclassifier.cc` | 查询分类实现 |
| `include/maxscale/queryclassifier.hh` | QueryClassifier 接口 |

### 8.2 读写分离路由文件

| 文件路径 | 说明 |
|---------|------|
| `server/modules/routing/readwritesplit/readwritesplit.hh/cc` | 主路由类 |
| `server/modules/routing/readwritesplit/rwsplitsession.hh/cc` | 会话路由实现 |
| `server/modules/routing/readwritesplit/rwsplit_route_stmt.cc` | 查询路由逻辑 |
| `server/modules/routing/readwritesplit/rwsplit_select_backends.cc` | 后端选择逻辑 |
| `server/modules/routing/readwritesplit/rwsplit_internal.hh` | 内部定义 |

### 8.3 MySQL 协议文件

| 文件路径 | 说明 |
|---------|------|
| `server/modules/protocol/MariaDB/mariadb_client.cc` | 客户端协议 |
| `server/modules/protocol/MariaDB/mariadb_backend.cc` | 后端协议 |
| `server/modules/protocol/MariaDB/mariadb_common.cc` | 公共函数 |
| `include/maxscale/protocol/mariadb/client_connection.hh` | 客户端接口 |
| `include/maxscale/protocol/mariadb/backend_connection.hh` | 后端接口 |

### 8.4 监控器文件

| 文件路径 | 说明 |
|---------|------|
| `server/modules/monitor/mariadbmon/mariadbmon.cc` | MariaDB 监控器 |
| `server/modules/monitor/mariadbmon/mariadbserver.cc` | 服务器状态管理 |
| `server/modules/monitor/mariadbmon/cluster_discovery.cc` | 拓扑发现 |

### 8.5 SQL 解析器文件

| 文件路径 | 说明 |
|---------|------|
| `server/modules/parser_plugin/pp_sqlite/pp_sqlite.cc` | SQLite 解析器 |
| `include/maxscale/parser.hh` | 解析器接口 |
| `include/maxscale/parser_opcode.hh` | SQL 操作码定义 |

## 9. MySQL 协议参考

### 9.1 Command Phase 协议

MaxScale 的读写分离处理基于 MySQL Command Phase 协议。Command Phase 是客户端在连接建立后发送命令包的阶段。

**基本包结构：**

```
+-------------+----------------+--------------------------------+
| length (3)  | sequence-id(1) | payload (variable)             |
+-------------+----------------+--------------------------------+
```

- **length**: 有效载荷长度（字节），小端序，最大 16MB
- **sequence-id**: 包序列号，从 0 开始，每包递增
- **payload**: 命令特定数据，首字节为命令类型

**参考文档**：[MySQL Command Phase](https://dev.mysql.com/doc/dev/mysql-server/9.5.0/page_protocol_command_phase.html)

### 9.2 命令类型 (enum_server_command)

MySQL 协议定义了多种命令类型，MaxScale 读写分离主要处理以下命令：

| Hex | 命令 | 描述 | 路由处理 |
|-----|------|------|---------|
| `0x01` | `COM_QUIT` | 关闭连接 | 发送到所有连接的后端 |
| `0x03` | `COM_QUERY` | 执行 SQL 查询 | 根据 SQL 类型路由到 Master/Slave |
| `0x14` | `COM_CHANGE_USER` | 切换用户 | 发送到所有后端 |
| `0x16` | `COM_STMT_PREPARE` | 预处理语句 | 发送到所有后端 |
| `0x17` | `COM_STMT_EXECUTE` | 执行预处理语句 | 路由到 PREPARE 所在后端 |
| `0x19` | `COM_STMT_CLOSE` | 关闭预处理语句 | 发送到所有后端 |

**参考文档**：
- [MySQL Command Phase](https://dev.mysql.com/doc/dev/mysql-server/9.5.0/page_protocol_command_phase.html)
- [MySQL Basic Packets](https://dev.mysql.com/doc/dev/mysql-server/9.5.0/page_protocol_basic_packets.html)

### 9.3 COM_QUERY 协议

COM_QUERY 是文本协议中最常用的命令，用于执行 SQL 语句。

**包格式：**
```
+----------+------------------+----------------------------------+
| 1 byte   | 0x03 (command)   | SQL query string (null-terminated)|
+----------+------------------+----------------------------------+
```

**服务器响应类型：**

| 响应类型 | 首字节 | 说明 |
|---------|-------|------|
| OK Packet | `0x00` | 命令成功（影响行数、最后插入 ID） |
| Error Packet | `0xFF` | 命令失败（错误码、SQL 状态、消息） |
| EOF Packet | `0xFE` | 结果集结束（新版本已废弃） |
| Result Set | Variable | 列数 + 元数据 + 行数据 |

**结果集格式：**
```
Column Count (Length-Encoded Integer)
Column Definition (× column_count)
EOF Packet (if not CLIENT_DEPRECATE_EOF)
Row Data (× row_count)
EOF/OK Packet (end of resultset)
```

**参考文档**：[MySQL COM_QUERY](https://dev.mysql.com/doc/dev/mysql-server/9.5.0/page_protocol_com_query.html)

### 9.4 Prepared Statement 协议

预处理语句使用二进制协议，减少 SQL 解析开销并支持参数绑定。

**流程：**
```
Client                                    Server
   |                                          |
   |---- COM_STMT_PREPARE (SQL string) ------>|
   |<---- COM_STMT_PREPARE_OK (stmt_id) ------|
   |       [parameter defs] [column defs]     |
   |                                          |
   |---- COM_STMT_EXECUTE (stmt_id, params) -->|
   |<---- Binary Resultset -------------------|
```

**COM_STMT_PREPARE 格式：**
```
+----------+------------------+----------------------------------+
| 1 byte   | 0x16 (command)   | query string (with ? placeholders)|
+----------+------------------+----------------------------------+
```

**COM_STMT_PREPARE_OK 响应：**
```
+-----------+--------------+-------------+-------------+-----------+
| status(1) | stmt_id(4)   | num_cols(2) | num_params(2)| reserved |
| 0x00      | statement_id | columns     | parameters  | 0x00     |
+-----------+--------------+-------------+-------------+-----------+
```

**MaxScale 处理要点：**
- `COM_STMT_PREPARE` 发送到所有后端服务器
- 需要维护客户端 stmt_id 到各后端 stmt_id 的映射
- `COM_STMT_EXECUTE` 必须路由到执行 PREPARE 的同一后端

**参考文档**：[MySQL Prepared Statements](https://dev.mysql.com/doc/dev/mysql-server/9.5.0/page_protocol_com_stmt_prepare.html)

### 9.5 大包处理

当有效载荷 ≥ 16MB (2²⁴-1 bytes) 时，需要分包传输：

```
Payload: 16,777,215 bytes (0xffffff)
+------------+--------+-----------------------------------+
| ff ff ff   | 00     | 16,777,215 bytes of payload       |  <-- 第一个包
+------------+--------+-----------------------------------+
| ff ff ff   | 01     | 16,777,215 bytes of payload       |  <-- 第二个包
+------------+--------+-----------------------------------+
| remaining  | 02     | remaining bytes (< 16MB)          |  <-- 最后一个包
+------------+--------+-----------------------------------+
```

MaxScale 需要处理多包情况，确保完整 SQL 语句被正确解析和路由。

**参考文档**：[MySQL Basic Packets](https://dev.mysql.com/doc/dev/mysql-server/9.5.0/page_protocol_basic_packets.html)

## 10. 参考资料

### MaxScale 文档
- [ReadWriteSplit 文档](../Documentation/Routers/ReadWriteSplit.md)
- [配置指南](../Documentation/Getting-Started/Configuration-Guide.md)
- MaxScale 源码：`server/modules/routing/readwritesplit/`

### MySQL 协议文档
- [MySQL Command Phase](https://dev.mysql.com/doc/dev/mysql-server/9.5.0/page_protocol_command_phase.html) - MySQL 命令阶段协议
- [MySQL Basic Packets](https://dev.mysql.com/doc/dev/mysql-server/9.5.0/page_protocol_basic_packets.html) - 基本包格式
- [MySQL COM_QUERY](https://dev.mysql.com/doc/dev/mysql-server/9.5.0/page_protocol_com_query.html) - SQL 查询命令
- [MySQL Prepared Statements](https://dev.mysql.com/doc/dev/mysql-server/9.5.0/page_protocol_com_stmt_prepare.html) - 预处理语句协议
