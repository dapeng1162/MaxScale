# MaxScale 核心框架分析

## 1. 架构概览

MaxScale 采用模块化、插件化的架构设计，基于 **Chain of Responsibility（责任链）** 模式处理客户端请求。核心框架由事件驱动引擎、多线程工作池、以及一系列可插拔的模块组成。

```
┌─────────────────────────────────────────────────────────────────────────────────────┐
│                            MaxScale 核心架构                                         │
├─────────────────────────────────────────────────────────────────────────────────────┤
│                                                                                     │
│  ┌─────────────┐    ┌─────────────┐    ┌─────────────────────────────────────────┐ │
│  │   Listener  │    │   Listener  │    │              ...                        │ │
│  │   (Port)    │    │   (Socket)  │    │                                         │ │
│  └──────┬──────┘    └──────┬──────┘    └─────────────────────────────────────────┘ │
│         │                  │                                                        │
│         └──────────────────┬──────────────────────────────────────────────────────┘ │
│                            ▼                                                        │
│                   ┌─────────────────┐                                               │
│                   │  MainWorker     │                                               │
│                   │  (主线程/事件分发)│                                               │
│                   └────────┬────────┘                                               │
│                            │                                                        │
│         ┌──────────────────┼──────────────────┐                                    │
│         ▼                  ▼                  ▼                                    │
│  ┌─────────────┐    ┌─────────────┐    ┌─────────────┐                            │
│  │RoutingWorker│    │RoutingWorker│    │RoutingWorker│      ...                   │
│  │   (线程1)   │    │   (线程2)   │    │   (线程N)   │                            │
│  └──────┬──────┘    └──────┬──────┘    └──────┬──────┘                            │
│         │                  │                  │                                    │
│         └──────────────────┼──────────────────┘                                    │
│                            ▼                                                        │
│  ┌─────────────────────────────────────────────────────────────────────────────┐   │
│  │                         请求处理链 (Chain of Responsibility)                 │   │
│  │                                                                              │   │
│  │   Client ──▶ Protocol ──▶ Filter1 ──▶ Filter2 ──▶ ... ──▶ Router ──▶ Backend │   │
│  │      ▲         │            │         │              │         │             │   │
│  │      │         │            │         │              │         │             │   │
│  │      └─────────┴────────────┴─────────┴──────────────┴─────────┘             │   │
│  │                                (响应返回路径)                                 │   │
│  └─────────────────────────────────────────────────────────────────────────────┘   │
│                                                                                     │
│  ┌─────────────────────────────────────────────────────────────────────────────┐   │
│  │                         支撑模块                                              │   │
│  │                                                                              │   │
│  │   ┌──────────┐  ┌──────────┐  ┌──────────┐  ┌──────────┐  ┌──────────┐      │   │
│  │   │ Monitor  │  │  Config  │  │  Server  │  │ Session  │  │   DCB    │      │   │
│  │   │ (监控器)  │  │ (配置管理)│  │ (服务器)  │  │ (会话)   │  │(连接描述符)│      │   │
│  │   └──────────┘  └──────────┘  └──────────┘  └──────────┘  └──────────┘      │   │
│  └─────────────────────────────────────────────────────────────────────────────┘   │
│                                                                                     │
└─────────────────────────────────────────────────────────────────────────────────────┘
```

## 2. 代码组织结构

### 2.1 目录结构

