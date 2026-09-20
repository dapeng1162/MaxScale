# mem0 重构计划

日期：2026-03-31

本文档只记录重构方案，不实施代码。

## 结论先行

- 当前 `mem0` 需要先按“推倒旧 runtime，重建最小骨架”的思路做重构，但不建议把所有辅助代码一次性物理删空后再慢慢补，因为那会让模块长期处于不可编译状态。
- 第一阶段已确认的目标是：
  - 删除并重写当前 `router session / command / action chain / sql / storage` 这条运行时主链。
  - 重建一个最简 `Mem0RouterSession`，构造函数里直接 `open_connections()`。
  - 在运行时模型上统一为“主骨架 `Command + State`，复杂 command 可选引入 `Chain of Responsibility`”。
  - 后端先只支持 PG，把 vector / history / graph 都先落在同一套 PG 存储里。
- 当前更合适的 backend 形状不是直接对等拆成 `LLM / vector / graph / historydb` 四套顶层 runtime，而是在 `Mem0RouterSession` 下先引入 session-owned 的语义 backend：
  - `LlmBackend`
  - `StorageBackend`
  - `vector / graph / historydb` 先作为 `StorageRole` 落在 `StorageBackend` 内部
- “HTTP 前端 + 同一 mem0 service 内混合 PG/MySQL 后端”不是当前 router 自己能单独解决的问题。原因不在 mem0 逻辑，而在 MaxScale 当前的 listener protocol、backend protocol 和 `protocol_data` 绑定方式。
- 因此推荐方案是：
  - v1：先做 PG-only，但把 `Command/State/CoR + session-owned semantic backend` 的抽象边界定好。
  - v2：如果后面真的要 MySQL 或混合后端，再做平台级扩展，优先考虑新增 mem0 自己的 backend transport/adapter 层，而不是强行把当前 HTTP protocol module 扩成多协议混跑。

## 已确认的先决策

这些点已经确认，后续实现和评审都以这里为准，不再反复摇摆。

### 1. `v1` API 保留面

- 保留：
  - `GET /v1/ping/`
  - `POST /v1/memories/`
- 退出第一阶段：
  - `/debug/sql`

影响：

- 旧 `/debug/sql` 相关实现、测试和文档不再作为新 runtime 兼容目标。

### 2. `v1` backend 范围

- `v1` 明确为 `PG-only`。
- `vector / history / graph` 全部落到同一套 PG backend family。
- MySQL 和混合后端只保留结构预留，不进入第一阶段交付。

### 3. `bootstrap` 策略

- `bootstrap` 功能保留，不在第一阶段删除。
- 但它要从 `Mem0Router` 主体里剥离，收口到 `PgSchemaManager` 或等价对象。

### 4. session 并发模型

- `v1` 保留“单连接单 active command”。
- 不在第一阶段引入同一 HTTP 连接上的多 command 并发推进。

### 5. 设计模式最终口径

- 主骨架：`Command + State`
- 可选局部模式：`Chain of Responsibility`
- 简单 command 不强制使用 CoR。
- 复杂 command 只在局部 state 内按需启用 CoR。

### 6. backend abstraction 的落点

- `v1` 只做到：
  - `Command / State / CoR`
  - `LlmBackend`
  - `StorageBackend`
  - `StorageRole`
  - `StorageOperation`
  - `PgStorageBackend`
- 第一阶段不实现多协议 transport adapter。
- 多协议 transport 只作为后续演进方向保留在方案里。

## 延后决策

下面这些点暂时不阻塞第一阶段，可以等主骨架落稳后再定。

- `StorageRole -> backend binding` 的最终配置语法
- `StorageBackend` 后续是否继续拆成 role-specific backend，还是保持一个 backend 内按 role 分发
- 新文件的最终命名
- `LlmProxy` 是否长期保留为 session-owned bridge，还是后续统一抽象为更通用的 async effect bridge
- PG bridge 最终是保留演进还是整体替换

## 当前实现基线

下面这些不是计划项，而是当前仓库已经落地的事实。后续 phase 需要以这里为出发点，而不是再按旧草案从零想象。

- `native_http` 已经落地在 [server/core/native_http](/workspaces/maxscale/server/core/native_http)，提供：
  - HTTP primitive
  - worker-native outbound async client
- mem0 的 LLM 请求校验、请求构造、响应解析都已收口到 [mem0llm_proxy.hh](/workspaces/maxscale/server/modules/routing/mem0/mem0llm_proxy.hh) / [mem0llm_proxy.cc](/workspaces/maxscale/server/modules/routing/mem0/mem0llm_proxy.cc) 的私有 helper。
- mem0 的 LLM 异步桥也已收口到同一组 [mem0llm_proxy.hh](/workspaces/maxscale/server/modules/routing/mem0/mem0llm_proxy.hh) / [mem0llm_proxy.cc](/workspaces/maxscale/server/modules/routing/mem0/mem0llm_proxy.cc)。
- [mem0router.cc](/workspaces/maxscale/server/modules/routing/mem0/mem0router.cc) 已经负责初始化 `native_http`，并提供 `llm_config()` / `embedding_config()`。
- [mem0routersession.cc](/workspaces/maxscale/server/modules/routing/mem0/mem0routersession.cc) 已经进入 Phase B 之后的 live request orchestration 形态：
  - 构造函数里 `open_connections()`
  - `routeQuery()` 已经走真实 command 路径处理 `ping/not found`
  - `Mem0RouterSession` 当前已经是 `CommandRuntime + LlmProxyOwner`
  - 但 storage/backend seam 还没有按新方案重建
- 这意味着：下一步真正缺的不是“再单独重写一个最简 session”，而是把 session-owned backend abstraction 接到现有 live runtime 上。

## 当前硬约束

下面这些约束来自当前仓库代码，不是方案假设。

