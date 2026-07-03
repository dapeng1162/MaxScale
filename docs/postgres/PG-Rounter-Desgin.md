# MaxScale for PostgreSQL Router Design

本文档说明 MaxScale for PostgreSQL 的整体设计，重点覆盖 PostgreSQL 协议接入、`pgreadwritesplit` 读写分离、负载均衡、连接复用、高可用、管控配置、监控与测试设计。

文档依据当前仓库中的设计分析、官方文档和源码整理，主要参考：

- `docs/analysis/mxs_core_framework.md`
- `docs/analysis/filters_analysis.md`
- `docs/analysis/monitors_analysis.md`
- `docs/postgres/pg_protocol_analysis.md`
- `docs/postgres/pg_routing_decision_reference.md`
- `docs/postgres/pg_extended_query_combinations.md`
- `docs/postgres/pg_system_catalog_analysis.md`
- `Documentation/Getting-Started/Configuration-Guide.md`
- `Documentation/REST-API/API.md`
- `Documentation/Monitors/PostgreSQL-Monitor.md`
- `Development/pgreadwritesplit-testing.md`
- `server/modules/protocol/Postgres/`
- `server/modules/parser_plugin/pp_pg_query/`
- `server/modules/routing/pgreadwritesplit/`
- `server/modules/monitor/pgmon/`

所有图片统一使用白底、蓝色数据流、绿色控制流、琥珀色监控/告警的技术图风格，图片文件位于 `docs/postgres/imgs/`。

## 功能介绍

MaxScale for PostgreSQL 是 MaxScale 在 PostgreSQL 协议栈上的代理能力组合。它把多个 PostgreSQL 后端包装为一个统一入口，对客户端暴露 PostgreSQL 协议 Listener，并在内部通过协议模块、Parser、Filter Chain、Router、Monitor 和后端连接抽象完成请求处理。

![功能概览](imgs/feature-overview.svg)

核心能力如下：

| 能力 | 当前状态 | 说明 |
| --- | --- | --- |
| PostgreSQL 协议代理 | 已实现 | `server/modules/protocol/Postgres/` 处理 Startup、认证、前后端消息编解码、`ReadyForQuery` 事务状态。 |
| 读写分离 | 已实现 | `pgreadwritesplit` 根据 SQL 类型、事务状态、临时表、会话写入和后端状态选择主库、从库或所有已用后端。 |
| PostgreSQL 原生 Parser | 已实现 | `pp_pg_query` 使用 `libpg_query` 解析 PostgreSQL AST，提取语句类型、表名、函数名和系统对象信息。 |
| Extended Query 支持 | 已实现 | Parse/Bind/Execute/Describe/Close/Flush/Sync 通过状态机处理，维护 statement 和 portal 到后端的映射。 |
| Prepared Statement 自动重放 | 已实现 | `reuse_ps=true` 时缓存命名 Parse/Bind 包，后端切换时 replay，并隐藏内部 replay 的完成响应。 |
| Session 状态同步 | 已实现 | `SET`、`LISTEN`、`PREPARE` 等 session write 会广播到已使用后端，并保存历史以同步新建后端连接。 |
| COPY 子协议 | 已实现 | 收到 CopyIn/CopyOut 后进入 COPY mode，后续 CopyData/CopyDone/CopyFail 固定隧道到同一后端。 |
| 后端角色识别 | 已实现 | `pgmon` 当前通过 `SELECT pg_is_in_recovery()::int` 区分 primary/replica，并更新 server 状态位。 |
| MaxScale 自身高可用 | 部署能力 | MaxScale 自身无业务状态，可多实例挂在 ELB 后；实例故障由外部 HA 编排替换。 |
| 后端 PG 高可用 | 集成能力 | 后端提升、重建、复制修复由 PostgreSQL 集群工具完成；MaxScale 通过 monitor/server 状态消费拓扑结果。 |
| 管控配置 | 已实现 | 支持配置文件、REST API、MaxCtrl；运行时变更可持久化到 persistdir。 |

