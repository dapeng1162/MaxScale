# MaxScale 核心框架分析

本文结合 `server/core/`、`include/maxscale/`、PostgreSQL 协议实现以及当前 `pgreadwritesplit` 路由代码，对 MaxScale 核心框架做一个更贴近现实现的梳理。重点回答三件事：谁负责什么、对象如何装配、请求和响应到底沿什么链路流转。

本文特别参考了当前代码与 gdb 调用链。和很多“协议 -> router -> backend”的高层图不同，真实链路里还有几个很关键的桥接对象：`SessionRoutable`、`ServiceEndpoint`、`ServerEndpoint` 以及响应侧的 `ReplyRoute`。

## 1. 总体分层

从当前代码看，MaxScale 核心框架更准确地可以看成六层：

1. **进程入口与生命周期控制**：`gateway.cc` 负责启动、初始化、信号和退出清理。
2. **线程调度与事件分发层**：`MainWorker` 负责全局协调，`RoutingWorker` 负责 worker 线程上的事件循环与连接处理。
3. **目标与组件模型层**：`Target`、`Endpoint`、`Component`、`Routable` 定义“谁是逻辑目标、谁是会话期连接、谁负责转发”的抽象边界。
4. **配置与运行时资源层**：`Service`、`Listener`、`Server`、`Monitor` 负责把配置装配成可运行对象。
5. **会话与协议层**：`MXS_SESSION` / `Session`、`ClientConnection`、`BackendConnection` 负责把网络连接和逻辑会话绑定起来。
6. **路由与过滤执行层**：`FilterSession`、`RouterSession`、`Backend`、`ServerEndpoint` 组成实际的数据面责任链。

MaxScale 的整体风格仍然是“事件驱动 + 多 worker + 插件化责任链”，但真正的运行时结构，比“listener 直接把 SQL 交给 router”要多一层组件桥接。

## 2. 启动与线程模型

### 2.1 `gateway.cc`

`server/core/gateway.cc` 是进程入口，负责：

- 解析命令行参数和运行模式
- 初始化日志、路径、SSL、基础库和进程级资源
- 设置 PID 文件、目录锁和用户切换
- 创建 `MainWorker`
- 触发配置加载、模块初始化和服务启动
- 注册信号处理，并在退出时执行清理

它不参与请求处理，只负责把系统带到“可运行”状态。

### 2.2 `MainWorker`

`include/maxscale/mainworker.hh` 定义的 `MainWorker` 更像控制平面：

- 创建、启动、停止 `RoutingWorker`
- 协调只能在主线程完成的系统级任务
- 管理 worker 负载均衡、信号和关闭流程
- 在退出时等待所有 routing worker 完整结束

### 2.3 `RoutingWorker`

`include/maxscale/routingworker.hh` 中的 `RoutingWorker` 是真正的数据面执行单元，负责：

- 维护本线程的 epoll/poll 事件循环
- 持有本线程上的 `DCB`、session 和 backend 连接
- 处理客户端与后端的读写事件
- 执行会话定时任务、连接池通知和迁移
- 维护 session registry，支持按 id 查找 session

从 gdb 调用链看，worker 上的典型读事件入口是：

`maxbase::Worker::poll_waitevents()`
-> `maxbase::Worker::deliver_events()`
-> `DCB::handle_poll_events()`
-> `DCB::event_handler()`
-> `DCB::process_events()`
-> `DCBHandler::ready_for_reading()` 或协议对象自己的 `ready_for_reading()`

也就是说，MaxScale 的所有业务请求最终都从 DCB 事件分发开始，而不是从 router 开始。

## 3. 核心抽象模型

### 3.1 `Component`、`Endpoint`、`Target`、`Routable`

这四个抽象容易混淆，但职责不同：

- `mxs::Component`
  - 代表一个可参与完整请求生命周期的组件。
  - 提供 `routeQuery()`、`clientReply()`、`handleError()`、`parent()`。
- `mxs::Endpoint`
  - 继承自 `Component`。
  - 额外提供 `connect()`、`close()`、`is_open()`、`target()`。
  - 表示“某个逻辑目标在某个 session 里的实际连接端点”。