### 1. 后端线协议由 listener 的 protocol module 决定

- 当前 mem0 前端 listener 使用 `protocol=http`。
- `Session` 创建 backend connection 时，会通过 listener 持有的 protocol module 去调用 `create_backend_protocol(...)`。
- 当前 [httpprotocol.cc](/workspaces/maxscale/server/modules/protocol/HTTP/httpprotocol.cc) 里，HTTP protocol module 固定返回 `PgBackendConnection`。
- 这意味着：在“现状不改平台”的前提下，HTTP 前端对应的 backend 线协议实际上已经被固定成 PG 了。

直接结论：

- “前端是 HTTP，后端既有 PG 又有 MySQL”不是只改 `mem0router`/`mem0routersession` 就能落地的。

### 2. 一个 session 只有一个 `protocol_data`

- 当前 [httpclientconnection.cc](/workspaces/maxscale/server/modules/protocol/HTTP/httpclientconnection.cc) 会先给 session 放入 `HttpProtocolData`。
- 当前 [mem0routersession.cc](/workspaces/maxscale/server/modules/routing/mem0/mem0routersession.cc) 又会把它替换成基于 `PgProtocolData` 的 `Mem0ProtocolData`。
- PG backend connection 代码直接把 `session->protocol_data()` 当成 `PgProtocolData*` 使用。
- MariaDB/MySQL backend connection 代码同样会把 `session->protocol_data()` 当成 `MYSQL_session*` 使用。

直接结论：

- 同一个 HTTP session 想同时挂 PG backend 和 MariaDB backend，当前框架里没有现成支撑。
- 真要做，要么改 `protocol_data` 体系，要么让 mem0 彻底绕开“listener protocol 决定 backend protocol”这条路径。

### 3. RouterSession 只能使用 service 提供的 endpoints

- `Mem0Router::newSession(..., endpoints)` 拿到的 `endpoints` 来自 service 的 `servers=...`。
- 当前 `Mem0RouterSession::open_connections()` 只是从这组 endpoint 里挑一个可用连接。
- 当前 session 实际上仍然只有一个 backend endpoint 通道，所有存储类 backend 请求都走它。

直接结论：

- 当前实现并不能表达“vector 用一组节点、history 用另一组节点、graph 再用第三组节点”。
- 如果未来要做多存储角色分流，session 至少要从“单 endpoint”演进到“按 logical storage role 或 binding 查找 backend/endpoint/transport”。
- 这层演进应该优先体现在 `Mem0RouterSession` 持有的 backend abstraction 上，而不是让 command 直接接触 endpoint、protocol 或 DCB 细节。

### 4. 当前 mem0 业务代码已经把 PG 假设写进了主流程

- 旧 `mem0command.cc / mem0sql.* / mem0storagesql.*` 主链已经退场，但 PG 假设并没有完全消失。
- [mem0routersession.cc](/workspaces/maxscale/server/modules/routing/mem0/mem0routersession.cc) 仍然创建基于 PG auth 的 `Mem0ProtocolData`。
- [mem0pgbridge.hh](/workspaces/maxscale/server/modules/routing/mem0/mem0pgbridge.hh) 直接处理 PG backend auth。
- [mem0router.cc](/workspaces/maxscale/server/modules/routing/mem0/mem0router.cc) 的 bootstrap 也是直接用 `mxp::PgSQL` 去连 PG master 做 schema probe/apply。

直接结论：

- 现在的主要问题已经从“旧业务流缠在一起”变成了“新 transport、LlmProxy 和 live command/runtime 已经有了，但 session-owned backend abstraction 和 storage runtime 还没按新方案接通”。

## 方案对比

这里把“后端可能是 PG、MySQL 或组合”的几条可实现路线拆开讨论。

### 方案 A：沿用 MaxScale 现有 service endpoint 路径，v1 固定 PG-only

#### 核心思路

- 继续复用 MaxScale 现有 `service -> endpoint -> backend protocol` 这条链。
- mem0 内部把业务逻辑重构成“`Command + State` 为主骨架，`Chain of Responsibility` 为复杂 command 的可选局部模式”。
- 在 `Mem0RouterSession` 下引入 session-owned semantic backend：
  - `LlmBackend`
  - `StorageBackend`
- 存储侧先用 `StorageRole` 表达 `vector / history / graph`，但第一版只有 `PgStorageBackend` 一个实现。
- vector / history / graph 先都映射到同一个 PG backend family。

#### 优点

- 改动范围集中在 `server/modules/routing/mem0/`。
- 可以复用当前 HTTP listener、session、endpoint、timeout、reply/error 机制。
- 最符合“当前只用 PG”的真实需求。
- 交付节奏可控，能先把 runtime 架子重建出来。

#### 缺点

- 不能在同一个 mem0 service 里直接混 PG + MySQL。
- “未来扩展”主要体现在上层抽象边界，不是立刻就具备混协议运行能力。

#### 结论

- 这是推荐的 v1 方案。

### 方案 B：扩展 HTTP protocol module，让一个 HTTP service 动态创建 PG/MySQL backend protocol

#### 核心思路

- 修改 HTTP protocol module，使其不再固定返回 `PgBackendConnection`，而是按 server/backend kind 动态决定 backend protocol。
- 同时重构 session 的 `protocol_data`，让 PG/MySQL backend 都能在同一 session 里工作。

#### 优点

- 理论上最贴近“一个 mem0 service 内混合多协议后端”的目标。
- 还能继续复用 MaxScale 的 backend endpoint / pooling / reply route 体系。

#### 缺点

- 风险非常高，超出 mem0 router 自身边界。
- 会波及 HTTP protocol module、session protocol data、backend auth 路径。
- 不是“重构 mem0”级别，而是“改 MaxScale 协议框架”级别。

#### 结论

