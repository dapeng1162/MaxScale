# MaxScale 监控器模块分析

## 1. 监控器概述

监控器（Monitor）是 MaxScale 中负责监控后端数据库服务器状态的模块。它周期性地检查服务器健康状态、复制延迟、主从拓扑等信息，并将这些信息提供给路由器进行决策。

## 2. 监控器架构

```
┌─────────────────────────────────────────────────────────────────────┐
│                         监控器架构                                   │
├─────────────────────────────────────────────────────────────────────┤
│                                                                     │
│  ┌─────────────┐                                                    │
│  │   Monitor   │  (独立线程)                                         │
│  │   Thread    │                                                    │
│  └──────┬──────┘                                                    │
│         │                                                           │
│         ▼                                                           │
│  ┌─────────────────────────────────────────────────────────────┐   │
│  │                      监控循环                                │   │
│  │  ┌─────────┐    ┌─────────┐    ┌─────────┐    ┌─────────┐   │   │
│  │  │ Server1 │    │ Server2 │    │ Server3 │    │   ...   │   │   │
│  │  │ (Master)│    │ (Slave) │    │ (Slave) │    │         │   │   │
│  │  └────┬────┘    └────┬────┘    └────┬────┘    └────┬────┘   │   │
│  │       │              │              │              │        │   │
│  │       └──────────────┴──────────────┴──────────────┘        │   │
│  │                      │                                       │   │
│  │                      ▼                                       │   │
│  │              ┌─────────────┐                                 │   │
│  │              │  更新状态   │                                 │   │
│  │              │  - 主从检测 │                                 │   │
│  │              │  - 延迟监控 │                                 │   │
│  │              │  - 故障检测 │                                 │   │
│  │              └─────────────┘                                 │   │
│  └─────────────────────────────────────────────────────────────┘   │
│         │                                                           │
│         ▼                                                           │
│  ┌─────────────┐                                                    │
│  │  通知路由器  │                                                    │
│  └─────────────┘                                                    │
│                                                                     │
└─────────────────────────────────────────────────────────────────────┘
```

## 3. 监控器类型

### 3.1 支持的监控器

| 监控器 | 模块名 | 用途 |
|--------|--------|------|
| **MariaDB Monitor** | mariadbmon | 传统主从复制集群 |
| **Galera Monitor** | galeramon | Galera Cluster |
| **PostgreSQL Monitor** | postgresqlmon | PostgreSQL 流复制 |
| **ColumnStore Monitor** | csmon | MariaDB ColumnStore |

### 3.2 代码位置

```
server/modules/monitor/
├── mariadbmon/             # MariaDB 监控器
├── galeramon/              # Galera 监控器
├── postgresqlmon/          # PostgreSQL 监控器
├── csmon/                  # ColumnStore 监控器
└── clustrixmon/            # Clustrix 监控器
```

## 4. 核心接口

### 4.1 Monitor 接口

```cpp
// include/maxscale/monitor.hh
class Monitor {
public:
    // 启动监控
    virtual void start() = 0;
    
    // 停止监控
    virtual void stop() = 0;
    
    // 获取诊断信息
    virtual json_t* diagnostics() const = 0;
    
    // 获取配置
    virtual mxs::config::Configuration& getConfiguration() = 0;
};
```

### 4.2 服务器状态位

```cpp
// include/maxscale/server.hh
class Target {
public:
    static constexpr uint64_t SERVER_RUNNING  = 1 << 0;   // 运行中
    static constexpr uint64_t SERVER_MAINT    = 1 << 1;   // 维护模式
    static constexpr uint64_t SERVER_MASTER   = 1 << 3;   // 主库
    static constexpr uint64_t SERVER_SLAVE    = 1 << 4;   // 从库
    static constexpr uint64_t SERVER_DRAINING = 1 << 5;   // 正在排空
    static constexpr uint64_t SERVER_DRAINED  = 1 << 6;   // 已排空
    static constexpr uint64_t SERVER_AUTH_ERROR = 1 << 7; // 认证错误
};
```

## 5. MariaDB Monitor 详解

### 5.1 核心功能

```
┌─────────────────────────────────────────────────────────────────────┐
│                    MariaDB Monitor 功能                             │
├─────────────────────────────────────────────────────────────────────┤
│                                                                     │
│  1. 连接检测 (Connectivity Check)                                    │
│     ├── 尝试连接服务器                                               │
│     └── 更新 RUNNING 状态                                           │
│                                                                     │
│  2. 主从检测 (Replication Detection)                                 │
│     ├── SHOW SLAVE STATUS                                           │
│     ├── SHOW MASTER STATUS                                          │
│     └── 确定 MASTER/SLAVE 状态                                       │
│                                                                     │
│  3. 复制延迟监控 (Replication Lag)                                   │
│     ├── Seconds_Behind_Master                                       │
│     └── 存储延迟信息                                                 │
│                                                                     │
│  4. 故障转移 (Failover)                                              │
│     ├── 主库故障检测                                                 │
│     ├── 选举新主库                                                   │
│     └── 提升从库为主库                                               │
│                                                                     │
│  5. 主库回切 (Switchover)                                            │
│     └── 手动切换主库                                                 │
│                                                                     │
└─────────────────────────────────────────────────────────────────────┘
```