```
maxscale/
├── server/core/                    # 核心框架实现
│   ├── gateway.cc                  # 程序入口，初始化流程
│   ├── routingworker.cc            # 路由工作线程
│   ├── mainworker.cc               # 主工作线程
│   ├── dcb.cc                      # 连接描述符管理
│   ├── session.cc                  # 会话管理
│   ├── service.cc                  # 服务管理
│   ├── target.cc                   # 路由目标抽象
│   ├── backend.cc                  # 后端连接封装
│   ├── server.cc                   # 服务器定义
│   ├── listener.cc                 # 监听器管理
│   ├── filter.cc                   # 过滤器框架
│   ├── router.cc                   # 路由器框架
│   ├── monitor.cc                  # 监控器框架
│   ├── config*.cc                  # 配置管理
│   └── ...
│
├── server/modules/                 # 插件模块
│   ├── protocol/                   # 协议模块
│   │   └── MariaDB/                # MySQL/MariaDB协议
│   ├── routing/                    # 路由模块
│   │   ├── readwritesplit/         # 读写分离
│   │   ├── readconnroute/          # 连接路由
│   │   └── ...
│   ├── filter/                     # 过滤器模块
│   │   ├── cache/                  # 查询缓存
│   │   ├── masking/                # 数据脱敏
│   │   └── ...
│   ├── monitor/                    # 监控器模块
│   │   ├── mariadbmon/             # MariaDB监控
│   │   └── ...
│   └── parser_plugin/              # SQL解析器
│       └── pp_sqlite/              # SQLite解析器
│
├── include/maxscale/               # 公共头文件
│   ├── routing.hh                  # 路由接口
│   ├── filter.hh                   # 过滤器接口
│   ├── router.hh                   # 路由器接口
│   ├── protocol2.hh                # 协议接口
│   ├── session.hh                  # 会话接口
│   ├── target.hh                   # 目标接口
│   ├── backend.hh                  # 后端接口
│   ├── server.hh                   # 服务器接口
│   ├── dcb.hh                      # DCB接口
│   └── ...
│
└── Documentation/                  # 文档
    └── Getting-Started/
        └── Configuration-Guide.md  # 配置指南
```

## 3. 核心抽象与设计模式

### 3.1 Chain of Responsibility（责任链模式）

MaxScale 的请求处理采用 **责任链模式**，请求沿着一条处理链传递，每个环节（过滤器/路由器）决定是否处理或继续传递。

```
┌───────────────────────────────────────────────────────────────────────────────┐
│                        请求处理责任链                                          │
├───────────────────────────────────────────────────────────────────────────────┤
│                                                                               │
│   下行路径 (Downstream: Client → Backend)                                     │
│                                                                               │
│   ┌────────────┐    ┌────────────┐    ┌────────────┐    ┌────────────┐       │
│   │  Protocol  │───▶│  Filter 1  │───▶│  Filter 2  │───▶│   Router   │       │
│   │Connection  │    │  Session   │    │  Session   │    │  Session   │       │
│   └────────────┘    └────────────┘    └────────────┘    └─────┬──────┘       │
│                                                               │               │
│                                                               ▼               │
│   ┌─────────────────────────────────────────────────────────────────────┐    │
│   │                     Backend Connection Pool                          │    │
│   │   ┌──────────┐  ┌──────────┐  ┌──────────┐                        │    │
│   │   │Backend 1 │  │Backend 2 │  │Backend N │  ...                   │    │
│   │   └──────────┘  └──────────┘  └──────────┘                        │    │
│   └─────────────────────────────────────────────────────────────────────┘    │
│                                                                               │
│   上行路径 (Upstream: Backend → Client)                                       │
│                                                                               │
│   ┌────────────┐    ┌────────────┐    ┌────────────┐    ┌────────────┐       │
│   │  Protocol  │◀───│  Filter 1  │◀───│  Filter 2  │◀───│   Router   │       │
│   │Connection  │    │  Session   │    │  Session   │    │  Session   │       │
│   └────────────┘    └────────────┘    └────────────┘    └────────────┘       │
│                                                                               │
└───────────────────────────────────────────────────────────────────────────────┘
```

**核心接口：`mxs::Routable`**

```cpp
namespace maxscale {
class Routable : public std::enable_shared_from_this<Routable> {
public:
    // 下行：转发请求到后端
    virtual bool routeQuery(GWBUF&& packet) = 0;

    // 上行：返回响应给客户端
    virtual bool clientReply(GWBUF&& packet, const mxs::ReplyRoute& down,
                             const mxs::Reply& reply) = 0;
protected:
    mxs::Endpoint* m_endpoint = nullptr;  // 所属端点
};
}
```

所有处理节点（FilterSession、RouterSession）都继承自 `Routable`，通过 `routeQuery` 和 `clientReply` 形成双向链式调用。

### 3.2 Component 模式

MaxScale 使用 Component 模式将模块组织成层次结构：

