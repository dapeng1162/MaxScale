# MaxScale 核心框架分析

本文结合 `server/core/`、`include/maxscale/` 和相关内部头文件，对 MaxScale 核心框架的职责划分、对象关系和运行时交互做一个系统梳理。重点是回答三件事：谁负责什么、对象如何协作、请求如何流转。

## 1. 总体分层

MaxScale 的核心框架可以看成五层：

1. **进程入口与生命周期控制**：`gateway.cc` 负责启动参数、环境准备和关闭流程。
2. **线程调度层**：`MainWorker` 负责全局协调，`RoutingWorker` 负责事件循环和连接处理。
3. **配置与资源管理层**：`ConfigManager`、`Service`、`Listener`、`MonitorManager`、`ServerManager` 负责把配置变成可运行对象。
4. **连接与会话层**：`DCB`、`MXS_SESSION`、`Session`、`ClientConnection`、`BackendConnection` 负责绑定网络连接和逻辑会话。
5. **路由与过滤层**：`Router` / `RouterSession` 与 `Filter` / `FilterSession` 组成可插拔责任链，决定请求如何被加工、转发和回传。

MaxScale 的整体风格是“事件驱动 + 多线程 worker + 可插拔处理链”。

## 2. 启动与全局控制

### 2.1 `gateway.cc`

`server/core/gateway.cc` 是进程入口，主要做这些事情：

- 解析命令行参数和运行模式
- 初始化日志、路径、基础库、SSL 和进程级资源
- 设置 PID 文件、目录锁和用户切换
- 创建 `MainWorker`
- 触发配置加载、模块初始化和服务启动
- 注册信号处理，并在退出时执行清理

它不处理业务请求，而是把系统带到“可以运行”的状态。

### 2.2 `MainWorker`

`include/maxscale/mainworker.hh` 定义了 `MainWorker`。它是一个全局单例风格的 worker，负责：

- 协调系统级任务和信号
- 创建、启动、停止 routing workers
- 处理 worker 负载均衡
- 执行只能在主线程完成的维护任务
- 在关闭时等待所有 routing worker 退出

`MainWorker` 更像控制平面，而不是数据平面。

### 2.3 `RoutingWorker`

`include/maxscale/routingworker.hh` 定义了 `RoutingWorker`。它是 MaxScale 实际处理 I/O 的执行单元，负责：

- 管理本线程的 epoll / poll 事件循环
- 维护本线程上的 `DCB`、session 和后端连接
- 处理客户端和后端的读写事件
- 执行会话周期任务、超时和迁移
- 持有 session registry，支持按 id 查找会话
- 在需要时添加或移除 listener

`RoutingWorker` 的状态机很清晰：

- `ACTIVE`：正常接收和转发请求
- `DRAINING`：停止接收新会话，等待已有会话结束
- `DORMANT`：不再监听也不再路由

## 3. 配置、服务和监听器

### 3.1 配置管理

MaxScale 的配置系统由 `config.cc`、`config2.cc` 和 `configmanager.cc` 支撑。它区分两类配置：

- **全局配置**：线程数、日志、路径、同步间隔等
- **模块配置**：router、filter、listener、monitor、server 的参数定义和校验

`ConfigManager` 负责运行时同步和配置持久化相关逻辑，是主线程上的管理对象，避免配置修改直接穿透到业务线程。

### 3.2 `Service`

`server/core/service.cc` 和 `server/core/internal/service.hh` 定义了 `Service`。它是 MaxScale 里最重要的装配单元之一，负责把以下资源组合成一个可运行服务：

- 一个 router 实例
- 一个有序 filter 链
- 一组目标服务器或子服务
- 一个或多个 listener
- 服务级参数和能力集合

`Service` 的职责包括：

- 创建、销毁、启动和停止服务
- 根据配置实例化 router / filter
- 维护路由目标集合
- 为 session 提供连接能力、目标列表和配置视图
- 处理 monitor / server 变化带来的拓扑更新
- 维护每个 worker 的局部状态

可以把 `Service` 理解为“路由树的根节点”和“运行时控制面”。

### 3.3 `Listener`

`include/maxscale/listener.hh` 定义了 `Listener`。它把一个网络端口或 UNIX socket 绑定到某个 `Service`，并负责：

- 接受客户端连接
- 创建并共享 `ListenerData`
- 指定协议模块、认证器、SSL、初始化 SQL 和用户映射
- 以 shared TCP、unique TCP 或 UNIX socket 方式监听
- 在运行时启动、停止和重载 TLS