### 5.2 配置示例

```ini
[MariaDB-Monitor]
type=monitor
module=mariadbmon
servers=server1,server2,server3
user=monitor_user
password=monitor_password

# 监控间隔
monitor_interval=2000ms

# 故障转移配置
auto_failover=true
auto_rejoin=true

# 复制延迟限制
failover_delay=10s
```

### 5.3 关键参数

| 参数 | 说明 | 默认值 |
|------|------|--------|
| `monitor_interval` | 监控间隔 | 2000ms |
| `auto_failover` | 自动故障转移 | false |
| `auto_rejoin` | 自动重新加入 | false |
| `failover_timeout` | 故障转移超时 | 10s |
| `switchover_timeout` | 主库切换超时 | 10s |
| `replication_user` | 复制用户 | 空 |
| `replication_password` | 复制密码 | 空 |

## 6. Galera Monitor 详解

### 6.1 Galera 状态

```
┌─────────────────────────────────────────────────────────────────────┐
│                    Galera 集群状态                                   │
├─────────────────────────────────────────────────────────────────────┤
│                                                                     │
│  wsrep_local_state 值：                                             │
│  ├── 1 (Joined)        - 已加入集群                                 │
│  ├── 2 (Donor/Desync)  - 正在提供 SST                               │
│  ├── 3 (Joined)        - 与集群同步                                 │
│  ├── 4 (Synced)        - 完全同步                                   │
│  └── 5 (Donor)         - 捐赠者状态                                 │
│                                                                     │
│  wsrep_cluster_status：                                             │
│  ├── Primary           - 主组件                                     │
│  └── Non-primary       - 非主组件（脑裂）                            │
│                                                                     │
└─────────────────────────────────────────────────────────────────────┘
```

### 6.2 配置示例

```ini
[Galera-Monitor]
type=monitor
module=galeramon
servers=galera1,galera2,galera3
user=monitor_user
password=monitor_password

# 使用一个节点作为写主库
disable_master_failback=true
```

## 7. 监控流程详解

### 7.1 监控循环流程

```
┌─────────────────────────────────────────────────────────────────────┐
│                      监控循环流程图                                  │
└─────────────────────────────────────────────────────────────────────┘

开始
  │
  ▼
┌─────────────────┐
│ 等待 monitor_   │
│ interval        │
└────────┬────────┘
         │
         ▼
┌─────────────────┐     ┌─────────────────┐
│ 遍历所有服务器   │────▶│ 连接服务器      │
└────────┬────────┘     └────────┬────────┘
         │                       │
         │              ┌────────┴────────┐
         │              ▼                 ▼
         │       ┌──────────┐      ┌──────────┐
         │       │ 连接成功  │      │ 连接失败  │
         │       └────┬─────┘      └────┬─────┘
         │            │                 │
         │            ▼                 ▼
         │    ┌─────────────┐    ┌─────────────┐
         │    │ 执行监控查询 │    │ 标记离线    │
         │    │ - SHOW STATUS│    │ RUNNING=0   │
         │    │ - SHOW SLAVE │    │             │
         │    │   STATUS     │    │             │
         │    └──────┬──────┘    └─────────────┘
         │           │
         │           ▼
         │    ┌─────────────┐
         │    │ 分析结果    │
         │    │ - 主从状态  │
         │    │ - 复制延迟  │
         │    │ - 集群拓扑  │
         │    └──────┬──────┘
         │           │
         └───────────┤
                     │
                     ▼
            ┌─────────────┐
            │ 更新服务器   │
            │ 状态位       │
            └──────┬──────┘
                   │
                   ▼
            ┌─────────────┐
            │ 检查故障     │
            │ 转移条件     │
            └──────┬──────┘
                   │
          ┌────────┴────────┐
          ▼                 ▼
    ┌──────────┐      ┌──────────┐
    │需要故障  │      │正常      │
    │转移      │      │          │
    └────┬─────┘      └────┬─────┘
         │                 │
         ▼                 │
    ┌──────────┐           │
    │执行故障  │           │
    │转移      │           │
    └────┬─────┘           │
         └─────────────────┘
                   │
                   ▼
            ┌─────────────┐
            │ 通知路由器   │
            │ 状态变更     │
            └──────┬──────┘
                   │
                   ▼
                  结束
```

### 7.2 状态更新机制