- 不适合这次重构第一阶段。

### 方案 C：mem0 自建 backend transport/adapter 层，仍然引用 server 上的物理节点信息

#### 核心思路

- mem0 不再强依赖 service 给的单一 backend protocol 路径。
- 由 mem0 自己维护按 storage role / backend binding 分发的 transport adapter。
- adapter 仍然从 `SERVER` 获取物理地址、端口、SSL 等信息，不复制 host/port 配置。
- PG 用 PG adapter，MySQL 用 MySQL adapter，将来可按 role 组合。

#### 优点

- 真正支持未来“vector/history/graph 分别落不同数据库甚至不同协议”。
- 命令层和状态机层可以完全不关心 backend protocol。

#### 缺点

- 会绕开一部分现有 MaxScale backend protocol/session 机制。
- 连接复用、认证、超时、错误收敛都要自己定义边界。
- 第一阶段为了满足“当前只用 PG”来说，投入过重。

#### 结论

- 这是未来如果必须做混合后端时更现实的长期路线，但不应在这次重构里一口气落地。

## 推荐方案

推荐采用“**方案 A 作为 v1 落地路径，并为未来向方案 C 演进预留抽象边界**”。

原因：

- 它尊重当前 MaxScale 框架的真实限制，不会在第一阶段就把任务升级成 protocol framework 改造。
- 它能先解决现在最急的结构性问题：
  - `router session` 过重
  - command/state/storage/sql 耦合
  - add-memory flow 可维护性差
- 它也不会把未来路堵死：
  - 只要命令层只依赖 `LlmBackend` / `StorageBackend` 的结构化接口，后面要不要切到 mem0 自建 transport，是 backend adapter 的事，不用重写 command/state/CoR 主体。
- 它和 [analysis/mxs_core_framework.md](/workspaces/maxscale/analysis/mxs_core_framework.md) 的分层也一致：
  - `RouterSession` 负责 orchestration
  - session-owned backend 负责具体 effect 执行
  - 只借鉴 [rwsplitsession.hh](/workspaces/maxscale/server/modules/routing/readwritesplit/rwsplitsession.hh) 这种“session 持有 backend wrapper”的组织方式，不照搬其面向同构 SQL backend 的模型。

接受的风险：

- 第一版仍然是 PG-only。
- “支持 MySQL/混合后端”在这份计划里只做结构预留，不承诺第一阶段交付。

## 目标

- 完全删除当前 mem0 的旧运行时主链：
  - 旧 `router session`
  - 旧 `command`
  - 旧 `action chain`
  - 旧 `sql/storage` 直接拼接和直连逻辑
  - 对应旧测试
- 重建一个最简 `Mem0RouterSession`：
  - 构造函数调用 `open_connections()`
  - 只承担 transport / timeout / callback / cleanup / active command owner 边界
- 重建一套新运行时：
  - `Command` 对应 HTTP API
  - `prepare()` 只做本地解析、校验、规划
  - `execute()` 启动状态机
  - `State` 负责顶层流程拆解
  - `Chain of Responsibility` 只在复杂 command 中按需负责局部步骤串联
- 先让 `Memory Addition Flow` 在 PG-only 存储上跑起来。
- 在配置和接口层预留“未来对接 MySQL / 多种存储后端”的扩展点。

## 非目标

- 本次不实施代码，只形成方案。
- 第一阶段不解决“单个 HTTP service 内同时跑 PG + MySQL backend protocol”。
- 第一阶段不追求一次性恢复全部 mem0 API，只需要优先保证新的 runtime 主骨架和 add-memory 主流程。
- 第一阶段不保留 `/debug/sql`。
- 不在这次方案里顺手改 MaxScale 通用 session/protocol 框架。

## 推荐的运行时结构

### 1. `Mem0Router`

职责：

- service 级配置 owner
- bootstrap gate owner
- LLM / embedding 配置入口
- session 工厂
- storage topology/binding 的配置持有者

设计要求：

- `Mem0Router` 不再知道具体 command/state 细节。
- PG-specific schema/bootstrap 最终应从 router 主体中剥离到 `PgSchemaManager` 一类对象，router 只负责调用和 gate。

### 2. `Mem0RouterSession`

职责：

- HTTP request/response 的 transport 边界
- backend connect/open/close
- active command owner
- timeout / cancel / client closed / backend error 汇总入口
- session-owned backend 的 owner
- LLM completion 和 storage/backend reply 向 command event 的转换桥

明确不做的事：

- 不做业务解析
- 不做 storage SQL 拼接
- 不做 LLM 业务结果解释
- 不保存 command 的业务状态

推荐接口：

- `routeQuery(GWBUF&&)`
- `clientReply(GWBUF&&, ...)`
- `handleError(...)`
- `open_connections()`
- `backend(BackendRole)`
- `emit_response(http::ResponseData)`
- `emit_error(CommandError)`

关键约束：

- 第一阶段继续保留“单连接单 active command”。
- 构造函数里 `open_connections()`，如果没连上，记录 transport 级错误；首个请求返回明确错误，而不是把 connect 逻辑散落到 command 内。

### 3. `Command`

职责：

- 一个 API 请求对应一个 command 实例。
- 作为请求级 owner，持有本次请求的 runtime data、当前 state，以及可选的 CoR runtime。

推荐接口：

- `prepare()`
- `execute(CommandRuntime&)`
- `handle_event(CommandEvent, CommandRuntime&)`
- `on_timeout(CommandRuntime&)`
- `on_client_closed(CommandRuntime&)`
- `handle_error(CommandError, CommandRuntime&)`

规则：

- `prepare()` 不发 I/O，只做 parse/validate/plan。
- `execute()` 才真正启动状态机。
- terminal 之后拒绝再次推进。

### 4. `State`

职责：

- 只表达顶层业务阶段，不承载太多微步骤。