`ListenerData` 是面向 session 的只读共享对象。设计上强调“创建后不要随意变更”，以避免并发问题。

## 4. 会话、连接与协议

### 4.1 `DCB`

`include/maxscale/dcb.hh` 定义了 `DCB`，即 Descriptor Control Block。它是对 socket 的统一封装，负责：

- 表示一个客户端或后端连接
- 管理 fd、远端地址、SSL 状态、缓冲区和 I/O 状态
- 将 socket 绑定到当前 worker 的事件循环
- 持有协议对象并让协议负责握手、读写和关闭

`DCB` 有两个角色：

- `CLIENT`：一个会话对应一个客户端 DCB
- `BACKEND`：一个会话可以有多个后端 DCB

它关心的是“网络连接本身”，而不是路由决策。

### 4.2 `MXS_SESSION` 与 `Session`

`include/maxscale/session.hh` 定义了通用会话基类 `MXS_SESSION`，而 `server/core/internal/session.hh` 中的 `Session` 是其核心实现。

`MXS_SESSION` 负责：

- 维护会话 id、状态和所属 worker
- 保存服务引用和客户端 DCB
- 跟踪协议数据、关闭原因和请求跟踪能力
- 管理后台连接引用计数，避免对象过早释放

`Session` 补充了更具体的 MaxScale 逻辑：

- 维护 filter 会话列表
- 持有 router session
- 处理 `routeQuery()`、`clientReply()` 和 `handleError()`
- 记录最近语句、事务状态、会话变量和日志
- 支持 `suspend()`、`resume()`、`restart()`、`move_to()` 等高级控制能力

它可以被看成“一条客户端连接对应的完整业务状态机”。

### 4.3 `ProtocolModule` / `ClientConnection` / `BackendConnection`

`include/maxscale/protocol2.hh` 定义了协议层抽象：

- `ProtocolModule`：协议插件工厂和能力声明
- `ClientConnection`：客户端侧协议实现
- `BackendConnection`：后端侧协议实现

协议模块负责：

- 创建客户端和后端协议对象
- 处理协议握手与关闭
- 生成错误包和查询包
- 提取 SQL 文本
- 提供默认认证器或用户数据管理器

`DCB` 把 socket 交给协议对象，而协议对象决定数据如何解释和编码。

## 5. 路由与过滤链

### 5.1 `Routable`

MaxScale 用 `mxs::Routable` 统一描述可路由对象。它最核心的两个方法是：

- `routeQuery(GWBUF&&)`：下行，把请求往后端送
- `clientReply(GWBUF&&, ReplyRoute, Reply)`：上行，把回复往客户端送

`FilterSession` 和 `RouterSession` 都继承它，因此 filter 和 router 可以组成一条统一的责任链。

### 5.2 `Filter` / `FilterSession`

`include/maxscale/filter.hh` 中：

- `Filter` 是 filter 模块实例，负责为每个会话创建 `FilterSession`
- `FilterSession` 是会话级运行时对象

Filter 的职责是：

- 检查、修改或拦截请求和响应
- 在路由前后做缓存、脱敏、提示处理、审计等逻辑
- 将请求继续传递给下游，或者短路返回结果

Filter 的上下行都可能参与处理：下行改请求，上行改回复。

### 5.3 `Router` / `RouterSession`

`include/maxscale/router.hh` 中：

- `Router` 是 router 模块实例，负责为每个会话创建 `RouterSession`
- `RouterSession` 是会话级路由状态对象

Router 的职责是：

- 根据 SQL 分类、事务状态、服务拓扑和配置决定目标后端
- 创建或复用后端连接
- 跟踪回复路径并做错误处理
- 在必要时实现短路、重试、故障转移或读写分离

Router 是“最终决策者”，Filter 是“途中加工者”。

## 6. 后端、目标与监控

### 6.1 `Target`、`Endpoint`、`BackendConnection`

路由链最终会把请求发送到某个 `Target` 的 `Endpoint`。从概念上：

- `Target` 是可路由的目标抽象，可以是 `SERVER` 或 `SERVICE`
- `Endpoint` 是一个实际连接实例
- `BackendConnection` 是协议层对后端连接的封装

这样 router 只需要关心“发给谁”，不必直接处理 socket 建连细节。

### 6.2 `Server` 与 `ServerManager`

`server/core/server.cc` 和 `server/core/internal/servermanager.hh` 负责 backend server 对象管理：

- 创建、查找和销毁 server
- 维护运行时状态、地址、版本信息和能力
- 为 JSON / REST / API 输出 server 视图
- 支持重复地址策略和 TLS 管理