```
Component (接口)
    │
    ├── ProtocolConnection
    │       ├── ClientConnection (客户端连接)
    │       └── BackendConnection (后端连接)
    │
    ├── Endpoint (路由端点)
    │       ├── ServiceEndpoint (服务端点)
    │       └── FilterEndpoint (过滤器端点)
    │
    └── Routable (可路由对象)
            ├── FilterSession (过滤器会话)
            └── RouterSession (路由器会话)
```

### 3.3 对象关系图

```
┌─────────────────────────────────────────────────────────────────────────────────┐
│                           MaxScale 核心对象关系                                  │
├─────────────────────────────────────────────────────────────────────────────────┤
│                                                                                 │
│   全局唯一对象                                                                   │
│   ┌─────────────┐    ┌─────────────┐    ┌─────────────┐                        │
│   │  MainWorker │    │RoutingWorker│    │  Config     │                        │
│   │   (单例)    │    │  (线程池)   │    │ (配置中心)   │                        │
│   └─────────────┘    └─────────────┘    └─────────────┘                        │
│                                                                                 │
│   每个 Service 一个                                                              │
│   ┌─────────────────────────────────────────────────────────────────┐          │
│   │                          Service                                │          │
│   │  ┌─────────────┐    ┌─────────────┐    ┌─────────────────────┐ │          │
│   │  │   Router    │    │  Filters    │    │     Listeners       │ │          │
│   │  │  Instance   │    │   (链式)    │    │ (Port/Socket监听)   │ │          │
│   │  └─────────────┘    └─────────────┘    └─────────────────────┘ │          │
│   └─────────────────────────────────────────────────────────────────┘          │
│                                                                                 │
│   每个 Client Connection 一个                                                    │
│   ┌─────────────────────────────────────────────────────────────────┐          │
│   │                        MXS_SESSION                              │          │
│   │  ┌─────────────┐    ┌─────────────┐    ┌─────────────────────┐ │          │
│   │  │  ClientDCB  │    │RouterSession│    │ FilterSessions      │ │          │
│   │  │(客户端连接) │    │(路由状态)   │    │ (过滤器会话链)       │ │          │
│   │  └─────────────┘    └─────────────┘    └─────────────────────┘ │          │
│   └─────────────────────────────────────────────────────────────────┘          │
│                                                                                 │
│   每个 Backend Connection 一个                                                   │
│   ┌─────────────────────────────────────────────────────────────────┐          │
│   │                         Backend                                 │          │
│   │  ┌─────────────┐    ┌─────────────┐    ┌─────────────────────┐ │          │
│   │  │  BackendDCB │    │   Target    │    │  Response Tracking  │ │          │
│   │  │(后端连接)   │    │(SERVER引用) │    │  (响应追踪队列)      │ │          │
│   │  └─────────────┘    └─────────────┘    └─────────────────────┘ │          │
│   └─────────────────────────────────────────────────────────────────┘          │
│                                                                                 │
│   每个 Server 一个                                                               │
│   ┌─────────────────────────────────────────────────────────────────┐          │
│   │                         SERVER                                  │          │
│   │  ┌─────────────┐    ┌─────────────┐    ┌─────────────────────┐ │          │
│   │  │  Connection │    │   Status    │    │   Connection Pool   │ │          │
│   │  │   Config    │    │(Master/Slave)│    │  (持久连接池)        │ │          │
│   │  └─────────────┘    └─────────────┘    └─────────────────────┘ │          │
│   └─────────────────────────────────────────────────────────────────┘          │
│                                                                                 │
└─────────────────────────────────────────────────────────────────────────────────┘
```

## 4. 核心模块详细分析

### 4.1 DCB (Descriptor Control Block)

DCB 是 MaxScale 网络层的核心抽象，封装了 socket 文件描述符和连接状态。