## 部署架构

典型部署是应用通过 ELB/SLB 访问多个 MaxScale 节点，MaxScale 再访问 PostgreSQL primary 和 replicas。数据流只经过业务端口，控制流由部署平台、HA、资源管理、监控系统和 MaxScale REST API/MaxCtrl 组成。

![部署架构](imgs/deployment-architecture.svg)

推荐部署原则：

- MaxScale 自身按无状态服务部署，实例数不少于 2 个，前置 ELB/SLB 做健康检查和流量分配。
- 每个 MaxScale 实例使用同一套 server、monitor、service、listener 配置，避免不同实例看到不同的后端拓扑。
- 后端 PostgreSQL 集群由外部 HA 系统负责 primary promotion、replica rebuild、复制修复和 DNS/地址管理。
- `pgmon` 负责健康探测和基于 `pg_is_in_recovery()` 的角色识别，router 消费 server 的 `Master`/`Slave`/`Running`/`Maintenance` 等状态位。
- 运维面通过 REST API 或 MaxCtrl 管理 server、service、listener、monitor、drain、maintenance 等资源。

一个最小配置示例：

```ini
[maxscale]
threads=auto
admin_port=8989
admin_auth=true

[PostgreSQL-Monitor]
type=monitor
module=pgmon
servers=pg-primary,pg-replica-1,pg-replica-2
user=maxmon
password=maxpw
monitor_interval=2000ms

[PostgreSQL-Router]
type=service
router=pgreadwritesplit
servers=pg-primary,pg-replica-1,pg-replica-2
user=app_user
password=app_pw
master_accept_reads=false
slave_selection_criteria=least_current_operations

[PostgreSQL-Listener]
type=listener
service=PostgreSQL-Router
protocol=PostgreSQL
port=4008

[pg-primary]
type=server
address=10.0.0.10
port=5432

[pg-replica-1]
type=server
address=10.0.0.11
port=5432

[pg-replica-2]
type=server
address=10.0.0.12
port=5432
```

## 软件架构

### 模块划分

MaxScale 的 PostgreSQL 能力不是单个模块，而是 Core 加多类插件协作的结果。

![软件模块架构](imgs/module-architecture.svg)

| 层次 | 组件 | 关键路径 | 职责 |
| --- | --- | --- | --- |
| Core | MainWorker / RoutingWorker / DCB / Session / Service / Listener / Backend | `server/core/`, `include/maxscale/` | 进程生命周期、事件循环、连接抽象、会话管理、配置装配、后端目标管理。 |
| Protocol | PostgreSQL protocol | `server/modules/protocol/Postgres/` | PostgreSQL packet 读写、Startup、认证、错误包、查询包、`ReadyForQuery` 状态。 |
| Authenticator | PG authenticators | `server/modules/protocol/Postgres/authenticators/` | trust、password、SCRAM-SHA-256 等认证流程。 |
| Parser | `pp_pg_query` | `server/modules/parser_plugin/pp_pg_query/` | 基于 `libpg_query` 解析 AST，返回 `TYPE_READ`、`TYPE_WRITE`、事务类型、表名、函数名。 |
| Router | `pgreadwritesplit` | `server/modules/routing/pgreadwritesplit/` | 读写分离、事务跟踪、扩展查询状态机、PS cache、后端选择、错误处理。 |
| Monitor | `pgmon` | `server/modules/monitor/pgmon/` | 后端连通性检测、版本信息、基于 `pg_is_in_recovery()` 的角色状态更新。 |
| Filter | cache、qlafilter、masking、rewritefilter、regexfilter、tee、throttle、hintfilter 等 | `server/modules/filter/` | 在 Protocol 和 Router 之间记录、重写、脱敏、复制或限制请求/响应。 |
| 管控 | REST API / MaxCtrl / MaxGUI | `Documentation/REST-API/`, `maxctrl/`, `maxgui/` | 运行时配置、资源关系维护、状态查询和诊断。 |