推荐状态划分：

- `ValidateRequest`
- `ExtractFacts`
- `EmbedFact`
- `SearchExisting`
- `DecideActions`
- `ApplyAction`
- `RenderResponse`

规则：

- state 不直接碰 session / endpoint / DCB。
- state 只返回 `StateAction`。
- `StateAction` 推荐只有这些种类：
  - `TRANSITION`
  - `WAIT_BACKEND`
  - `WAIT_PROVIDER`
  - `REPLY`
  - `FAIL`

### 5. `Chain of Responsibility`

职责：

- 把单个 state 内部的复合步骤继续拆小。

推荐用法：

- 只在复杂 command 中按需使用，不要求所有 command 都必须引入 CoR
- `AddMemoryCommand` 的 `ApplyAction` state 内使用 CoR
- 一条 action 的 chain 可以拆成：
  - `ResolveMemoryId`
  - `EnsureEmbedding`
  - `WriteVectorStore`
  - `WriteHistoryStore`
  - `WriteGraphStore`
  - `FinalizeAction`

规则：

- 每个 step handler 只处理一个很小的动作和它期待的响应。
- 返回值保持简单：
  - `CONTINUE`
  - `WAIT_BACKEND`
  - `WAIT_PROVIDER`
  - `DONE`
  - `FAIL`
- `CONTINUE` 只在 CoR driver 内部消费，不能泄漏回顶层 command。

补充规则：

- 简单 command 不强制使用 CoR。
- 推荐分层是：
  - 简单 command：`Command` 直接配合少量 `State`，不引入 CoR。
  - 复杂 command：`Command + State` 作为主骨架，在某些 state 内局部启用 CoR。
- 因此整体表述应统一为：
  - 主模式：`Command + State`
  - 可选局部模式：`Chain of Responsibility`

### 6. `LlmBackend` / `StorageBackend` / `StorageRole`

这是这次重构里最关键的“未来扩展 seam”。

推荐分层：

- `LlmBackend`
  - 提供结构化的 LLM request/completion 接口
  - command/state 只看 `LlmCall` / `LlmCompletion` / `LlmError`
  - 当前可以继续由 `LlmProxy + native_http` 实现
- `BackendRequest` / `BackendCompletion`
  - role-aligned typed envelope
  - LLM: `ExtractFactsReq` / `EmbedTextReq` / `DecideActionsReq`
  - VECTOR: `SearchExistingReq`
  - GRAPH / HISTORY: skeleton request/result types
- `Mem0Backend`
  - 统一的 backend seam
  - command/state 只看 `backend(BackendRole)`，不直接看 transport
- `EndpointBackend`
  - 封装 service 传进来的 `Endpoint`
  - 只适用于需要 endpoint 的 backend

`v1` 到此为止，不继续下探到多协议 transport adapter 实现。

这样做的价值：

- `Mem0RouterSession` 和 command/state/CoR 之间通过结构化 backend interface 交互，不直接泄漏 SQL、PG packet、HTTP request 或 endpoint 细节。
- 顶层先拆成 `LlmBackend + VectorBackend + GraphBackend + HistoryBackend`，但 `graph/history` 在 v1 允许先返回 skeleton/unsupported。
- `vector / graph / history` 在 v1 先作为 3 个逻辑 role 表达，后面即使切 MySQL 或 mem0 自建 transport，也只动 backend adapter。

## 后端与配置扩展策略

### 当前阶段

- `Mem0RouterSession` 顶层持有四个逻辑 backend：
  - `LlmBackend`
  - `VectorBackend`
  - `GraphBackend`
  - `HistoryBackend`
- `LlmBackend` 当前继续复用 `LlmProxy + native_http`
- `VectorBackend` 当前落在 shared PG channel 上
- `GraphBackend` / `HistoryBackend` 当前先可以是 skeleton

### 未来要支持多 role、多节点但仍然是同协议时

- 引入 `StorageRole`：
  - `VECTOR`
  - `HISTORY`
  - `GRAPH`
- 引入 `BackendBinding`：
  - binding 只描述“role 走哪组 backend”
  - 物理节点仍然来自 `SERVER`

配置原则：

- host/port/ssl 等物理信息继续放在 `server` 上。
- mem0 router 配置只保存逻辑映射，不重复存物理地址。
- 如果需要认证 profile，可以放到 mem0 router 自己的 nested config 或 profile 概念里，但不要再把“节点地址 + 协议 + 角色 + SQL 细节”糊在一个类里。
- `Mem0RouterSession` 后续按 backend binding 查找 backend/endpoint/transport，但 command 仍然只看结构化 backend 接口。

### 未来要支持 PG + MySQL 混合协议时

这件事单独立项，不放进第一阶段。

优先路线：

- 保持 command/state/CoR 和 backend 接口不变。
- 新增 mem0 自己的 transport/adapter 层，从 `SERVER` 读取物理节点信息。
- PG/MySQL 各走自己的 adapter。

不推荐第一阶段就做的路线：

- 直接去扩 HTTP protocol module，让一个 session 里同时跑 PG backend connection 和 MariaDB backend connection。

## 实现步骤

旧文档里的 `Phase 2-8` 是在 `native_http` 和 `LlmProxy` 落地之前定义的。现在这些基础层已经存在，因此后续 phase 需要按“先接通 live runtime，再引入 session-owned backend abstraction 和 PG storage，再重建 add-memory”重新划分。

### Phase 0：按已确认决策固化范围

目标：

- 在真正动代码前，把已确认的 API 面、PG-only 范围、bootstrap 策略和并发模型写死到实现边界里。

具体动作：

1. 固化第一阶段保留的 API 面：
   - 保留 `GET /v1/ping/`
   - 保留 `POST /v1/memories/`
   - 删除 `/debug/sql`