- `mxs::Target`
  - 表示逻辑路由目标，可以是 `SERVICE` 或 `SERVER`。
  - 自身不是会话期连接，而是一个能创建 `Endpoint` 的长期对象。
- `mxs::Routable`
  - 只保留下行 `routeQuery()` 和上行 `clientReply()`。
  - 用于 filter/router 责任链内部，不承担 connect/close 和 `handleError()`。

可以把它们理解成：

- `Target` 是“逻辑目标”
- `Endpoint` 是“会话期落地连接”
- `Component` 是“可处理请求/响应/错误的节点”
- `Routable` 是“责任链里的纯转发接口”

### 3.2 三个关键桥接对象

当前 MaxScale 的真实链路里，最关键的桥接对象是这三个：

- `SessionRoutable`
  - 定义在 `server/core/internal/session.hh`
  - 下行时把请求从 `Session` 转给 `m_down`，也就是 `ServiceEndpoint`
  - 上行时把响应直接交给客户端协议对象 `m_client_conn`
- `ServiceEndpoint`
  - 定义在 `server/core/internal/service.hh` / `server/core/service.cc`
  - 是 `Service` 这个逻辑目标在某个 session 上的具体 `Endpoint`
  - 内部拥有 router session、service 级 filter sessions 和下游 target endpoints
- `ServerEndpoint`
  - 定义在 `server/core/internal/server.hh` / `server/core/server.cc`
  - 是 `Server` 这个逻辑目标在某个 session 上的具体 `Endpoint`
  - 负责拿到或复用 `BackendConnection`，并把包真正写到后端 `DCB`

这三个对象把“逻辑 session”和“服务/后端连接”分开了：`Session` 不直接持有后端 socket，也不直接持有 router session；它持有的是通向 `ServiceEndpoint` 的根引用。

### 3.3 `ReplyRoute`

`include/maxscale/target.hh` 中的 `mxs::ReplyRoute` 用来记录响应回来的路径。

- `ServerEndpoint::clientReply()` 会把自己压入 `ReplyRoute`
- `ServiceEndpoint::send_upstream()` 也会继续把自己压入 `ReplyRoute`

这样 router/filter/client 协议在处理响应时，不仅拿到响应内容，还拿到“这个响应是沿哪条 endpoint 路径回来的”。这也是错误归因和上行处理的重要基础。

## 4. 配置、服务、监听器与后端实体

### 4.1 配置管理

MaxScale 的配置系统由 `config.cc`、`config2.cc` 和 `configmanager.cc` 支撑，主要区分两类配置：

- **全局配置**：线程数、日志、路径、同步间隔等
- **模块配置**：router、filter、listener、monitor、server 的参数定义和校验

`ConfigManager` 负责运行时同步和配置持久化，避免配置修改直接穿透到业务线程。

### 4.2 `Service`

`server/core/service.cc` 中的 `Service` 同时承担两种角色：

- 它是一个长期存在的逻辑 `Target`
- 它也是创建 `ServiceEndpoint` 的工厂

它负责：

- 实例化 router 和 filter 模块
- 维护目标集合 `targets`
- 为新 session 创建 `ServiceEndpoint`
- 在 service endpoint connect 时为该会话装配 router session 和 filter sessions
- 响应 monitor/server 的拓扑变化

`Service::get_connection()` 很关键。它会：

1. 先创建一个 `ServiceEndpoint`
2. 再遍历自己的 `targets`
3. 对每个 target 调用 `target->get_connection(my_connection.get(), session)`
4. 把得到的下游 `Endpoint` 列表塞给 `ServiceEndpoint`

所以从对象关系上看，`Service` 不直接把请求送到 server，而是先把当前 session 的一棵 endpoint 子树搭起来。

### 4.3 `Listener`

`include/maxscale/listener.hh` 定义的 `Listener` 负责：

- 绑定端口或 UNIX socket
- 接受客户端连接
- 创建并共享只读的 `ListenerData`
- 指定协议模块、认证器、SSL、用户映射和初始化参数

`ListenerData` 是 session 共享的只读配置快照，尽量避免运行期频繁修改。

### 4.4 `Server` 与 `ServerManager`