### 数据流转图

请求从客户端进入 Listener 后，由 PostgreSQL 协议模块解析为 `GWBUF`。Filter Chain 可对请求做日志、重写、缓存或拦截。随后 `pgreadwritesplit` 调用 Parser 分类 SQL，结合事务状态、临时表、session 状态和 monitor 更新的 server 状态选择后端。

![数据流转图](imgs/data-flow.svg)

下行路径：

1. Client 发送 PostgreSQL 协议消息。
2. Listener 接收连接并绑定到某个 Service。
3. PostgreSQL Protocol 读取 packet，抽取 SQL 或协议消息类型。
4. Filter Chain 按配置顺序处理请求。
5. `PgQueryClassifier` 调用 parser 获取 type mask、表名、函数名和操作类型。
6. `PgRWSplitSession` 按规则选择 `TARGET_MASTER`、`TARGET_SLAVE` 或 `TARGET_ALL`。
7. `BackendManager` 选择具体 `PgBackend`，必要时建立连接并 replay session 状态。
8. 后端响应沿原路径返回，Protocol 更新 `Reply` 中的事务状态，Router 再更新 `PgTrxTracker`。

### 高性能 epoll 框架

MaxScale Core 采用事件驱动加固定数量 worker 的模型，不为每个连接创建独立线程。`RoutingWorker` 管理本线程的 epoll 事件循环，以及绑定在该 worker 上的客户端 DCB、后端 DCB、Session、RouterSession 和 FilterSession。

![高性能 epoll 框架](imgs/epoll-framework.svg)

这个模型带来的好处：

- 连接数增长时不会线性增加线程数量。
- 每个 worker 拥有局部对象和事件循环，减少跨线程同步。
- DCB 统一封装 socket、TLS、缓冲区和协议对象，Protocol 与 Router 不直接操作 fd。
- Parser、配置快照、统计等可以在 worker local 维度缓存和更新。
- MainWorker 负责系统级协调，RoutingWorker 负责实际数据面处理。

## 核心技术要点

### 1. 读写分离

#### Parser

PostgreSQL Parser 位于 `server/modules/parser_plugin/pp_pg_query/`，核心实现是 `pp_pg_query.cc`。它使用 PostgreSQL 原生解析库 `libpg_query`：

```cpp
PgQueryInternalParsetreeAndError result =
    pg_query_raw_parse(string{sql}.c_str(), PG_QUERY_PARSE_DEFAULT);
```

解析结果以 AST 的形式遍历，主要提取以下信息：

- 语句类型：`SelectStmt`、`InsertStmt`、`UpdateStmt`、`DeleteStmt`、`TransactionStmt`、`CopyStmt`、`ExplainStmt` 等。
- 路由 type mask：`TYPE_READ`、`TYPE_WRITE`、`TYPE_SESSION_WRITE`、`TYPE_BEGIN_TRX`、`TYPE_COMMIT`、`TYPE_ROLLBACK`、`TYPE_CREATE_TMP_TABLE`。
- 表名：通过 AST 中的 `RangeVar`、DML target relation、CTE、JOIN、DROP object 等节点收集。
- 函数名：通过 `FuncCall` 节点收集，写函数黑名单会把语句标记为写。
- 系统对象：`pg_sys_catalog` 对 PostgreSQL 系统表和带副作用函数做识别。

当前实现采取保守策略：

- 涉及系统 catalog 表的查询标记为写，路由到主库。
- `nextval()`、`setval()`、`pg_stat_reset()`、`pg_promote()`、`pg_advisory_lock()` 等带副作用函数标记为写。
- 未识别或无法安全分类的请求默认走主库。

#### 核心路由逻辑

`pgreadwritesplit` 的路由决策由 `RuleChain` 完成，关键代码位于 `pgrwsplit_rules.cc` 和 `pgrwsplitsession.cc`。

![读写分离路由决策](imgs/routing-decision.svg)

规则顺序如下：