```cpp
class DCB : public mxb::Pollable {
public:
    enum class Role { CLIENT, BACKEND };           // 角色：客户端或后端
    enum class State { CREATED, POLLING, DISCONNECTED, NOPOLLING };
    enum class SSLState { HANDSHAKE_UNKNOWN, HANDSHAKE_REQUIRED, ESTABLISHED, HANDSHAKE_FAILED };

protected:
    mxb::Worker*    m_owner;        // 所属工作线程
    uint64_t        m_uid;          // 唯一标识
    int             m_fd;           // 文件描述符
    sockaddr_storage m_ip;          // 对端地址
    Role            m_role;         // 角色
    State           m_state;        // 状态
    SSLState        m_ssl_state;    // SSL状态

    MXS_SESSION*    m_session;      // 所属会话
    Handler*        m_handler;      // 事件处理器

    GWBUF           m_readq;        // 读取队列
    GWBUF           m_writeq;       // 写入队列
};
```

**职责**：
- 管理 socket 连接的生命周期
- 处理非阻塞 I/O（epoll 事件驱动）
- 支持 SSL/TLS 加密
- 提供读写缓冲区管理
- 处理流量控制（高水位/低水位标记）

### 4.2 Session (会话管理)

会话代表一个客户端连接的生命周期。

```cpp
class MXS_SESSION : public mxb::Worker::Callable {
public:
    enum class State { CREATED, STARTED, STOPPING, FAILED, FREE };

protected:
    State           m_state;                    // 会话状态
    uint64_t        m_id;                       // 会话ID
    std::string     m_user;                     // 连接用户
    std::string     m_host;                     // 客户端主机

    ClientDCB*      client_dcb;                 // 客户端DCB
    SERVICE*        service;                    // 所属服务

    std::vector<BackendConnection*> m_backends; // 后端连接列表

    std::unique_ptr<ProtocolData> m_protocol_data;  // 协议特定数据
};
```

**职责**：
- 维护客户端连接的完整生命周期
- 管理所有相关的后端连接
- 存储协议特定的会话数据（如事务状态、当前数据库）
- 支持延迟路由和会话变量管理
- 引用计数管理，确保资源安全释放

### 4.3 Service (服务)

Service 是 MaxScale 的核心配置单元，将多个后端服务器抽象为一个虚拟数据库。

```cpp
class Service : public mxs::Target {
public:
    // 配置参数
    std::string     m_router_name;          // 路由器名称
    mxs::Router*    m_router_instance;      // 路由器实例

    std::vector<SERVER*> m_servers;         // 服务器列表
    std::vector<mxs::FilterDef*> m_filters; // 过滤器链

    // 连接管理
    int             m_max_connections;      // 最大连接数
    std::chrono::seconds m_wait_timeout;    // 空闲超时
    std::chrono::seconds m_connection_keepalive;  // 连接保活
};
```

**职责**：
- 定义服务的路由策略（使用哪个 Router）
- 管理后端服务器列表
- 维护过滤器链
- 处理用户认证和权限
- 管理连接池和会话复用

### 4.4 Target (路由目标)

Target 是所有可路由目标的抽象基类（被 SERVER 和 Service 继承）。

```cpp
class Target {
public:
    // 服务器状态位
    static constexpr uint64_t SERVER_RUNNING  = 1 << 0;
    static constexpr uint64_t SERVER_MAINT    = 1 << 1;
    static constexpr uint64_t SERVER_MASTER   = 1 << 3;
    static constexpr uint64_t SERVER_SLAVE    = 1 << 4;
    static constexpr uint64_t SERVER_DRAINING = 1 << 5;
    static constexpr uint64_t SERVER_DRAINED  = 1 << 6;

    // 端点接口
    class Endpoint : public Component {
    public:
        virtual bool routeQuery(GWBUF&& buffer) = 0;
        virtual bool clientReply(GWBUF&& buffer, const ReplyRoute& down,
                                  const Reply& reply) = 0;
        virtual bool connect() = 0;
        virtual void close() = 0;
    };

protected:
    Stats       m_stats;            // 连接统计
    EMAverage   m_response_time;    // 响应时间跟踪
    RLagState   m_rlag_state;       // 复制延迟状态
};
```

**职责**：
- 定义服务器状态位（Master/Slave/Running/Maintenance 等）
- 提供统一的路由端点接口（Endpoint）
- 跟踪响应时间和复制延迟
- 维护连接统计信息