`Server` 是后端实体的运行时表示，`ServerManager` 负责：

- 创建、查找和销毁 server
- 管理地址、能力、TLS 和状态
- 提供 API/JSON 视图
- 作为逻辑 `Target` 创建 `ServerEndpoint`

与 `Service` 一样，`Server` 也是一个 `Target`，只是它的 endpoint 是 `ServerEndpoint`，不是 `ServiceEndpoint`。

### 4.5 `Monitor` 与 `MonitorManager`

`Monitor` 提供拓扑事实，负责：

- 周期性探测健康状态和复制拓扑
- 更新 server 状态位和元数据
- 驱动 service 目标集合更新

`MonitorManager` 负责 monitor 的生命周期和配置管理。

可以把它们理解成：

- `Monitor` / `Server` 负责“事实”
- `Service` / `RouterSession` 负责“决策”

## 5. 会话、协议与网络连接

### 5.1 `DCB`

`DCB` 是对 socket 的统一封装，负责：

- fd、地址、SSL 状态、读写缓冲区和 I/O 状态
- 把 socket 绑定到所属 worker
- 让协议对象处理握手、读包、写包和关闭

它有两个核心方向：

- **读事件**：`process_events()` 调协议对象 `ready_for_reading()`
- **写事件**：`writeq_append()` 把数据放入写队列，再调用 `writeq_drain()`，最终可能直接到 `socket_write()`

这一点在 gdb 栈里很明显：无论是请求下发还是响应回写，很多时候都会在同一条调用栈里一路走到：

`DCB::writeq_append()`
-> `DCB::writeq_drain()`
-> `DCB::socket_write()`

### 5.2 `MXS_SESSION` 与 `Session`

`MXS_SESSION` 是通用会话基类，负责：

- session id、状态、所属 worker
- 服务引用、客户端 DCB 和协议数据
- 会话关闭原因、请求跟踪和后端连接引用管理

`Session` 是核心实现，负责：

- 维护会话级状态、日志、事务相关元信息
- 通过 `m_down` 持有当前 session 的 `ServiceEndpoint`
- 通过 `m_routable` 持有 `SessionRoutable`
- 处理 `routeQuery()`、`clientReply()`、`handleError()`、`suspend()`、`resume()` 等控制逻辑

一个关键事实是：当前代码里，`Session` 不直接拥有 router session。router session 和 service 级 filter sessions 由 `ServiceEndpoint` 组装并拥有。

`Session::routeQuery()` 的核心逻辑是：

1. 检查 restart/rebuild 条件
2. 调用 `m_head->routeQuery()`
3. 如有挂起的短路响应，再触发 `deliver_response()`

默认情况下，`m_head` 和 `m_tail` 都是 `SessionRoutable`。如果 session 级 filter 链需要重建，`setup_routing_chain()` 会把这些 filter 包在 `SessionRoutable` 外层。

### 5.3 `SessionRoutable`

`SessionRoutable` 是理解主链路的关键：

- 下行 `routeQuery()` 直接调用 `m_session->m_down->routeQuery()`，也就是转给 `ServiceEndpoint`
- 上行 `clientReply()` 直接调用 `m_session->m_client_conn->clientReply()`，也就是转给客户端协议对象

换句话说，它就是 session 内部“面向 service 的下行桥”和“面向 client protocol 的上行桥”。

### 5.4 `ProtocolModule` / `ClientConnection` / `BackendConnection`

协议层抽象定义在 `include/maxscale/protocol2.hh`：

- `ProtocolModule`：协议插件工厂
- `ClientConnection`：客户端侧协议实现
- `BackendConnection`：后端侧协议实现

协议对象负责：

- 握手与认证
- 读包拆包和写包编码
- SQL 提取、错误包生成、状态跟踪

#### PostgreSQL 客户端协议

`server/modules/protocol/Postgres/pgclientconnection.cc` 中，`PgClientConnection` 是一个状态机：

- `INIT`
- `AUTH`
- `ROUTE`
- `WAIT_USERDATA`
- `ERROR`

认证成功后，`PgClientConnection::start_session()` 会调用 `Session::start()`。而 `Session::start()` 会进一步调用 `m_down->connect()`，也就是 `ServiceEndpoint::connect()`。因此“协议认证完成”与“服务链路真正装配完成”是在这里接上的。