| 优先级 | 规则 | 行为 |
| --- | --- | --- |
| 最高 | `LockToMasterRule` | 如果会话已锁主库，直接路由主库并停止后续规则。 |
| 高 | `TemporaryTableRule` | 如果查询引用本会话创建的临时表，路由主库。 |
| 中 | `TransactionStateRule` | 如果处于读写事务，读请求也保持主库；只读事务记录状态，后续由查询类型继续决策。 |
| 低 | `QueryTypeRule` | 事务命令走主库，写请求走主库，session write 广播到所有已用后端，读请求走从库。 |
| 默认 | fallback | 没有任何规则命中时走主库。 |

核心目标类型：

- `TARGET_MASTER`: 发送到 primary。
- `TARGET_SLAVE`: 发送到 replica。
- `TARGET_ALL`: 广播到当前 session 已使用的所有后端，主要用于会话状态命令。

典型路由行为：

| SQL/协议场景 | 路由目标 | 原因 |
| --- | --- | --- |
| `SELECT * FROM t` | 从库 | 普通只读查询。 |
| `INSERT/UPDATE/DELETE/MERGE/CALL/DO/VACUUM` | 主库 | 写入或可能有副作用。 |
| `BEGIN/COMMIT/ROLLBACK` | 主库 | 显式事务控制需要保守处理。 |
| 读写事务中的 SELECT | 主库 | 保持事务一致性。 |
| `CREATE TEMP TABLE` 后访问该临时表 | 主库 | 临时表是 session-local 对象。 |
| `SET application_name=...` | 所有已用后端 | 会话状态必须同步。 |
| `SELECT nextval('seq')` | 主库 | SELECT 内含带写副作用函数。 |
| 未知或解析失败 | 主库 | 保守策略，避免写入误路由。 |

#### PG Extended Query 的处理

PostgreSQL Extended Query 协议把一次 SQL 执行拆成 Parse、Bind、Describe、Execute、Sync 等消息。Prepared statement 和 portal 都是后端会话局部对象，因此代理必须维护它们与后端连接之间的映射。

![Extended Query 状态机](imgs/extended-query-state.svg)

`ExtQueryStateMachine` 维护以下状态：

- `IDLE`: 当前没有 active extended query batch。
- `IN_EXTENDED_QUERY`: Parse/Bind/Execute 序列进行中，batch 被 pin 到某个后端。
- `stmt_name -> backend`: 命名 statement 所在后端。
- `portal_name -> backend`: 命名 portal 所在后端。
- PS Cache: 命名 Parse packet、Bind packet、原始 route target。
- Replay State: 跟踪内部 replay 产生的 ParseComplete/BindComplete，并在响应回客户端前抑制。

主要规则：

- `Parse`: 抽取 SQL 分类并选择后端；命名 statement 记录映射；开启 batch pin。
- `Bind`: 根据 statement 映射找后端；必要时 replay Parse；记录 portal 映射。
- `Execute`: 根据 portal 映射找后端；必要时 replay Parse + Bind。
- `Describe`: 按 statement 或 portal 映射查找后端。
- `Close`: 删除 statement 或 portal 映射，并转发到当前 pinned 后端或主库。
- `Flush`/`Sync`: 发送到 pinned 后端；`Sync` 不立即清状态，等待 `ReadyForQuery` 后 batch 完成。
- COPY: 一旦收到 `CopyInResponse` 或 `CopyOutResponse`，后续 CopyData/CopyDone/CopyFail 固定隧道到同一后端。

### 2. 负载均衡

当前 PostgreSQL router 的从库选择由 `slave_selection_criteria` 决定，支持两种算法：

| 算法 | 参数值 | 选择依据 | 适用场景 |
| --- | --- | --- | --- |
| 最少当前操作 | `least_current_operations` | `target()->stats().n_current_ops()` | 默认策略，适合按瞬时执行压力分摊读请求。 |
| 最少 router 连接 | `least_router_connections` | `target()->stats().n_current_conns()` | 适合让新读连接尽量分散到连接更少的 replica。 |

