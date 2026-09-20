# MaxScale mem0 平台（mem0 分支）

本分支在 MariaDB MaxScale 之上实现了一个 **mem0 记忆平台**：对外提供 mem0
platform 兼容的 HTTPS REST API，`MemoryClient` SDK 可直连；对内以 native
进程方式运行原生 mem0 Python 代码，数据落入 PostgreSQL，按 API key 做多租户
隔离与分片路由。

本文说明整体架构、功能清单与配置方法。更详细的专项文档见文末索引。

## 1. 架构

### 1.1 总体链路

```text
MemoryClient / HTTPS client
  -> mem0protocol listener（TLS，HTTP 解析 + token 格式校验）
  -> filter 链
  -> mem0wrap router（拓扑路由决策 + 租户上下文构造）
  -> BackendPool（service 级 Python worker 进程池）
  -> Python mem0 worker（vendored mem0 2.0.1 + 自定义 PG storage adapter）
  -> PostgreSQL（worker 直连，不经 MaxScale 做 DB proxy）
```

请求/响应在 MaxScale 内部以结构化 `RequestEnvelope`/`ResponseEnvelope`
（method/path/query/headers/body/api_key_hash/request_id）挂在
`GWBUF::ProtocolInfo` 上传递，protocol 层与 router 层不重复解析 HTTP。

### 1.2 组件

| 组件 | 位置 | 职责 |
|------|------|------|
| mem0protocol | `server/modules/protocol/Mem0/` | 客户端协议模块：HTTP/1.1 解析、body/header 大小限制、API key token 格式校验、keep-alive 连接 token 一致性、envelope 封包。**强制 TLS**。 |
| mem0wrap | `server/modules/routing/mem0wrap/` | 路由模块：token→shard→唯一 running master 的路由决策、租户 schema/role 推导、Python worker 生命周期管理、诊断统计。 |
| shardtopology | `server/modules/routing/shardtopology/` | 公共拓扑模块：拓扑解析/校验与 `select_route()` 选路，mem0wrap 与 simple-sharding 复用。 |
| BackendPool | `mem0wrap_backend_pool.*` | worker 进程池：同 endpoint idle 优先复用 → 容量内新建 → 回收其它 endpoint 最老 idle → 池满 503。 |
| Python worker | `server/modules/routing/mem0wrap/script/` | 独立子进程，运行 mem0 原生 workflow（事实抽取、LLM、embedding、向量检索），通过 IPC 与 router 通信。 |
| maxscale::ipc | `server/core/ipc.cc` | core 私有 IPC：non-blocking close-on-exec socketpair + length-prefixed frame，router 与 worker 间 10 种帧（HELLO/READY/SET_CONTEXT/CLIENT_REQUEST/... ），payload 为 JSON。 |
| OTel | `server/core/otel.cc` | 可选全链路追踪（`WITH_OPENTELEMETRY=ON`），W3C traceparent 跨进程传播；无 SDK 时降级为上下文透传。 |

### 1.3 关键设计决策

- **为什么 native 进程**：mem0 业务逻辑（LLM 调用、embedding、向量检索）用
  C++ 复刻代价高且需跟随上游演进；直接运行原生 Python 源码保持 platform
  行为兼容，MaxScale 只做协议接入、filter、路由与后端生命周期管理。
  旧的 C++ 复刻方案（mem0 router + 通用 HTTP protocol）已整体移除。
- **认证模型**：API key 由外部控制面生成（HMAC-SHA256 + database_id），
  MaxScale 只校验 token 格式、按拓扑映射路由；不生成 key、不存原始
  `sk-*`、不查 catalog。
- **多租户隔离**：一个 API key 对应一个 PG database 内的租户，按
  `tenant_schema=user_<database_id>` + `tenant_role=mem0_tenant_<database_id>`
  做 schema/行级隔离；worker 在每个请求事务内 `SET LOCAL ROLE` +
  `search_path` 切换租户。

## 2. 功能

### 2.1 REST API（mem0 platform 兼容）

由 Python worker 的 `MaxScaleMem0Runtime` 实现（v1/v2/v3 多版本）：

- `GET /v1/ping/` 健康检查
- `POST /v1|/v3 /memories/`、`POST .../memories/add/` 添加记忆
- `POST /v2/memories/` 获取全部记忆（get_all）
- `POST /v1|/v2|/v3 /memories/search/` 搜索记忆
- `GET/PUT/DELETE /v1|/v3 /memories/{id}/` 单条记忆读写删
- `GET .../history/` 记忆历史
- `GET /v1/entities/`、`DELETE /v2/entities/{type}/{name}/` 实体管理
- `/reset/` 系列重置

### 2.2 平台能力

- **分片拓扑**：API key hash → shard → PG 主从组 → 物理 database 的映射；
  支持静态 include 段与运行时 JSON 更新（更新校验失败保留旧快照）；
  shard 必须恰好一个 Running+Master，否则 503。
- **后端进程池**：容量/队列/idle 超时/请求超时均可配；失败自动替换、
  复用前健康检查、shutdown drain；池满立即 `503 backend_pool_full`。
- **可观测**：
  - `GET /v1/services/<svc>` 的 `router_diagnostics`：mode、
    topology_generation、backend_pool 统计、按 `api_type × tenant ×
    shard_id` 维度的请求统计
  - `GET /v1/maxscale/modules/mem0wrap/topology?<svc>`：当前拓扑快照
    （只含 hash，不含原始 key）
  - maxctrl `show` 新增 mem0wrap topology 展示字段
  - 可选 OpenTelemetry 全链路追踪
- **A/B 验证**：系统测试支持 mem0 direct 与 MaxScale native 路径对比
  （fake provider + LoCoMo 评测脚本）。