#### PostgreSQL 后端协议

`server/modules/protocol/Postgres/pgbackendconnection.cc` 中，`PgBackendConnection` 也维护自己的状态机：

- `SSL_REQUEST`
- `SSL_HANDSHAKE`
- `AUTH`
- `STARTUP`
- `HISTORY`
- `ROUTING`
- `REUSE`
- `PING`
- `FAILED`

只有进入 `ROUTING` 状态后，`routeQuery()` 才会直接写到后端；否则请求会先进 backlog。响应侧则在 `handle_routing()` 中把完整响应包组出来，再调用上游的 `clientReply()`。

## 6. 路由与过滤链

### 6.1 `ServiceEndpoint` 如何组装责任链

`ServiceEndpoint::connect()` 是 service 级责任链真正落地的地方。它会：

1. 基于下游 endpoints 创建 router session
2. 为 service 上配置的每个 filter 创建 `FilterSession`
3. 组装下行链
4. 组装上行链

下行链的组装结果是：

- `m_head` 指向第一个 filter session；如果没有 filter，则直接指向 router session
- `routeQuery()` 从 `m_head` 开始一路往下传

上行链的组装结果是：

- `m_tail` 指向最后一个 filter session；如果没有 filter，则是 `ServiceUpstream`
- router session 的上游被设成 `m_tail`
- `ServiceUpstream::clientReply()` 最终回调 `ServiceEndpoint::send_upstream()`

因此，`ServiceEndpoint` 既是一个 `Endpoint`，也是 service 内部 filter/router 链的容器。

### 6.2 `FilterSession`

`FilterSession` 的默认行为很简单：

- 下行 `routeQuery()` 调用 `m_down->routeQuery()`
- 上行 `clientReply()` 调用 `m_up->clientReply()`

因此 filter 的本质不是“另一套框架”，而是在 `Routable` 链上插入自定义节点。它可以：

- 修改请求
- 修改响应
- 拦截并短路
- 做缓存、审计、脱敏、限流等

### 6.3 `RouterSession`

`RouterSession` 是具体路由器的会话态基类。默认实现里：

- `clientReply()` 只是把响应继续转给上游 `Routable`
- `handleError()` 默认把错误交给上游 `Component`

也就是说，真正的路由决策发生在派生类的 `routeQuery()` 里，而默认的上行和错误处理只是“继续往上冒泡”。

### 6.4 `Backend`、`ServerEndpoint` 与真正的后端写入

`mxs::Backend` 是一个轻量封装：

- 包住一个下游 `Endpoint`
- 增加“是否在用”“期望多少响应”“当前操作数统计”等 bookkeeping

`pgreadwritesplit` 中的 `PgBackend` 就是 `mxs::Backend` 的简单派生。

真正把请求送向某台 server 的是 `ServerEndpoint`：

- `connect()` 向 worker 申请一个新的或复用的 `BackendConnection`
- `routeQuery()` 调 `m_conn->routeQuery()`
- `clientReply()` 记录响应时间后，调用上游 `clientReply()`

如果连接数达到限制，`ServerEndpoint` 还可能进入 `WAITING_FOR_CONN` 状态，把请求暂存在 `m_delayed_packets` 中，等待连接可用。

### 6.5 当前 `pgreadwritesplit` 的职责边界

当前 `server/modules/routing/pgreadwritesplit/pgrwsplitsession.cc` 中，`PgRWSplitSession` 的关键职责是：

- 为每个下游 endpoint 创建一个 `PgBackend` 包装
- 根据查询分类、事务状态和配置选择目标 backend
- 在需要时确保 backend 已连接
- 调用 `backend->write()` 把请求下发
- 在响应返回时根据 `reply.trx_state()` 更新事务状态

当前实现里还有一个值得写进分析文档的事实：

- `pg::QUERY` 会按读写分离逻辑选路
- 扩展协议命令如 `PARSE`、`BIND`、`EXECUTE`、`SYNC` 等，当前默认安全地路由到 master