```cpp
// 伪代码
void Monitor::update_server_status(SERVER* server, Status status) {
    uint64_t old_status = server->status();
    
    // 更新状态
    server->set_status(status);
    
    // 检查状态变化
    if (old_status != status) {
        // 通知所有使用该服务器的 router
        for (auto* service : server->services()) {
            service->notify_server_status_change(server);
        }
        
        // 记录日志
        MXS_NOTICE("Server %s status changed: %s -> %s",
                   server->name(),
                   status_to_string(old_status),
                   status_to_string(status));
    }
}
```

## 8. 故障转移流程

### 8.1 自动故障转移

```
┌─────────────────────────────────────────────────────────────────────┐
│                      故障转移流程                                    │
└─────────────────────────────────────────────────────────────────────┘

1. 故障检测
   ┌─────────────┐
   │ 主库无响应   │
   │ (多次尝试)   │
   └──────┬──────┘
          │
          ▼
   ┌─────────────┐
   │ 确认主库    │
   │ 不可用      │
   └──────┬──────┘

2. 从库评估
          │
          ▼
   ┌──────────────────────────────────────────┐
   │ 收集所有可用的从库                          │
   │ 条件：                                     │
   │ - 状态为 SLAVE                             │
   │ - RUNNING = true                           │
   │ - 不是 maintenance 状态                    │
   │ - 复制延迟 < max_replication_lag          │
   └──────────────────┬───────────────────────┘
                      │
                      ▼
   ┌──────────────────────────────────────────┐
   │ 选择最佳从库作为新主库                      │
   │ 优先级：                                   │
   │ 1. 复制延迟最小                            │
   │ 2. 日志位置最新                            │
   │ 3. 权重配置                                │
   └──────────────────┬───────────────────────┘

3. 提升操作
                      │
          ┌───────────┴───────────┐
          │                       │
          ▼                       ▼
   ┌─────────────┐         ┌─────────────┐
   │ 停止复制     │         │ 其他从库    │
   │ STOP SLAVE  │         │ 指向新主库  │
   └──────┬──────┘         └─────────────┘
          │
          ▼
   ┌─────────────┐
   │ RESET SLAVE │
   └──────┬──────┘
          │
          ▼
   ┌─────────────┐
   │ SET GLOBAL  │
   │ read_only=0 │
   └──────┬──────┘
          │
          ▼
   ┌─────────────┐
   │ 更新状态    │
   │ MASTER      │
   └─────────────┘

4. 更新路由器
   ┌─────────────┐
   │ 通知路由器  │
   │ 主库变更    │
   └──────┬──────┘
          │
          ▼
   ┌─────────────┐
   │ 新会话路由  │
   │ 到新主库    │
   └──────┬──────┘
          │
          ▼
   ┌─────────────┐
   │ 现有会话    │
   │ 按需重连    │
   └─────────────┘
```

## 9. 监控器与路由器交互

### 9.1 状态通知机制

```
┌─────────────┐     状态更新      ┌─────────────┐
│  Monitor    │ ───────────────▶ │   Router    │
│             │                  │  (Service)  │
└─────────────┘                  └──────┬──────┘
                                        │
                                        │ 路由决策
                                        │
                                        ▼
                               ┌─────────────────┐
                               │  根据状态选择   │
                               │  - 主库：写操作 │
                               │  - 从库：读操作 │
                               └─────────────────┘
```

### 9.2 复制延迟使用

```cpp
// readwritesplit 使用复制延迟
RWBackend* RWSplitSession::get_slave_backend() {
    // 收集候选从库
    std::vector<RWBackend*> candidates;
    for (auto& backend : m_backends) {
        if (backend.is_slave() && backend.is_running()) {
            // 检查复制延迟
            if (backend.target()->replication_lag() < max_replication_lag) {
                candidates.push_back(&backend);
            }
        }
    }
    
    // 按选择策略排序
    sort_by_criteria(candidates, slave_selection_criteria);
    
    return candidates.empty() ? nullptr : candidates[0];
}
```

## 10. 文件索引

| 文件路径 | 说明 |
|---------|------|
| `include/maxscale/monitor.hh` | 监控器接口定义 |
| `server/core/monitor.cc` | 监控器框架实现 |
| `server/modules/monitor/mariadbmon/mariadbmon.cc` | MariaDB 监控器 |
| `server/modules/monitor/mariadbmon/mariadbserver.cc` | 服务器状态管理 |
| `server/modules/monitor/mariadbmon/cluster_discovery.cc` | 拓扑发现 |
| `server/modules/monitor/galeramon/galeramon.cc` | Galera 监控器 |
| `Documentation/Monitors/MariaDB-Monitor.md` | MariaDB 监控器文档 |
| `Documentation/Monitors/Galera-Monitor.md` | Galera 监控器文档 |