2. 固化第一阶段 backend 范围：
   - 只支持 PG
   - vector/history/graph 同库同 schema
3. 固化 bootstrap 策略：
   - 保留 bootstrap 功能
   - 把它从 router 主逻辑旁路成 `PgSchemaManager` 风格的对象
4. 固化 session 并发模型：
   - 第一阶段保持“单连接单 active command”

产出：

- 第一阶段 API 保留清单
- 第一阶段 backend 与 bootstrap 边界清单
- 第一阶段测试保留清单

### Phase A：Foundation Reset

状态：

- 该阶段已经基本完成。

目标：

- 让 mem0 退出旧 runtime，并建立后续运行时重建所需的基础层。

已完成/应保持的结果：

1. 旧 runtime 主链已从构建和主测试链退场：
   - 旧 `mem0command.cc`
   - 旧 `mem0sql.*`
   - 旧 `/debug/sql` 路线及其测试
2. `Mem0RouterSession` 已经收窄并完成最小 live request orchestration：
   - 构造函数中 `open_connections()`
   - `routeQuery()` 已经走 `ping/not found` 的真实 command 路径
3. `native_http` 已经落地：
   - inbound/outbound HTTP primitive
   - worker-native outbound client
4. mem0 的 LLM 能力已收口：
   - `LlmProxy` 的私有 helper 负责 config 校验、请求构造、响应解析
   - `LlmProxy` 负责异步 LLM completion -> `CommandEvent` bridge
5. bootstrap gate 和 PG bridge 继续保留。

这一阶段后不再额外单列“重写最简 session”作为独立目标。

### Phase B：Live Request Orchestration

这是新的关键阶段，也是旧 `Phase 2 + Phase 3` 的合并替代。

目标：

- 把当前已经存在的 `Mem0RouterSession + LlmProxy + Command` 契约接成一个真正可运行的请求生命周期。

具体动作：

1. 让 `Mem0RouterSession` 成为 live owner：
   - 实现 `CommandRuntime`
   - 实现 `LlmProxyOwner`
2. 给 session 补齐运行时成员：
   - active command
   - request id / inflight guard
   - timeout dcid
   - transport 级最后错误
   - `LlmProxy`
3. 重写 `routeQuery()`：
   - 解析 HTTP request
   - 校验 method/path
   - 创建 command
   - `prepare()`
   - `execute()`
4. 新建最小 command runtime：
   - `CommandFactory`
   - `PingCommand`
   - `ErrorCommand`
5. 打通异步回流：
   - 当前 generic backend reply/error bridge 继续可用，作为 Phase C 的过渡入口
   - `LlmProxy` completion -> `CommandEvent::llm_done` / `llm_error`
   - timeout / client close / backend error -> command 错误入口
6. 保证稳定的 owner/cleanup 语义：
   - late LLM result 被抑制
   - client 断开会 cancel active command
   - timeout 会清理 active command 和 LLM inflight

完成标准：

- `routeQuery()` 不再直接返回 `501`
- `GET /v1/ping/` 可以走完整 command 路径
- session 仍然只承担 transport/session 边界，不承载业务状态机

### Phase C：Session-Owned Backend Abstraction And PG-only Storage

目标：

- 在不碰混合物理协议问题的前提下，把 session-owned backend abstraction 接到 live runtime，并去掉 command 对 PG SQL 的直接依赖。

具体动作：

1. 在 `Mem0RouterSession` 下引入 session-owned backend abstraction
   - `LlmBackend`
   - `VectorBackend`
   - `GraphBackend`
   - `HistoryBackend`
2. `LlmBackend` 当前继续由 `LlmProxy` 提供实现
3. 定义 `BackendRole`
   - `VECTOR`
   - `GRAPH`
   - `HISTORY`
4. 定义 typed `BackendRequest` / `BackendCompletion`
   - LLM: `ExtractFactsReq` / `EmbedTextReq` / `DecideActionsReq`
   - VECTOR: `SearchExistingReq`
   - GRAPH / HISTORY: skeleton request/result types
5. 定义 `Mem0Backend`
6. 定义 `EndpointBackend`
7. 落 `LlmBackend`
   - 继续复用 `LlmProxy`
   - command/state 只看 `backend(BackendRole::LLM)`，不再直连 `llm()` seam
8. 落共享的 `PgBackendChannel`
   - 负责封装 service 传进来的 endpoint
   - `Mem0RouterSession` 不再长期持有 storage 用的裸 endpoint
   - `open_connections()` 先从 service 提供的 endpoints 中选定一个 endpoint，再构造 channel
   - channel 负责 `open/connect/close/submit/handle_reply/handle_error`
   - 这条关系借鉴的是 `RWBackend` 与 endpoint 的封装方式，但只适用于 PG-backed backend
   - 这里的“backend 封装 endpoint”是包装 MaxScale 传进来的 endpoint，不是 backend 自己凭空 new endpoint
9. 落 `PgVectorBackend`
   - `SearchExistingReq` -> PG request
   - PG reply -> `SearchExistingCompletion`
10. `PgGraphBackend` / `PgHistoryBackend` 先保留 skeleton
    - 返回稳定的 unsupported / invalid operation error
11. 让 `Mem0RouterSession` 和 backend 之间只交互结构化 request/result
12. 让 command 只表达“我要什么 backend 动作”，而不是“我要发哪条 SQL”

完成标准：

- command/state/CoR 层不再直接拼 SQL
- `Mem0RouterSession` 负责 orchestration 和 backend dispatch，不直接承载协议细节，也不直接管理 PG 裸 endpoint
- `vector / graph / history` 在 v1 是 3 套逻辑 backend role，但其中 `graph/history` 先可以返回 skeleton 不支持
- `LlmBackend` 继续复用现有 `LlmProxy`
- session 只通过 `backend(BackendRole)` 访问 backend