### 4.5 Backend (后端连接封装)

Backend 封装了到后端服务器的连接，管理连接状态和响应跟踪。

```cpp
class Backend {
public:
    enum class State { CLOSED, IN_USE, FATAL_FAILURE };
    enum class response_type { EXPECT_RESPONSE, IGNORE_RESPONSE, NO_RESPONSE };

protected:
    Endpoint*       m_backend;      // 下游端点
    Target*         m_target;       // 目标服务器
    State           m_state;        // 连接状态

    // 响应跟踪队列（支持多查询管道）
    small_vector<response_type> m_responses;

public:
    bool connect();                          // 建立连接
    bool write(GWBUF&& buffer, response_type type);  // 发送查询
    void close(close_type type);             // 关闭连接
    void ack_write();                        // 确认收到响应
};
```

**职责**：
- 管理后端连接的生命周期
- 跟踪预期的响应（支持多查询管道）
- 提供主/从/中继服务器的快捷判断
- 统计 SELECT 查询性能

### 4.6 RoutingWorker (路由工作线程)

RoutingWorker 是 MaxScale 的核心工作线程，基于 epoll 事件驱动处理网络 I/O。

```cpp
class RoutingWorker : public mxb::WatchedWorker {
public:
    // 线程管理
    static bool init(mxb::WatchdogNotifier* pNotifier);
    static void finish();
    static bool adjust_threads(int nCount);
    static RoutingWorker* get_current();  // 获取当前线程的实例

    // 任务调度
    void execute(std::function<void()>&& func, mxb::Worker::execute_mode_t mode);
    bool call(std::function<void()>&& func, mxs::RoutingWorker::schedule_t schedule);

    // DCB 管理
    void add_dcb(DCB* dcb);
    void remove_dcb(DCB* dcb);
    void close_all_backend_conns();

    // 连接池
    void evict_dcb(BackendDCB* dcb);
    void pool_dcb(BackendDCB* dcb);
    BackendDCB* get_pooled_dcb(SERVER* server);

protected:
    int                     m_index;        // 线程索引
    std::string             m_name;         // 线程名称
    State                   m_state;        // 线程状态

    std::vector<DCB*>       m_dcbs;         // 管理的DCB列表
    std::map<SERVER*, std::vector<BackendDCB*>> m_conn_pool;  // 连接池

    AverageN                m_average_load; // 平均负载
};
```

**职责**：
- 基于 epoll 处理网络 I/O 事件
- 管理属于该线程的所有 DCB
- 维护后端连接池（persistent connections）
- 执行延迟任务和定时器
- 支持动态线程调整

### 4.7 MainWorker (主工作线程)

MainWorker 是特殊的 RoutingWorker，负责监听端口和管理全局任务。

```cpp
class MainWorker : public RoutingWorker {
public:
    static bool init();
    static void finish();
    static MainWorker* get();           // 获取主线程实例
    static bool is_current();           // 检查是否在主线程

    // 定时任务
    void start_rebalancing();           // 启动负载均衡
    void start_session_shutdown();      // 启动会话关闭
    void start_listen_to_new_workers(); // 监听新工作线程

private:
    std::unique_ptr<WorkerLoad> m_load; // 负载信息
};
```

**职责**：
- 管理所有 Listener（监听端口）
- 处理管理命令和配置变更
- 协调线程间的负载均衡
- 执行全局定时任务（连接池清理、统计等）

## 5. 请求处理流程

### 5.1 连接建立流程