选择流程：

1. 遍历所有后端。
2. 调用 `backend->recover()` 尝试从 fatal/closed 状态恢复。
3. 只保留 `backend->is_slave()` 且 `backend->can_connect()` 的候选。
4. 如果候选为空且 `master_accept_reads=true`，读请求回退主库。
5. 如果候选为空且 `master_accept_reads=false`，路由失败。
6. 对候选执行配置的选择函数，返回分数最低的 replica。

与 MySQL `readwritesplit` 相比，当前 PG router 暂未实现 `least_behind_master`、`least_global_connections`、`adaptive_routing` 等更多策略。设计上应优先保证 PostgreSQL 语义正确，再扩展复制延迟感知和自适应路由。

### 3. 连接池

MaxScale 的后端连接由 Core 的 Endpoint/Backend 抽象管理，`pgreadwritesplit` 在会话内用 `PgBackend` 包装每个后端 endpoint。

![连接池设计](imgs/connection-pool.svg)

关键点：

- `BackendManager::initialize()` 为 service 的每个 endpoint 创建一个 `PgBackend` wrapper。
- `lazy_connect=false` 时，session 初始化阶段连接主库；`lazy_connect=true` 时延迟到第一次需要该后端时再连接。
- `prepare_backend()` 在连接后调用 `replay_session_commands()`，把历史 session write 同步到新连接。
- `endpointConnReleased()` 用于连接释放回调，后端连接可回到 Core 的 Endpoint/连接池体系。
- PS Cache replay 解决命名 prepared statement 或 portal 迁移到新后端的问题。
- COPY、临时表、读写事务等会把请求固定到特定后端，避免跨连接破坏 PostgreSQL 会话语义。

连接池设计中需要特别关注会话状态：

| 状态类型 | 处理方式 |
| --- | --- |
| `SET`、`LISTEN`、`UNLISTEN`、`PREPARE` 等 session write | 广播到所有已用后端，并保存历史，供后续连接 replay。 |
| Named prepared statement | 通过 PS Cache 保存 Parse 包，必要时 replay 到目标后端。 |
| Portal | 通过 portal cache 保存 Bind 包，必要时 replay Parse + Bind。 |
| 临时表 | 记录临时表名，引用临时表时锁主库。 |
| COPY | 进入 COPY mode，所有子协议消息固定隧道到 COPY 后端。 |

### 4. 高可用

#### MaxScale 自身高可用

MaxScale 自身不保存业务数据，不参与 PostgreSQL WAL 或复制协议，因此可作为无状态代理水平部署：

1. 在同一 VPC 内部署至少两个 MaxScale 实例。
2. 前置 ELB/SLB，用 PostgreSQL Listener 端口和 REST API 健康接口做探活。
3. 实例异常时由云平台或编排系统重新拉起实例，并重新挂回 ELB/SLB。
4. 配置通过镜像、配置中心或持久化配置同步，确保所有实例看到一致的 backend 列表和 monitor 配置。

需要注意：

- 客户端长连接在 MaxScale 实例故障时会断开，需要客户端连接池重连。
- MaxScale 不共享 session 状态，故障实例上的事务、prepared statement、临时表不会迁移到其他 MaxScale 实例。
- 多实例前面应使用四层负载均衡，避免七层 HTTP 语义影响 PostgreSQL 协议。

#### 后端 DB 高可用

后端 PostgreSQL HA 分为两个层面：

- 拓扑事实：`pgmon` 连接后端并查询 `pg_is_in_recovery()`，将 primary 标记为 `Master`，replica 标记为 `Slave`。
- 集群动作：primary promotion、replica rejoin、WAL/slot 管理、数据重建由 PostgreSQL HA 工具或云数据库平台完成。

设计边界：

- `pgreadwritesplit` 消费 server 状态，不直接执行 PostgreSQL promotion。
- 当主库连接失败时，`master_reconnection=true` 允许 router 在剩余后端中寻找新的 `Master` 状态后端。
- 在没有新主库状态前，写请求应失败而不是误发到 replica。
- 从库故障时，候选列表会排除不可连接后端；读请求可按 `master_accept_reads` 决定是否回退主库。