### Phase D：AddMemory Runtime

目标：

- 在新 live runtime 和 session-owned backend abstraction 之上，重建 `POST /v1/memories/`。
- 本轮只实现 `AddMemoryCommand` skeleton，不做真实 backend 写路径。

#### D1：AddMemoryCommand skeleton

具体动作：

1. 落 `AddMemoryCommand`
2. 解析 `http::RequestData.body`，把最小必要字段收进 `AddMemoryRequest`
   - `messages`
   - `user_id / agent_id / run_id / app_id`
   - `infer`
   - `output_format`
3. 复用现有 `Command` / `CommandRuntime` seam，只在 `create_command()` 里接入 `POST /v1/memories/`
4. 顶层阶段先只保留请求级骨架：
   - `ValidateRequest`
   - `ExtractFacts`
   - `EmbedFact`
   - `RenderResponse`
5. `infer=true` 进入 `ExtractFacts`
6. `infer=false` 进入 `EmbedFact`
7. `execute()` 先返回稳定的 not-implemented 错误，不发真实 backend 请求

完成标准：

- `POST /v1/memories/` 能生成 `AddMemoryCommand`
- `POST /v1/memories/` 以外的 method 继续返回 `METHOD_NOT_ALLOWED`
- 无效 body / 参数能得到稳定错误
- `infer=true` 和 `infer=false` 会落到不同的首个逻辑阶段

#### D2：按 API / 能力拆解后续工作

这一轮不再把所有能力混成一个 add-memory 任务，而是按 mem0 API 面拆成独立步骤。参考依据：

- [mem-arch.md](/workspaces/maxscale/mem-arch.md) 的 add / search flow
- [mxs-memory-plan.md](/workspaces/maxscale/mxs-memory-plan.md) 的 API 面清单

建议顺序：

1. `add(infer=false)`：先把显式写入和 history 记录补齐
   - 当前还支持 caller `metadata`
   - message `name` 在 direct add 路径会透传为 `actor_id`
2. `update()`：补 UPDATE 写路径和 history 追加
3. `delete()`：补 DELETE 写路径和 history 追加，采用 `delete returning snapshot + history + restore rollback`
4. `history()`：补按时间顺序的事件查询
5. `search(v1/v2)`：已补基础 vector search、v1/v2 `filters`、高级 metadata filters 和 `threshold`
   - `search(v1/v2)` 现在始终返回对象 envelope，固定带 `results`，`relations` 仅在 graph read 成功时追加
   - `output_format=v1.1` 继续兼容解析，但不再决定 `search` 的外层 shape
   - `search(v1/v2)` 都接受 body `filters`
   - 顶层 owner scope / `actor_id` 继续覆盖 `filters` 中同名字段
   - `actor_id` 已作为一等过滤条件：
     - `search(v1)` 支持顶层 `actor_id`
     - `search(v2)` 支持顶层 `actor_id`，以及 `filters.actor_id`
     - SQL 编译层直接过滤 `mxs_mem0.memories.actor_id`，不把它当成 metadata JSONB 字段
6. `get()` / `get_all(v1/v2)`：已补单条与列表读取
   - `get()` 新增 `GET /v1/memories/{memory_id}/`，返回单条 memory；找不到时返回 `404`
   - `get_all(v1)` 新增 `GET /v1/memories/`，通过 query string 读取 `user_id/agent_id/run_id/app_id/page/page_size/output_format`
   - `get_all(v1)` 额外支持 query param `filters=<urlencoded json object>`
   - `get_all(v2)` 新增 `POST /v2/memories/`，支持顶层 owner scope、`filters` 中的 owner-scope，以及高级 metadata filters
   - `page/page_size` 只做请求侧 slicing，响应里不补 `count/next/previous`
   - `get_all(v1/v2)` 现在始终返回对象 envelope，固定带 `results`，`relations` 仅在 graph read 成功时追加
   - `output_format=v1.1` 继续兼容解析，但不再决定 `get_all` 的外层 shape
   - 顶层 owner scope / `actor_id` 继续覆盖 `filters` 中同名字段
   - `actor_id` 已作为一等过滤条件：
     - `get_all(v1)` 支持 query param `actor_id`
     - `get_all(v2)` 支持顶层 `actor_id`，以及 `filters.actor_id`
     - SQL 编译层直接过滤 `mxs_mem0.memories.actor_id`，不把它当成 metadata JSONB 字段
7. `delete_all()`：补范围删除
   - 对外提供 `DELETE /v1/memories/`
   - query param 支持 `user_id/agent_id/run_id/app_id`
   - `org_id/project_id` 接受但忽略，`metadata` 直接 `400 unsupported`
   - 没有任何 owner filter 直接 `400`
   - wildcard 语义只属于 `delete_all()`：`column="*"` 表示 `column IS NOT NULL`
   - 四个 owner scope 全显式为 `*` 时允许 full project wipe
   - 批量删除不是整批原子，只保证当前失败条目的补偿恢复
8. `add(infer=true)`：再把 facts 提取、相似召回、action 决策、局部 CoR 串起来
   - 继续复用 `POST /v1/memories/` 的 `AddMemoryCommand`
   - 工作流固定为 `ExtractFacts -> SelectFact -> EmbedFact -> SearchExisting -> DecideActions -> SelectAction -> ApplyAction -> RenderResponse`
   - `DecideActions` 必须返回 `source_fact_index`
   - `ApplyAction` 支持 `ADD / UPDATE / DELETE / NONE`
   - `NONE` 在带 `memory_id` 且请求提供 `agent_id/run_id` 时，会做 session overlay update；不写 history，也不进入 `results`
   - `ADD / UPDATE / DELETE` 的 history 失败都走局部补偿回滚
   - caller `metadata` 会透传到 infer 产生的 `ADD / UPDATE` 写路径
   - 实现层要求 `AddMemoryCommand` 保持薄 façade，direct / infer 分别收口到私有 workflow；`ApplyAction` 再下沉到 infer workflow 内的局部执行器，避免 `submit_xxx/handle_xxx` 继续堆回 command 本体
   - 不承诺 facts 批次级原子回滚；一旦某条 action 失败，停止后续 action