```
┌─────────────────────────────────────────────────────────────────────────────────┐
│                          连接建立流程                                            │
└─────────────────────────────────────────────────────────────────────────────────┘

1. 监听阶段 (MainWorker)
   ┌─────────────────┐
   │   Listener      │
   │  (epoll_wait)   │
   └────────┬────────┘
            │ 客户端连接请求
            ▼
   ┌─────────────────┐
   │  accept()       │
   └────────┬────────┘
            │
            ▼
   ┌─────────────────┐
   │  选择RoutingWorker │  (轮询选择负载最低的线程)
   └────────┬────────┘
            │
            ▼
2. 连接初始化 (被选中的 RoutingWorker)
   ┌─────────────────┐
   │ 创建 ClientDCB  │
   └────────┬────────┘
            │
            ▼
   ┌─────────────────┐
   │ MySQL Handshake │
   │  (协议层处理)    │
   └────────┬────────┘
            │
            ▼
   ┌─────────────────┐
   │   Authentication │
   └────────┬────────┘
            │
            ▼
   ┌─────────────────┐
   │ 创建 MXS_SESSION │
   └────────┬────────┘
            │
            ▼
   ┌─────────────────┐
   │ 创建 RouterSession│
   └────────┬────────┘
            │
            ▼
   ┌─────────────────┐
   │ 创建 Filter链   │
   └────────┬────────┘
            │
            ▼
   ┌─────────────────┐
   │ 连接就绪，等待查询│
   └─────────────────┘
```

### 5.2 查询处理流程

```
┌─────────────────────────────────────────────────────────────────────────────────┐
│                          查询处理流程                                            │
└─────────────────────────────────────────────────────────────────────────────────┘

1. 接收阶段
   Client
     │ 发送 COM_QUERY (SQL)
     ▼
   ┌─────────────────┐
   │  ClientDCB      │
   │ (epoll事件触发) │
   └────────┬────────┘
            │ read()
            ▼
   ┌─────────────────┐
   │ ProtocolModule  │
   │ (解析MySQL协议) │
   └────────┬────────┘
            │ 提取 SQL
            ▼
2. 路由链处理
   ┌─────────────────┐
   │  routeQuery()   │
   └────────┬────────┘
            │
            ▼
   ┌─────────────────┐     ┌─────────────────┐     ┌─────────────────┐
   │  Filter 1       │────▶│  Filter 2       │────▶│  ...            │
   │ (预处理/日志/   │     │ (缓存/脱敏等)   │     │                 │
   │  重写等)        │     │                 │     │                 │
   └────────┬────────┘     └────────┬────────┘     └────────┬────────┘
            │                       │                       │
            ▼                       ▼                       ▼
   ┌─────────────────┐
   │  Router Session │
   │                 │
   │  ┌───────────┐  │
   │  │Query      │  │
   │  │Classifier │  │  (SQL解析和分类)
   │  └─────┬─────┘  │
   │        │        │
   │  ┌─────▼─────┐  │
   │  │ 路由决策   │  │  (选择TARGET_MASTER/SLAVE/ALL)
   │  └─────┬─────┘  │
   │        │        │
   │  ┌─────▼─────┐  │
   │  │ 选择后端   │  │  (get_target/get_slave_backend/get_master_backend)
   │  └─────┬─────┘  │
   └────────┼────────┘
            │
            ▼
3. 后端发送
   ┌─────────────────┐
   │  BackendDCB     │
   │  (连接到具体    │
   │   MySQL服务器)  │
   └────────┬────────┘
            │ write()
            ▼
   ┌─────────────────┐
   │   MySQL Server  │
   └─────────────────┘

4. 响应处理 (逆向流程)
   MySQL Server
     │ 返回结果
     ▼
   ┌─────────────────┐
   │  BackendDCB     │
   │ (epoll事件触发) │
   └────────┬────────┘
            │ read()
            ▼
   ┌─────────────────┐
   │ clientReply()   │  (沿责任链返回)
   └────────┬────────┘
            │
            ▼
   ┌─────────────────┐
   │  Router Session │
   │  (处理事务状态等)│
   └────────┬────────┘
            │
            ▼
   ┌─────────────────┐     ┌─────────────────┐     ┌─────────────────┐
   │  ...            │────▶│  Filter 2       │────▶│  Filter 1       │
   └────────┬────────┘     └────────┬────────┘     └────────┬────────┘
            │                       │                       │
            ▼                       ▼                       ▼
   ┌─────────────────┐
   │  ProtocolModule │
   │  (打包MySQL协议)│
   └────────┬────────┘
            │
            ▼
   ┌─────────────────┐
   │  ClientDCB      │
   └────────┬────────┘
            │ write()
            ▼
   ┌─────────────────┐
   │     Client      │
   └─────────────────┘
```