### 5. 高级功能

#### 事务拆分

事务拆分的目标是在不破坏 PostgreSQL 事务语义的前提下，把读负载尽量放到 replica。设计上可分为三层：

| 层级 | 策略 | 说明 |
| --- | --- | --- |
| 保守策略 | 显式事务固定主库 | 所有 `BEGIN` 后的语句到 `COMMIT/ROLLBACK` 前都走主库，语义最安全。 |
| 只读事务优化 | `BEGIN READ ONLY` 可固定到某个 replica | 必须确保 BEGIN、后续 SELECT、COMMIT/ROLLBACK 都在同一个 replica 后端连接上。 |
| 自动事务拆分 | autocommit 下单语句独立路由 | 每条 autocommit SELECT 可重新选择 replica，写语句走主库。 |

当前实现已经具备事务状态跟踪和只读事务标记能力：`PgTrxTracker` 维护 `trx_open`、`trx_read_only`、`trx_failed`，并从 PostgreSQL `ReadyForQuery` 的 `I/T/E` 状态更新。现有集成测试重点验证读写事务保持主库。若要扩大只读事务拆分能力，必须补充端到端测试，验证 `BEGIN READ ONLY` 到结束命令之间不会跨后端。

#### 会话一致性

会话一致性解决的问题是：同一个客户端 session 在多个后端连接之间切换时，所有后端看到的 session state 必须一致。

当前已有机制：

- session write 广播：`SET`、`LISTEN`、`UNLISTEN`、`PREPARE`、`DEALLOCATE` 等会话状态命令广播到当前已使用后端。
- history replay：后续新建后端连接时 replay 最近的 session command history。
- PS Cache replay：命名 prepared statement 和 portal 在后端切换时自动 replay。
- 临时表保护：访问 session 临时表时固定主库。
- COPY pin：COPY 期间固定后端。

仍需明确的边界：

- PostgreSQL 没有 MySQL GTID 式的通用 causal read 机制，读写一致性主要依赖主从复制延迟和业务读写路径选择。
- 跨 MaxScale 实例不共享 session state，连接漂移后必须由客户端重新建立会话。
- 对 advisory lock、sequence、`nextval()`、`set_config()` 等有副作用函数，Parser 已按写函数黑名单保守路由。

### 6. 管控配置

#### 配置方式

MaxScale 配置由一组对象组成：

| 对象 | 配置段 | 作用 |
| --- | --- | --- |
| global | `[maxscale]` | 线程、日志、REST API、路径、动态配置行为等全局参数。 |
| server | `[server-name]` | 一个 PostgreSQL 后端地址和端口。 |
| monitor | `[monitor-name]` | 后端健康、角色和状态探测。 |
| service | `[service-name]` | 装配 router、server、filter、用户等，对客户端呈现为一个逻辑数据库服务。 |
| listener | `[listener-name]` | 把端口或 socket 暴露给客户端，并绑定到 service。 |
| filter | `[filter-name]` | 请求/响应链上的日志、缓存、脱敏、重写、复制、限流等插件。 |
| router | service 的 `router=` 参数 | `pgreadwritesplit` 没有独立配置段，由 service 引用。 |

两种配置方式：

- 文件配置：`/etc/maxscale.cnf` 和 `maxscale.cnf.d/*.cnf`，适合镜像、GitOps 和不可变部署。
- API 配置：REST API、MaxCtrl、MaxGUI，适合运行时调整。默认情况下运行时变更可持久化到 `persistdir`，后续启动时覆盖静态配置中的同名对象。

终端映射关系：