9. `procedural_memory` 与 `graph`：作为更后续的扩展点
   - `procedural_memory` 现在作为 `POST /v1/memories/` 的真实能力存在：
     - `AddMemoryRequest` 通过 `memory_type="procedural_memory"` 识别该分支
     - `agent_id` 必填
     - 支持 caller `metadata`
     - 支持 caller `prompt`，并把它透传给 procedural summarization LLM request
     - 流程固定为 `ValidateRequest -> GenerateProceduralSummary -> EmbedProceduralSummary -> InsertProceduralMemory -> AppendProceduralHistory -> RenderResponse`
     - history 失败时按 direct add 语义做补偿删除
   - `graph` 仅保留 best-effort 扩展点：
     - 不提供 graph read API
     - 不返回 `relations`
     - 不做 AGE 完整持久化
     - add 类写路径在成功提交后触发 graph hook；graph disabled / not implemented / backend error 不能阻塞主写路径
   - 测试覆盖：
     - `mem0_http_procedural_memory`
     - `mem0_http_graph_best_effort`
     - `mem0_ab_procedural_memory`
10. `reset()`：补全量 reset 维护入口
   - 新增 `POST /v1/memories/reset/`
   - 受 `enable_reset_api` 配置保护，默认关闭
   - reset 不是 `delete_all()` 变体，不写 history
   - 语义是“清空数据内容，但保留 schema / extension / graph 基础设施”
   - 要求统一 backend 拓扑：`vector_server == history_server`，且 `graph_server` 为空或等于它
   - reset 期间其它 mem0 command 返回维护态错误
   - graph 已启用时清空 graph 内容，但不把 graph reset 失败扩散成额外的公网 API 形状
   - 测试覆盖：
     - `mem0_http_reset`
     - `mem0_ab_reset`

设计口径：

- `ADD / UPDATE / DELETE / NONE` 是动作层能力，不要和 HTTP API 名字混在一个 state 里
- `Search` 不要绑定在 add 任务里一起做，避免把 `AddMemoryCommand` 再拉回巨型函数
- `Chain of Responsibility` 只在 `ApplyAction` 这类局部复杂阶段按需引入
- `AddMemoryCommand` 的维护边界是“解析请求、保存结果、委派 workflow”，不是承载 direct/infer 两套完整状态机
- `LlmProxy` 继续只作为 `LlmBackend` 的异步执行桥，不直接暴露给 command

#### 测试清单

`D1` 需要覆盖：

- 单元测试
  - `AddMemoryRequest` 解析与校验
  - `create_command()` 的 `/v1/memories/` 路由
  - `AddMemoryCommand` 的阶段选择与 not-implemented 错误
- 组件测试
  - `Mem0RouterSession` 对 `POST /v1/memories/` 的命令分发
  - 无效 body / 参数的错误回传
- 系统测试
  - `POST /v1/memories/` 的最小 smoke path
  - method not allowed / invalid body 的稳定错误

`D2` 后续需要覆盖：

- `add(infer=false)` happy path / failure path
- `update()` / `delete()` / `history()` 的写后可见性
- `history()` 的按时间顺序读取与 delete 后可见性
- `mem0_http_history` / `mem0_ab_history` 的 API 与语义回归
- `search(v1/v2)` 的查询、v1 wrapper、v2 filters 与结果顺序
- `infer=true` 的 `ADD / UPDATE / DELETE / NONE`
- `mem0_http_add_infer_true` 的 live provider / rollback / malformed-provider 回归
- `mem0_ab_add_infer_true` 的 A/B 结果、vector snapshot、history snapshot 语义对比
- graph 关闭时主写路径不回退

完成标准：

- `POST /v1/memories/` 可以在 skeleton 层先跑通
- D2 的 API 拆解清晰，不再依赖一个单体 add-memory 任务
- 测试清单能直接指导后续每个 API 的补齐顺序

### Phase E：Bootstrap Hardening And Validation

目标：

- 收口 PG schema 管理，并恢复完整验证体系。

具体动作：

1. 将旧 `mem0bootstrap.*` 的职责迁到 `PgSchemaManager` 或等价对象
2. `Mem0Router` 只保留：
   - bootstrap gate
   - diagnostics 暴露
   - config owner
3. 恢复和重写测试：
   - command lifecycle
   - `LlmProxy` flow
   - `PgStorageBackend`
   - bootstrap path
   - `mem0_http_ping`
   - add-memory happy path / failure path
4. 文档重写：
   - runtime architecture
   - testing guide

完成标准：

- router 主体与 PG schema 细节进一步解耦
- add-memory 和 bootstrap 的系统验证恢复

## 文件级改动范围

### 最终应删除或彻底重写的旧主链文件

- [mem0routersession.hh](/workspaces/maxscale/server/modules/routing/mem0/mem0routersession.hh)
- [mem0routersession.cc](/workspaces/maxscale/server/modules/routing/mem0/mem0routersession.cc)
- [mem0command.hh](/workspaces/maxscale/server/modules/routing/mem0/mem0command.hh)
- [mem0command.cc](/workspaces/maxscale/server/modules/routing/mem0/mem0command.cc)
- [mem0sql.hh](/workspaces/maxscale/server/modules/routing/mem0/mem0sql.hh)
- [mem0sql.cc](/workspaces/maxscale/server/modules/routing/mem0/mem0sql.cc)

### 建议保留但重审边界的文件