## 6. 关键接口定义

### 6.1 路由能力 (Routing Capability)

```cpp
enum mxs_routing_capability_t {
    RCAP_TYPE_STMT_INPUT           = 1 << 0,   // 语句级输入
    RCAP_TYPE_TRANSACTION_TRACKING = 1 << 1,   // 事务状态跟踪
    RCAP_TYPE_PACKET_OUTPUT        = 1 << 2,   // 数据包输出
    RCAP_TYPE_REQUEST_TRACKING     = 1 << 3,   // 请求跟踪
    RCAP_TYPE_STMT_OUTPUT          = 1 << 4,   // 语句级输出
    RCAP_TYPE_RESULTSET_OUTPUT     = 1 << 5,   // 结果集输出
    RCAP_TYPE_SESSION_STATE_TRACKING = 1 << 6, // 会话状态跟踪
    RCAP_TYPE_QUERY_CLASSIFICATION = 1 << 7,   // 查询分类
    RCAP_TYPE_SESCMD_HISTORY       = 1 << 8,   // 会话命令历史
    RCAP_TYPE_OLD_PROTOCOL         = 1 << 9,   // 旧协议兼容
    RCAP_TYPE_MULTI_STMT_SQL       = 1 << 10,  // 多语句SQL
};
```

### 6.2 过滤器接口

```cpp
struct Filter {
    virtual std::shared_ptr<mxs::FilterSession> newSession(MXS_SESSION* session,
                                                           SERVICE* service) = 0;
    virtual json_t* diagnostics() const = 0;
    virtual uint64_t getCapabilities() const = 0;
    virtual mxs::config::Configuration& getConfiguration() = 0;
};

class FilterSession : public mxs::Routable {
public:
    void setDownstream(mxs::Routable* down);
    void setUpstream(mxs::Routable* up);
    bool routeQuery(GWBUF&& packet) override;
    bool clientReply(GWBUF&& packet, const mxs::ReplyRoute& down,
                     const mxs::Reply& reply) override;
protected:
    MXS_SESSION*    m_pSession;
    SERVICE*        m_pService;
    Parser*         m_pParser;
    mxs::Routable*  m_down;     // 下游组件
    mxs::Routable*  m_up;       // 上游组件
};
```

### 6.3 路由器接口

```cpp
struct Router {
    virtual std::shared_ptr<RouterSession> newSession(MXS_SESSION* session,
                                                       SERVICE* service) = 0;
    virtual json_t* diagnostics() const = 0;
    virtual uint64_t getCapabilities() const = 0;
    virtual mxs::config::Configuration& getConfiguration() = 0;
};

class RouterSession : public mxs::Routable {
public:
    bool routeQuery(GWBUF&& packet) override = 0;
    bool clientReply(GWBUF&& packet, const mxs::ReplyRoute& down,
                     const mxs::Reply& reply) override = 0;
    virtual bool handleError(mxs::ErrorType type, GWBUF&& error,
                             mxs::Endpoint* down, const mxs::Reply& reply);
};
```

## 7. 配置体系

### 7.1 配置对象关系

```
┌─────────────────────────────────────────────────────────────────────────────┐
│                          MaxScale 配置体系                                   │
├─────────────────────────────────────────────────────────────────────────────┤
│                                                                             │
│  [maxscale] 全局配置                                                         │
│  ├── threads                      # 工作线程数                               │
│  ├── logdir                       # 日志目录                                 │
│  ├── datadir                      # 数据目录                                 │
│  └── ...                                                                     │
│                                                                             │
│  [Server] 服务器定义                                                         │
│  ├── address                      # 服务器地址                               │
│  ├── port                         # 端口                                     │
│  └── ...                                                                     │
│                                                                             │
│  [Monitor] 监控器                                                            │
│  ├── module                       # 监控模块(mariadbmon等)                   │
│  ├── servers                      # 监控的服务器列表                          │
│  └── ...                                                                     │
│                                                                             │
│  [Service] 服务定义                                                          │
│  ├── router                       # 路由器(readwritesplit等)                 │
│  ├── servers                      # 后端服务器                               │
│  ├── filters                      # 过滤器链                                 │
│  └── ...                                                                     │
│                                                                             │
│  [Listener] 监听器                                                           │
│  ├── service                      # 关联的服务                               │
│  ├── protocol                     # 协议(mariadb)                            │
│  ├── port                         # 监听端口                                 │
│  └── ...                                                                     │
│                                                                             │
│  [Filter] 过滤器                                                             │
│  ├── module                       # 过滤器模块(cache等)                      │
│  └── ... (模块特定配置)                                                      │
│                                                                             │
└─────────────────────────────────────────────────────────────────────────────┘
```