| 操作 | MaxCtrl 示例 | REST 资源 |
| --- | --- | --- |
| 查看 server | `maxctrl list servers` | `GET /v1/servers` |
| 查看 service | `maxctrl show service PostgreSQL-Router` | `GET /v1/services/PostgreSQL-Router` |
| 创建 server | `maxctrl create server pg-replica-3 10.0.0.13 5432` | `POST /v1/servers` |
| 修改 service 参数 | `maxctrl alter service PostgreSQL-Router master_accept_reads=true` | `PATCH /v1/services/{id}` |
| 关联 service 和 server | `maxctrl link service PostgreSQL-Router pg-replica-3` | `PATCH /v1/services/{id}/relationships/servers` |
| 设置维护 | `maxctrl set server pg-replica-1 maintenance` | `PATCH /v1/servers/{id}` |

#### 管控操作

代理实例创建：

1. 创建 PostgreSQL backend server 对象。
2. 创建 `pgmon` monitor 并绑定 server。
3. 创建 `pgreadwritesplit` service 并绑定 server。
4. 创建 PostgreSQL listener 并绑定 service。
5. 通过 `psql -h <maxscale> -p <listener-port>` 验证连接。
6. 通过 `maxctrl list servers` 和 REST API 验证 primary/replica 状态。

增加后端节点：

1. 先在 PostgreSQL 层面创建并追平新的 replica。
2. 创建 MaxScale server 对象。
3. 将 server 加入 monitor。
4. 等待 `pgmon` 标记为 `Running, Slave`。
5. 将 server link 到 `PostgreSQL-Router` service。
6. 观察读流量和错误率。

主从切换：

1. 在 PostgreSQL HA 系统中完成 promotion 或 switchover。
2. 等待原主库降级、新主库升为 primary，并保证复制关系稳定。
3. `pgmon` 下一轮检测后更新 `Master`/`Slave` 状态。
4. 确认 `maxctrl list servers` 中只有一个可写主库。
5. 写流量恢复到新主库；旧连接失败时由客户端或连接池重连。

后端节点升级：

推荐先加后减，避免整个集群能力下降：

1. 新增或恢复一个同版本 replica，加入 MaxScale 并确认可读。
2. 对待升级节点设置 `drain` 或从 service 关系中移除，停止新连接进入。
3. 等待连接排空后设置 `maintenance`。
4. 完成 PostgreSQL 升级、重启和复制追平。
5. 取消 maintenance，重新加入 monitor 和 service。
6. 按同样方式滚动升级下一台。

### 7. 监控设计

监控由三部分组成：

- 数据面统计：service/router/session/server 的连接、请求、bytes、耗时、错误。
- 控制面状态：server `Running`、`Master`、`Slave`、`Maintenance`、`Draining`、认证错误和 ping。
- 外部指标面：ELB、容器/VM、PostgreSQL、MaxScale REST API、外部 Prometheus exporter/采集器。

![监控与指标](imgs/monitoring-metrics.svg)

建议指标：

| 指标 | 维度 | 说明 |
| --- | --- | --- |
| QPS | service、target、SQL 类型 | 总请求数、主库请求数、从库请求数、广播请求数。 |
| bytes per sends/receives | frontend/backend、worker、server | 前后端网络吞吐。 |
| 前端 RT | listener、service、client app | 客户端视角请求耗时。 |
| 后端 RT | server、route target、SQL 类型 | MaxScale 到 PostgreSQL 的执行耗时。 |
| CPU/Mem | MaxScale instance、worker | 容量规划和异常排查。 |
| server state | server、monitor | Running/Master/Slave/Maintenance/Draining/Auth Error。 |
| routing errors | service、server、target | 无主库、无从库、后端连接失败、replay 失败。 |
| session state | service、worker | 当前 session、活跃连接、连接池占用、COPY mode、PS replay。 |

`pgreadwritesplit` 当前 diagnostics 已暴露以下 router 统计：

- `sessions`
- `queries`
- `master_queries`
- `slave_queries`
- `all_queries`

建议在平台侧把这些统计转换为速率，并与 PostgreSQL 自身的 `pg_stat_activity`、`pg_stat_database`、系统 CPU/memory、ELB target health 一起展示。