这说明 router 负责“目标决策”，但真实的连接获取、写队列和 socket I/O 仍然在 `ServerEndpoint` / `BackendConnection` / `DCB` 这一层完成。

## 7. 典型运行流程

### 7.1 建连流程

以当前 PostgreSQL 路径为例，建连过程是：

1. `Listener` 接受客户端连接。
2. `RoutingWorker` 创建客户端 `DCB`，并绑定客户端协议对象 `PgClientConnection`。
3. `Session` 创建时通过 `Service::get_connection()` 拿到一个 `ServiceEndpoint`，同时 `Service` 为其准备好下游 targets 对应的 endpoints。
4. `PgClientConnection` 在 `INIT` / `AUTH` 状态完成 startup 与认证。
5. 认证成功后，`PgClientConnection::start_session()` 调用 `Session::start()`。
6. `Session::start()` 调用 `ServiceEndpoint::connect()`，后者创建 router session、service 级 filter sessions，并把整条 service 内部责任链组装好。
7. 客户端协议进入 `ROUTE` 状态，会话开始可路由。

### 7.2 通用下行/上行骨架

把具体协议细节去掉之后，MaxScale 的典型骨架可以写成：

下行：

`Client DCB`
-> `ClientConnection`
-> `Session`
-> `SessionRoutable`
-> `ServiceEndpoint`
-> `FilterSession*`
-> `RouterSession`
-> `Backend`
-> `ServerEndpoint`
-> `BackendConnection`
-> `Backend DCB`

上行：

`Backend DCB`
-> `BackendConnection`
-> `ServerEndpoint`
-> `RouterSession`
-> `FilterSession*`
-> `ServiceEndpoint`
-> `Session`
-> `SessionRoutable`
-> `ClientConnection`
-> `Client DCB`

真正容易在高层图里被忽略的，就是 `SessionRoutable`、`ServiceEndpoint`、`ServerEndpoint` 这三个桥接层。

### 7.3 基于当前 PG 代码的精确请求链

根据当前代码与 gdb 调用链，PostgreSQL 请求下行主链可以精确写成：

`maxbase::Worker::poll_waitevents()`
-> `maxbase::Worker::deliver_events()`
-> `DCB::handle_poll_events()`
-> `DCB::event_handler()`
-> `DCB::process_events()`
-> `PgClientConnection::ready_for_reading()`
-> `PgClientConnection::state_route()`
-> `Session::routeQuery()`
-> `Session::SessionRoutable::routeQuery()`
-> `ServiceEndpoint::routeQuery()`
-> `PgRWSplitSession::routeQuery()`
-> `PgRWSplitSession::route_to_backend()`
-> `mxs::Backend::write()`
-> `ServerEndpoint::routeQuery()`
-> `PgBackendConnection::routeQuery()`
-> `DCB::writeq_append()`
-> `DCB::writeq_drain()`
-> `DCB::socket_write()`

这个链路说明了几件事：

- 客户端协议对象负责把网络数据切成协议包，并决定何时进入路由
- `Session` 自身不做选路，只负责把请求推进到 `ServiceEndpoint`
- `PgRWSplitSession` 做的是“路由决策”，不是 socket 写入
- 真正把数据写到后端 fd 的，是后端 `DCB`

### 7.4 基于当前 PG 代码的精确响应链

响应上行主链则是：

`maxbase::Worker::poll_waitevents()`
-> `maxbase::Worker::deliver_events()`
-> `DCB::handle_poll_events()`
-> `DCB::event_handler()`
-> `DCB::process_events()`
-> `PgBackendConnection::ready_for_reading()`
-> `PgBackendConnection::handle_routing()`
-> `ServerEndpoint::clientReply()`
-> `ServiceEndpoint::clientReply()`
-> `PgRWSplitSession::clientReply()`
-> `maxscale::RouterSession::clientReply()`
-> `ServiceEndpoint::ServiceUpstream::clientReply()`
-> `ServiceEndpoint::send_upstream()`
-> `Session::clientReply()`
-> `Session::SessionRoutable::clientReply()`
-> `PgClientConnection::clientReply()`
-> `DCB::writeq_append()`
-> `DCB::writeq_drain()`
-> `DCB::socket_write()`