### 7.2 配置类层次

```cpp
namespace mxs::config {
    class Specification;     // 配置规格定义
    class Configuration;     // 配置实例
    class Param;             // 参数基类

    // 参数类型
    class ParamBool;
    class ParamInt;
    class ParamString;
    class ParamStringList;
    class ParamEnum;
    class ParamModule;
    class ParamPath;
    class ParamSeconds;
    class ParamCount;
    // ...
}
```

## 8. 文件索引

### 8.1 核心框架文件

| 文件路径 | 说明 |
|---------|------|
| `server/core/gateway.cc` | 程序入口和初始化流程 |
| `server/core/routingworker.cc` | 路由工作线程实现 |
| `server/core/mainworker.cc` | 主工作线程实现 |
| `server/core/dcb.cc` | DCB (Descriptor Control Block) 实现 |
| `server/core/session.cc` | 会话管理实现 |
| `server/core/service.cc` | 服务管理实现 |
| `server/core/target.cc` | 路由目标抽象实现 |
| `server/core/backend.cc` | 后端连接封装实现 |
| `server/core/server.cc` | 服务器定义实现 |
| `server/core/listener.cc` | 监听器管理实现 |
| `server/core/filter.cc` | 过滤器框架实现 |
| `server/core/router.cc` | 路由器框架实现 |
| `server/core/monitor.cc` | 监控器框架实现 |
| `server/core/config*.cc` | 配置管理实现 |
| `server/core/queryclassifier.cc` | 查询分类实现 |

### 8.2 核心头文件

| 文件路径 | 说明 |
|---------|------|
| `include/maxscale/routing.hh` | 路由接口定义 |
| `include/maxscale/filter.hh` | 过滤器接口定义 |
| `include/maxscale/router.hh` | 路由器接口定义 |
| `include/maxscale/protocol2.hh` | 协议接口定义 |
| `include/maxscale/session.hh` | 会话接口定义 |
| `include/maxscale/target.hh` | Target/Endpoint 接口定义 |
| `include/maxscale/backend.hh` | 后端接口定义 |
| `include/maxscale/server.hh` | 服务器接口定义 |
| `include/maxscale/dcb.hh` | DCB 接口定义 |
| `include/maxscale/dcbhandler.hh` | DCB 事件处理器接口 |

### 8.3 文档

| 文件路径 | 说明 |
|---------|------|
| `Documentation/Getting-Started/Configuration-Guide.md` | 配置指南 |

## 9. 总结

MaxScale 的核心框架设计具有以下特点：

1. **责任链模式 (Chain of Responsibility)**：请求通过 Filter → Router → Backend 的链式结构处理，各环节可以灵活插拔

2. **事件驱动架构**：基于 epoll 的高性能网络 I/O，配合多线程工作池实现高并发

3. **模块化设计**：Protocol、Filter、Router、Monitor 等模块通过统一接口交互，支持热插拔

4. **分层抽象**：
   - 网络层：DCB 封装 socket 连接
   - 会话层：Session 管理连接生命周期
   - 路由层：Target/Endpoint 抽象路由目标
   - 协议层：ProtocolModule 处理具体协议

5. **状态管理**：
   - 会话状态（Session State）
   - 事务状态（Transaction State）
   - 服务器状态（Server Status）
   - 连接状态（Backend State）

6. **连接池**：RoutingWorker 维护每个线程的持久连接池，减少连接建立开销

这种设计使得 MaxScale 能够灵活地支持不同的数据库协议、路由策略和过滤逻辑，同时保持高性能和可扩展性。