- [native_http.hh](/workspaces/maxscale/server/core/native_http/native_http.hh)
- [native_http_client.hh](/workspaces/maxscale/server/core/native_http/native_http_client.hh)
- [native_http_client.cc](/workspaces/maxscale/server/core/native_http/native_http_client.cc)
- [mem0router.hh](/workspaces/maxscale/server/modules/routing/mem0/mem0router.hh)
- [mem0router.cc](/workspaces/maxscale/server/modules/routing/mem0/mem0router.cc)
- [mem0llm.hh](/workspaces/maxscale/server/modules/routing/mem0/mem0llm.hh)
- [mem0llm.cc](/workspaces/maxscale/server/modules/routing/mem0/mem0llm.cc)
- [mem0llm_proxy.hh](/workspaces/maxscale/server/modules/routing/mem0/mem0llm_proxy.hh)
- [mem0llm_proxy.cc](/workspaces/maxscale/server/modules/routing/mem0/mem0llm_proxy.cc)
- [mem0pgbridge.hh](/workspaces/maxscale/server/modules/routing/mem0/mem0pgbridge.hh)
- [mem0pgbridge.cc](/workspaces/maxscale/server/modules/routing/mem0/mem0pgbridge.cc)
- [mem0request.hh](/workspaces/maxscale/server/modules/routing/mem0/mem0request.hh)
- [mem0utils.hh](/workspaces/maxscale/server/modules/routing/mem0/mem0utils.hh)
- [mem0utils.cc](/workspaces/maxscale/server/modules/routing/mem0/mem0utils.cc)

### 建议新增的文件骨架

- `mem0command_factory.hh/.cc`
- `mem0command_ping.hh/.cc`
- `mem0command_error.hh/.cc`
- `mem0command_add_memory.hh/.cc`
- `mem0state.hh`
- `mem0chainofresponsibility.hh`
- `mem0storageoperation.hh`
- `mem0storagebackend.hh`
- `mem0pgstoragebackend.hh/.cc`
- `mem0storagetopology.hh`
- `mem0schemamanager_pg.hh/.cc`

### 最终应删除的旧测试

- [test_mem0command.cc](/workspaces/maxscale/server/modules/routing/mem0/test/test_mem0command.cc)
- [test_mem0sql.cc](/workspaces/maxscale/server/modules/routing/mem0/test/test_mem0sql.cc)
- [mem0_http_debug_sql.cc](/workspaces/maxscale/system-test/mem0_http_debug_sql.cc)
- [mem0_http_add.cc](/workspaces/maxscale/system-test/mem0_http_add.cc)
- [mem0_http_inflight.cc](/workspaces/maxscale/system-test/mem0_http_inflight.cc)

### 需要重写而不是直接保留的测试

- bootstrap 相关 system test
- `mem0_http_skeleton` 最终应被真实 runtime test 取代
- runtime architecture/testing 文档

## 验收标准

- Foundation reset 已完成，`native_http`、`LlmProxy` 和最简 `Mem0RouterSession` 已稳定存在。
- `Mem0RouterSession` 已成为 live `CommandRuntime` / `LlmProxyOwner`，而不是只返回 `501`。
- command 生命周期明确区分 `prepare()` 和 `execute()`。
- `GET /v1/ping/` 已经通过新 command 路径跑通。
- `POST /v1/memories/` 已迁移到 `Command + State + 可选 CoR + session-owned semantic backend` 框架。
- command/state/CoR 层不再直接依赖 PG SQL 拼接，而是通过 `backend(BackendRole)` 访问 session-owned backend wrapper。
- 第一阶段仍然只支持 PG-backed `VECTOR/GRAPH/HISTORY` 逻辑；未来新增 `MySqlBackend` 或把 role backend 进一步拆分时，不需要重写 command/state 主体。
- 旧 `/debug/sql` 路线及其测试已退场。
- MaxScale 可以正常启动 mem0 service。

## 开发顺序

推荐严格按下面顺序做，避免中间态过于混乱：

1. 先冻结第一阶段保留面：只保留 `/v1/ping/` 和 `/v1/memories/`。
2. 先把旧测试/CMake 依赖从构建链中拆掉，再动实现。
3. 先完成 live request orchestration，把 session、command、LlmProxy 异步桥接通。
4. 先让 `PingCommand` 在新骨架上跑通，再做 add-memory。
5. 先把 `PgStorageBackend` 立住，再做 add-memory state/CoR。
6. add-memory 主流程跑通后，再把 bootstrap 迁到 PG schema manager。
7. 最后恢复 system test、unit test 和文档。

## reviewer 关注点

- session 是否真的变轻，是否还残留业务逻辑。
- command 是否只依赖 `CommandRuntime`，没有再直接碰 `MXS_SESSION`/`Endpoint`。
- `LlmProxy` 的 owner/lifetime/late-result 抑制是否仍然成立。
- state 和 CoR 的边界是否清楚，是否又出现“一个 state/函数巨型膨胀”。
- 是否把 CoR 误用到简单 command 上，导致模型过重。
- backend abstraction 是否真的切断了 command 到 PG SQL 的直接耦合。
- 对 future extension 的抽象是否恰到好处，是否过早引入过重框架。
- bootstrap 是否已经从 router 主体中有效收口。

## QA 验证清单

- 构建通过。
- mem0 service 可以启动。
- `GET /v1/ping/` 正常。
- 非法请求返回稳定错误。
- backend 不可用时返回稳定错误。
- LLM 失败时 add-memory 错误路径正确。
- client 断开时 command 能清理。
- timeout 会终止 active command。
- bootstrap gate 在 PG-only 场景下可正常工作。
- 新测试已覆盖：
  - command lifecycle
  - LlmProxy flow
  - state transition
  - CoR
  - add-memory happy path
  - add-memory failure path
  - bootstrap path