### 2.3 配套 PG 组件（本分支同时提供）

- **pp_pg_query**：基于 libpg_query 的 PostgreSQL SQL 解析器插件
  （`server/modules/parser_plugin/pp_pg_query/`），提供语句分类、表名/
  函数名提取、系统目录写操作识别。
- **pgreadwritesplit**：PostgreSQL 读写分离路由器，规则链路由 +
  ReadyForQuery 事务跟踪 + `explain_last_route` 诊断。
- **simple-sharding**：PostgreSQL 租户分片路由器（会话级绑定），与
  mem0wrap 共享 shardtopology 拓扑格式。

## 3. 如何配置

### 3.1 完整示例

```ini
# PostgreSQL 服务器
[pg1]
type=server
address=127.0.0.1
port=5432
protocol=postgres

[pg2]
type=server
address=127.0.0.1
port=5433
protocol=postgres

# 监控（mem0wrap 依赖 Running+Master 角色判定）
[Mem0wrap-Monitor]
type=monitor
module=pgmon
servers=pg1,pg2
user=test
password=test
monitor_interval=500ms

# 分片拓扑（include 段）：servers + 物理库 + 租户 key hash 列表
[Mem0wrap-Shard1]
type=include
servers=pg1,pg2
database=mem0_shard1
key_hashes=hmac-sha256:aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa-tenant0000000001

# mem0wrap 服务
[Mem0wrap-Service]
type=service
router=mem0wrap
topology=Mem0wrap-Shard1
user=maxscale_service_user
password=maxscale_service_password
backend_user=mem0_broker
backend_password=mem0_broker_password
worker_python=python3
llm_base_url=https://provider.example.com/v1
llm_api_key=provider-key
llm_model=chat-model
embedding_base_url=https://provider.example.com/v1
embedding_api_key=provider-key
embedding_model=embedding-model
embedding_dimensions=1536

# 客户端监听（强制 TLS）
[Mem0wrap-Listener]
type=listener
service=Mem0wrap-Service
protocol=mem0protocol
port=8443
ssl=true
ssl_key=/etc/maxscale/mxs.key
ssl_cert=/etc/maxscale/mxs.crt
```

### 3.2 mem0wrap 主要参数

| 参数 | 默认 | 说明 |
|------|------|------|
| `topology` | — | include 段 CSV 列表或运行时 JSON；每个 shard 含 `servers`、`database`、`key_hashes` |
| `backend_user` / `backend_password` | — | worker 连接 PG 使用的账号 |
| `worker_python` / `worker_script` / `mem0_source_dir` | python3 / 内置 | Python 解释器、worker 入口脚本、mem0 源码目录 |
| `llm_base_url` / `llm_api_key` / `llm_model` | — | LLM provider 配置，下发给 worker |
| `embedding_base_url` / `embedding_api_key` / `embedding_model` / `embedding_dimensions` | 1536 | embedding provider 配置 |
| `enable_graph` | false | 启用 mem0 graph 存储 |
| `backend_pool_max_queue` | 128 | 池等待队列上限 |
| `backend_pool_max_backends_per_endpoint` | 50 | 单 endpoint worker 上限 |
| `backend_pool_max_backends` | 200 | 池总容量 |
| `backend_pool_idle_timeout` | 300s | idle worker 回收超时 |
| `backend_request_timeout` | 120s | 单请求超时 |

mem0protocol 参数（listener 上以 `mem0protocol.` 前缀）：
`max_body_size`(16Mi)、`max_header_size`(64Ki)、
`api_key_hash_max_length`(512)。

### 3.3 API key 与租户准备

每个请求必须带 `Authorization` 头：

```text
Authorization: Token hmac-sha256:<64位小写hex>-<16位database_id>
```

- key 的生成、HMAC 计算、shard 分配、租户引导均由**外部控制面**完成，
  MaxScale 只校验格式并按拓扑路由
- 每个 key hash 推导租户：`tenant_schema=user_<database_id>`、
  `tenant_role=mem0_tenant_<database_id>`，worker 在事务内执行：

```sql
SET LOCAL ROLE "mem0_tenant_<database_id>";
SELECT set_config('search_path', '"user_<database_id>", extensions', true);
```

- 租户 schema 和 role 必须在流量到达前建好；同一 keep-alive 连接上更换
  token 会被拒绝并关闭连接

### 3.4 构建要点

- mem0 源码 vendored 在 `3rd/mem0-2.0.1.tar.gz`（带 sha256 校验与
  `3rd/mem0-2.0.1-maxscale.patch`），由 `cmake/BuildMem0Python.cmake`
  解包、打补丁并随安装打包
- OpenTelemetry 追踪：cmake 加 `-DWITH_OPENTELEMETRY=ON`；运行期可用
  `OTEL_SDK_DISABLED` 等标准环境变量控制
- 本分支 C++ 标准为 C++20；常规构建：

```bash
make -j8 -C .build
ctest --test-dir .build --output-on-failure
```

## 4. 参考文档

- 路由器详细文档：`Documentation/Routers/Mem0wrap.md`
- 协议模块文档：`Documentation/Protocols/Mem0.md`
- 端到端教程：`Documentation/Tutorials/Mem0wrap-Tutorial.md`
- REST API：`Documentation/REST-API/Mem0wrap.md`
- 平台需求与 native 进程设计：`Development/mem0-platform-requirements.md`、
  `Development/mem0-platform-native-process-design.md`
- 架构设计（HTML）：`Development/mem0wrap-platform-architecture-design.html`
- simple-sharding：`Documentation/Routers/Simple-Sharding.md`
- PG 读写分离测试：`Development/pgreadwritesplit-testing.md`