## 现有测试设计

### 单元测试

单元测试集中在 `server/modules/routing/pgreadwritesplit/test/` 和 `server/modules/parser_plugin/pp_pg_query/test/`。

| 测试 | 覆盖范围 |
| --- | --- |
| `pgreadwritesplit_rules` | 路由规则链，包含锁主库、临时表、事务状态、读写语句、session write、默认主库。 |
| `pgqueryclassifier` | Query/Parse 分类、读写类型判断、事务命令、临时表、系统函数/系统表相关分类。 |
| `pgtrxtracker` | `ReadyForQuery` 的 `I/T/E` 状态、手工 begin/commit/rollback、读写/只读事务状态。 |
| `backend_selection` | 配置值、从库选择函数、master fallback 相关逻辑。 |
| `tokenparser` | `EXPLAIN_LAST_ROUTE` 和 `ENABLE_EXPLAIN_ROUTE` 的轻量 token parser。 |
| `synthetic_response` | explain/set 等内部合成响应和事务状态字节。 |
| `ps_cache_manager` | `ExtQueryStateMachine`、PS cache、portal cache、replay state。 |
| `test_pg_sys_catalog` | PostgreSQL 系统表和写函数分类表。 |

常用命令：

```bash
make -j8 -C .build \
  test_pgrwsplit_rules \
  test_pgqueryclassifier \
  test_pgtrxtracker \
  test_backend_selection \
  test_tokenparser \
  test_synthetic_response \
  test_ps_cache_manager \
  test_pg_sys_catalog

ctest --test-dir .build \
  -R "pgreadwritesplit_rules|pgqueryclassifier|pgtrxtracker|backend_selection|tokenparser|synthetic_response|ps_cache_manager|test_pg_sys_catalog" \
  -V
```

### 集成测试

PostgreSQL 相关系统测试在 `system-test/CMakeLists.txt` 中注册，测试环境和手工流程见 `Development/pgreadwritesplit-testing.md`。

| 测试 | 覆盖范围 |
| --- | --- |
| `pg_rwsplit_basic` | 基础连接、读写分离、事务处理、主从路由。 |
| `pg_rwsplit_explain_last_route` | explain route 开关、最近一次路由 JSON、决策日志、事务状态字段。 |
| `pg_rwsplit_master_failure` | 主库不可用、后端错误和 master reconnection 行为。 |
| `pg_rwsplit_session_cmd` | session command 广播、历史 replay、后端状态同步。 |
| `pg_rwsplit_extended_query` | Parse/Bind/Execute、扩展查询事务场景、后端 pin。 |
| `pg_rwsplit_ps_cache_replay` | 命名 prepared statement cache 和自动 replay。 |
| `pg_rwsplit_copy` | COPY 子协议固定后端、CopyData/CopyDone/CopyFail 隧道。 |

最小必跑：

```bash
ctest --test-dir .build -R pg_rwsplit_basic -V
```

扩展回归：

```bash
ctest --test-dir .build \
  -R "pg_rwsplit_basic|pg_rwsplit_explain_last_route|pg_rwsplit_master_failure|pg_rwsplit_session_cmd|pg_rwsplit_extended_query|pg_rwsplit_ps_cache_replay|pg_rwsplit_copy" \
  -V
```

运行态验证：

```bash
pg_isready -h 127.0.0.1 -p 5432
pg_isready -h 127.0.0.1 -p 5433

cd /workspaces/run/mxs
./bin/maxscale -f conf/pg.conf --nodaemon

pg_isready -h 127.0.0.1 -p 4008
psql -h 127.0.0.1 -p 4008 -U test -d test
```

验证 SQL：

```sql
SELECT pg_is_in_recovery();
CREATE TABLE pg_rwsplit_doc_test(id int primary key, data text);
INSERT INTO pg_rwsplit_doc_test VALUES (1, 'ok');
SELECT * FROM pg_rwsplit_doc_test;
DROP TABLE pg_rwsplit_doc_test;
```