`Server` 是 backend 实体的运行时表示，`ServerManager` 是它的管理控制面。

### 6.3 `Monitor` 与 `MonitorManager`

`include/maxscale/monitor.hh`、`server/core/monitor.cc` 和 `server/core/internal/monitormanager.hh` 负责监控子系统。

Monitor 的职责是：

- 周期性检测服务器健康和复制拓扑
- 更新 server 的状态位和元数据
- 驱动 service 的目标集合更新
- 在必要时触发外部脚本或告警

`MonitorManager` 则负责：

- 创建、启动、停止和重配 monitor
- 将 monitor 结果同步给 service 和 server
- 提供 JSON 和持久化接口

可以把 Monitor 理解为“拓扑事实来源”，而 Service / Router 是“路由决策消费者”。

## 7. 典型请求流

### 7.1 建连流程

1. `Listener` 接收新的客户端连接。
2. `RoutingWorker` 创建 `ClientDCB` 并注册到当前 worker。
3. `MXS_SESSION` / `Session` 被创建，并绑定 `Service` 和 listener 数据。
4. 协议模块创建 `ClientConnection`，完成握手和认证。
5. `Service` 为该会话创建 filter sessions 和 router session。
6. 会话进入可路由状态。

### 7.2 查询下行流程

1. 客户端发送请求，`ClientDCB` 读取数据。
2. 协议层将数据解析为可路由的 `GWBUF`。
3. 请求进入 filter 链，逐个调用 `routeQuery()`。
4. 最终到达 router session。
5. Router 选择目标 backend，并获取或创建 `BackendConnection`。
6. 请求通过后端协议写出到后端 DCB。

### 7.3 响应上行流程

1. 后端返回响应，`BackendDCB` 触发读事件。
2. 后端协议解析响应并生成 `Reply` / `ReplyRoute`。
3. 响应沿 router / filter 链反向回传，逐层调用 `clientReply()`。
4. 最终由客户端协议写回 `ClientDCB`。
5. 会话更新状态、统计和事务信息。

### 7.4 关闭流程

1. 会话超时、错误或显式关闭触发 shutdown。
2. `Session` 进入停止状态，并停止后续 dcalls。
3. 所有关联 backend connection 被解除引用。
4. `ClientDCB` 与 `BackendDCB` 关闭并从 worker 中注销。
5. worker 清理 session，释放 filter / router session。

## 8. 对象关系与所有权

### 8.1 关系概览

- `MainWorker`：全局单例，管理 routing workers。
- `RoutingWorker`：线程级执行单元，拥有本线程的 session 和 I/O 处理。
- `Service`：业务装配中心，拥有 router、filters 和 targets 的组合关系。
- `Listener`：服务入口，绑定协议和认证器。
- `Session`：单客户端会话，维护路由链、统计、变量和后台连接引用。
- `DCB`：单个 socket 连接，封装读写、SSL 和协议对象。
- `Server` / `Monitor`：后端实体和拓扑控制面。

### 8.2 所有权逻辑

- `Listener` 使用 `shared_ptr` 管理共享配置数据。
- `Service` 持有 router / filter 实例，并按 worker 初始化局部状态。
- `Session` 以引用计数方式管理 backend connection 生命周期。
- `DCB` 由 worker 负责注册和销毁，不能脱离所属 worker 自由移动。
- `Monitor` 和 `Server` 的变更主要在主线程或监控线程中协调完成，以避免竞态。

## 9. 扩展点

MaxScale 的插件化主要体现在以下几个接口：

- **协议扩展**：`ProtocolModule`、`ClientConnection`、`BackendConnection`
- **路由扩展**：`Router`、`RouterSession`
- **过滤扩展**：`Filter`、`FilterSession`
- **认证扩展**：`AuthenticatorModule`
- **监控扩展**：`Monitor`

这些扩展点遵循统一的创建、配置、诊断和运行时行为模型，因此不同模块可以在同一套调度框架下协作。

## 10. 总结

MaxScale 核心框架的设计目标很清晰：

- 用 `MainWorker` / `RoutingWorker` 解决全局调度与高并发 I/O
- 用 `Service`、`Listener`、`Monitor`、`Server` 组织运行时资源
- 用 `Session`、`DCB`、`ProtocolConnection` 连接网络与逻辑状态
- 用 `Filter` / `Router` / `Routable` 构建可扩展的请求处理链

这种分层让 MaxScale 在保持高性能的同时，支持多协议、多路由策略和动态运维能力。