这里有两个容易忽略的点：

- `ServiceEndpoint::clientReply()` 先把响应重新交给 router session，因此 router 在响应路径上仍然有机会更新事务状态、做错误恢复或统计
- `ReplyRoute` 会在 `ServerEndpoint` 和 `ServiceEndpoint` 两层逐步封装，所以上游拿到的不只是包本身，还有响应是从哪个 endpoint 回来的

### 7.5 错误与关闭流程

关闭或错误一般沿着 `Component` 链处理：

1. 网络错误先由 `DCB` 交给协议对象或 DCB handler。
2. 后端协议对象如果判断请求无法继续，会调用上游 `handleError()`。
3. `RouterSession` 若未覆盖默认行为，会把错误交回上游 `Component`。
4. `ServiceEndpoint` 或 `Session` 最终决定是否 kill session。
5. `Session::close()` 调用 `m_down->close()`，也就是关闭 `ServiceEndpoint`，后者再关闭其下游 endpoints。

如果是路由失败，`ServiceEndpoint::routeQuery()` 还会在 worker 上异步调度一次 `handleError()`，把“请求没路由成功”转成统一的错误处理路径。

## 8. 对象关系与所有权

### 8.1 关系概览

- `MainWorker`：全局控制面，管理所有 routing workers。
- `RoutingWorker`：线程级执行单元，持有本线程的事件循环、DCB、session 和 backend 连接。
- `Service`：逻辑服务目标，也是 `ServiceEndpoint` 的工厂。
- `Server`：逻辑后端目标，也是 `ServerEndpoint` 的工厂。
- `Session`：客户端逻辑会话，持有 `ServiceEndpoint` 根引用和 `SessionRoutable`。
- `ServiceEndpoint`：拥有 router session、service 级 filter sessions 和下游 endpoints。
- `ServerEndpoint`：拥有或复用一个 `BackendConnection`，把数据落到后端 DCB。
- `DCB`：单个 socket 的统一封装，绑定协议对象和所属 worker。

### 8.2 所有权逻辑

- `ListenerData` 用 `shared_ptr` 共享给 session。
- `Session` 持有 `m_down`，即当前 session 的 `ServiceEndpoint`。
- `ServiceEndpoint` 持有 router session、service filter sessions 和下游 endpoints 向量。
- `ServerEndpoint` 持有当前正在使用的 `BackendConnection` 指针，但这个连接可能来自 worker 连接池，因此它更像“会话期借用/管理者”，不是永久 owner。
- `DCB` 受所属 worker 管理，不能脱离 worker 任意移动。
- `Server`、`Service`、`Monitor` 属于长期运行时对象，生命周期长于单个 session。

## 9. 扩展点

MaxScale 的插件化主要体现在：

- **协议扩展**：`ProtocolModule`、`ClientConnection`、`BackendConnection`
- **路由扩展**：`Router`、`RouterSession`
- **过滤扩展**：`Filter`、`FilterSession`
- **认证扩展**：`AuthenticatorModule`
- **监控扩展**：`Monitor`

这些扩展点共享同一套 worker、DCB、session、endpoint 和 error routing 框架，因此不同模块虽然职责不同，但运行时都嵌在同一条责任链里。

## 10. 总结

从当前代码看，MaxScale 核心框架的关键不只是“有 router 和 filter”，而是它用一套分层明确的桥接结构，把协议、会话、服务、后端和 socket I/O 解耦开了：

- `Worker + DCB` 负责事件驱动 I/O
- `Session + SessionRoutable` 负责逻辑会话入口
- `Service + ServiceEndpoint` 负责 service 内部责任链装配
- `RouterSession + FilterSession` 负责路由和加工
- `ServerEndpoint + BackendConnection` 负责把请求真正落到后端连接
- `ReplyRoute` 负责把响应路径信息一路带回上层

因此，当前 MaxScale 的真实主链路更准确地应理解为：

`协议对象`
-> `Session`
-> `SessionRoutable`
-> `ServiceEndpoint`
-> `Filter/Router`
-> `Backend`
-> `ServerEndpoint`
-> `BackendConnection`
-> `DCB`

而不是一个被过度简化的“client -> router -> server”模型。
