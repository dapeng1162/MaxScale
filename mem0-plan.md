# MaxScale 上复刻 Mem0 Core 的详细实现方案

## 1. 问题陈述

目标是在 MaxScale 内部复刻 mem0 core 的核心能力，并尽量保持与 mem0 官方生态的 SDK/API 兼容，同时把原来分散在 vector db / graph db / history db 的存储统一收敛到 PostgreSQL：

- vector db：`pgvector`
- graph db：PostgreSQL 图扩展，优先 `Apache AGE`
- history db：PostgreSQL 普通堆表

约束条件：

1. HTTP 协议接入要走 MaxScale 的 `protocol` 框架。
2. mem0 core 的业务逻辑要落在 `router` 框架里。
3. MaxScale 是 epoll + worker 的完全异步框架，不能把 mem0 现有同步逻辑直接搬进 worker 线程。
4. 开发方式要求 TDD，后续实现必须“测试先行”。

---

## 2. 兼容目标与范围

### 2.1 兼容基线

设计以以下代码/测试面作为兼容基线：

- MaxScale 架构分析：`/workspaces/maxscale/docs/analysis/mxs_core_framework.md`
- Mem0 运行逻辑分析：`/workspaces/mem0/mem0-core-execution-analysis.md`
- mem0 Python in-process API：`/workspaces/mem0/mem0/memory/main.py`
- mem0 Python client API：`/workspaces/mem0/mem0/client/main.py`
- mem0 TypeScript client tests：`/workspaces/mem0/mem0-ts/src/client/tests/*.test.ts`
- mem0 OSS 行为测试：`/workspaces/mem0/mem0-ts/src/oss/tests/*.test.ts`
- mem0 Python 行为测试：`/workspaces/mem0/tests/test_memory.py`、`/workspaces/mem0/tests/memory/test_main.py`

### 2.2 一期必须兼容的能力

#### 核心 Memory API

- `add`
- `search`
- `get`
- `get_all`
- `update`
- `delete`
- `delete_all`
- `history`

#### REST API 路由

- `POST /v1/memories/`
- `POST /v2/memories/`
- `POST /v2/memories/search/`
- `GET /v1/memories/{id}/`
- `PUT /v1/memories/{id}/`
- `DELETE /v1/memories/{id}/`
- `DELETE /v1/memories/`
- `GET /v1/memories/{id}/history/`
- `GET /v1/entities/`
- `DELETE /v2/entities/{type}/{name}/`
- `PUT /v1/batch/`
- `DELETE /v1/batch/`
- `GET /v1/ping/`

#### 响应契约

- 以 mem0 `v1.1` 的 `{"results": [...]}` 结构为主
- graph 启用时返回 `{"results": [...], "relations": [...]}` 
- 保持 `user_id / agent_id / run_id / actor_id / role / metadata` 的字段提升规则

### 2.3 二期能力

- `procedural_memory`
- project / webhook / export / feedback 等扩展接口
- 更完整的 cloud API 兼容面
- 更强的 provider 适配能力

### 2.4 非目标

- 首轮不追求复刻 mem0 所有第三方向量库/图库适配器
- 首轮不追求 MaxScale admin REST API 风格复用到业务 API
- 首轮不把所有外部 provider 调用都做成“纯 epoll socket 级实现”

---

## 3. 关键设计结论

### 3.1 MaxScale 侧结论

从 `include/maxscale/protocol2.hh`、`include/maxscale/router.hh`、`server/modules/protocol/Postgres/`、`server/modules/routing/pgreadwritesplit/` 可以确认：

1. 可以新增一个自定义 HTTP `ProtocolModule`，负责：
   - 解析 HTTP/1.1 请求
   - 维护 client connection 状态
   - 输出 HTTP 响应

2. 可以新增一个自定义 `Router` / `RouterSession`，负责：
   - 路径分发
   - mem0 core 工作流编排
   - 请求上下文与异步完成回调

3. MaxScale worker 线程内不能执行阻塞调用，但已有两类可复用模式：
   - `RoutingWorker::execute()` / `dcall()`：把任务投递回目标 worker
   - `mxs::thread_pool().execute()`：把阻塞工作移出 worker，再把结果投回

4. 仓库中已经有 HTTP 相关基础设施可借鉴：
   - `server/core/internal/httprequest.hh`
   - `server/core/internal/httpresponse.hh`
   - `maxutils/maxbase/include/maxbase/http.hh`
   - `server/core/http_sql.cc` 的“线程池异步 + HTTP 回调”模式

### 3.2 Mem0 侧结论

从 `mem0/memory/main.py` 与测试可确认：

1. `add()` 的核心链路是：
   - 解析输入消息
   - LLM 提取 facts
   - 对每个 fact 做已有记忆检索
   - LLM 决策 `ADD / UPDATE / DELETE / NONE`
   - 写入 vector store 与 history store
   - graph store 并行更新

2. `search()` 的核心链路是：
   - 构造 scope 过滤器
   - 向量搜索
   - 可选 rerank
   - 可选 graph search

3. mem0 的“异步版本”本质上也是“请求内完成的 async/await”，不是消息队列后台任务。

这意味着 MaxScale 实现也应该优先保持“接口同步完成、内部异步编排”的语义，而不是把 API 改造成最终一致的后台 job 模式。

---

## 4. 总体架构

## 4.1 模块划分

建议新增两个模块：

- `server/modules/protocol/HTTPMem0/`
- `server/modules/routing/mem0core/`

并在 router 下再分出业务子层：

- `dispatcher/`：按 HTTP method + path 做路由
- `handlers/`：每个 endpoint 一个 handler
- `engine/`：mem0 工作流状态机
- `storage/`：PostgreSQL/pgvector/AGE/history 访问层
- `providers/`：LLM / embedding provider 访问层
- `compat/`：mem0 请求/响应 DTO、兼容转换器

### 4.2 请求流

```mermaid
flowchart TD
    A[HTTP Client / mem0 SDK] --> B[HTTPMem0 Protocol]
    B --> C[mem0core RouterSession]
    C --> D[Dispatcher]
    D --> E1[Read/Get/Search Handler]
    D --> E2[Add/Update/Delete Handler]
    E1 --> F[Storage Adapter]
    E2 --> G[Mem0 Workflow Engine]
    G --> H[Embedder Adapter]
    G --> I[LLM Adapter]
    G --> F
    G --> J[Graph Adapter]
    F --> K[(PostgreSQL + pgvector)]
    J --> L[(PostgreSQL + Apache AGE)]
    F --> M[(history heap table)]
    E1 --> N[HTTP Response Builder]
    E2 --> N
    N --> B
```

### 4.3 设计原则

1. **对外同步完成**：默认请求在当前 HTTP 生命周期内返回最终结果。
2. **对内异步编排**：外部 LLM/embedding、可能阻塞的 PG 操作不在 worker 线程直接执行。
3. **兼容优先**：先保证 mem0 SDK 契约和响应形状，再做性能优化。
4. **分层清晰**：HTTP、路由、工作流、存储、provider 彻底解耦。
5. **可回归测试**：每个 endpoint 都必须能映射到 mem0 现有测试或 contract 测试。

---

## 5. 协议层设计：HTTPMem0 Protocol

### 5.1 责任

`HTTPMem0ProtocolModule` 负责：

- 创建 `HttpMem0ClientConnection`
- 解析 HTTP/1.1 request line、headers、query params、JSON body
- 维护 keep-alive / request-id / connection state
- 序列化 HTTP JSON 响应
- 把归一化后的请求交给 router

### 5.2 一期支持范围

- `GET/POST/PUT/PATCH/DELETE`
- `Content-Length` 请求体
- `application/json`
- keep-alive
- 基础错误响应：`400/401/404/405/409/422/429/500/502/503/504`

### 5.3 一期暂不强求

- chunked request body
- websocket
- multipart/form-data
- HTTP/2

### 5.4 可复用资产

- `server/core/internal/httprequest.hh` / `httpresponse.hh` 的对象模型
- `maxbase/http.hh` 的 method 枚举与 header 常量
- `server/core/test/test_http.cc`、`maxutils/maxbase/src/test/test_http.cc` 的测试模式

### 5.5 协议层测试点

- 正常解析 method / path / query / headers / body
- body 非 JSON 时返回 `400`
- 缺失 `Content-Length` 或 body 不完整时连接行为正确
- keep-alive 下多请求复用
- 非法 method / 非法 path / 超大 body 的拒绝策略
- mem0 SDK 常用 header 能正确保留：
  - `Authorization: Token ...`
  - `Mem0-User-ID`
  - `Content-Type: application/json`

---

## 6. 路由层设计：mem0core Router

### 6.1 RouterSession 责任

`Mem0RouterSession` 负责：

- 维护每个客户端连接上的 pending request map
- 将请求分发给具体 endpoint handler
- 启动异步工作流
- 接收异步完成结果并回写给 protocol
- 管理 request timeout / cancel / shutdown

### 6.2 Dispatcher 设计

建议建立 path-template 映射：

| Method | Path | Handler |
|---|---|---|
| `GET` | `/v1/ping/` | `PingHandler` |
| `POST` | `/v1/memories/` | `AddMemoryHandler` |
| `POST` | `/v2/memories/` | `GetAllV2Handler` |
| `POST` | `/v2/memories/search/` | `SearchMemoryHandler` |
| `GET` | `/v1/memories/{id}/` | `GetMemoryHandler` |
| `PUT` | `/v1/memories/{id}/` | `UpdateMemoryHandler` |
| `DELETE` | `/v1/memories/{id}/` | `DeleteMemoryHandler` |
| `DELETE` | `/v1/memories/` | `DeleteAllHandler` |
| `GET` | `/v1/memories/{id}/history/` | `HistoryHandler` |
| `GET` | `/v1/entities/` | `ListEntitiesHandler` |
| `DELETE` | `/v2/entities/{type}/{name}/` | `DeleteEntityHandler` |
| `PUT` | `/v1/batch/` | `BatchUpdateHandler` |
| `DELETE` | `/v1/batch/` | `BatchDeleteHandler` |

### 6.3 RouterSession 测试点

- method + path 解析到正确 handler
- path param 提取正确
- 未注册路径返回 `404`
- 已注册路径但 method 不匹配返回 `405`
- 多个并发请求的 request-id 不串线
- worker 切换/会话关闭时 pending job 能安全清理

---

## 7. Mem0 工作流引擎设计

### 7.1 核心对象

建议引入以下对象：

- `Mem0RequestContext`
  - request id
  - path / method
  - tenant / org / project / scope 信息
  - timeout / tracing 信息

- `Mem0Job`
  - 当前阶段
  - 输入 DTO
  - 中间结果
  - 完成回调
  - 失败回调

- `Mem0WorkflowEngine`
  - `run_add()`
  - `run_search()`
  - `run_get_all()`
  - `run_update()`
  - `run_delete()`

### 7.2 Add 工作流

#### `infer=false`

1. 规范化 `messages`
2. 为每条 message 生成 embedding
3. 直接写 memory 表
4. 写 history 表
5. 返回 `event=ADD`

#### `infer=true`

1. 规范化 `messages`
2. 构建 fact extraction prompt
3. 调用 LLM 提取 facts
4. 对 facts 做 normalize
5. 对每个 fact 做相似检索
6. 构建 update-memory prompt
7. 调用 LLM 返回 `ADD / UPDATE / DELETE / NONE`
8. 执行 PG 事务写入
9. 并行更新 graph
10. 返回 `results` 和可选 `relations`

### 7.3 Search 工作流

1. 构建 scope 过滤条件
2. 编译增强 filters 为 SQL/graph 查询条件
3. 生成 query embedding
4. 在 pgvector 执行 ANN 搜索
5. 可选 rerank
6. 可选 graph search
7. 组装 mem0 兼容响应

### 7.4 Update/Delete/GetAll/History

- `update`：只更新文本/metadata/timestamp，同时保持 scope 字段
- `delete`：物理删 memory，history 写 `DELETE`
- `get_all`：按 scope + filters 列出结果
- `history`：按 `memory_id` 升序返回变更轨迹

### 7.5 工作流测试点

#### 参考 mem0 测试

- `/workspaces/mem0/mem0-ts/src/oss/tests/memory.add.test.ts`
- `/workspaces/mem0/mem0-ts/src/oss/tests/memory.crud.test.ts`
- `/workspaces/mem0/tests/memory/test_main.py`
- `/workspaces/mem0/tests/test_memory.py`

#### 关键覆盖点

- `messages` 支持 `str / dict / list[dict]`
- 缺少 `user_id / agent_id / run_id` 时报错
- `infer=false` 不触发 LLM，直接存原文
- malformed facts 可以 normalize
- `NONE` 分支保留 metadata 补写语义
- `get_all` 与 `search` 的 metadata promotion 一致

---

## 8. 异步改造方案

### 8.1 原则

对外 API 保持同步完成；对内所有阻塞点都必须从 MaxScale worker 线程移走。

### 8.2 哪些步骤会阻塞

- LLM HTTP 调用
- embedding HTTP 调用
- 可能的 PostgreSQL 同步查询
- Apache AGE 查询
- 较重的 JSON 解析/排序/Rerank

### 8.3 推荐执行模型

#### Worker 内

- 参数校验
- 请求归一化
- 路径分发
- job 注册
- 结果回写

#### Thread pool 内

- provider HTTP 调用
- 阻塞版 PG/AGE 访问
- CPU 密集的后处理

#### 回调切回 worker

使用：

- `mxs::thread_pool().execute(...)`
- `RoutingWorker::execute(...)`
- `MXS_SESSION::Scope`

保证回调重新回到会话所属 worker，再安全访问 session/router/protocol 对象。

### 8.4 为什么采用这种模式

这是当前仓库中最贴近需求且风险最低的模式，和 `server/core/http_sql.cc` 的做法一致：  
**对 worker 是异步的，对实现细节允许有限的线程池 offload。**

### 8.5 后续可优化方向

- 将 PG 访问从线程池 blocking client 升级为更原生的 async executor
- 将 provider 调用从 thread-pool + blocking HTTP 升级为事件驱动/连接池模式
- 按请求类别做独立任务队列和背压控制

### 8.6 异步测试点

- 并发 100+ 请求下 worker 不阻塞
- provider timeout 会正确回调并返回 `504`
- client 断连后 job 能取消或丢弃结果
- session stop 时不访问悬空对象
- backpressure 达到上限时返回 `429` 或 `503`

---

## 9. PostgreSQL 数据模型设计

## 9.1 memory 主表

建议不要完全照搬 mem0 的“单 JSON payload”结构，而是采用“**核心字段列式化 + 扩展 metadata JSONB**”：

```sql
CREATE TABLE mem0_memories (
    id              UUID PRIMARY KEY,
    org_id          TEXT,
    project_id      TEXT,
    user_id         TEXT,
    agent_id        TEXT,
    run_id          TEXT,
    actor_id        TEXT,
    role            TEXT,
    memory          TEXT NOT NULL,
    memory_type     TEXT NOT NULL DEFAULT 'semantic',
    hash            TEXT NOT NULL,
    metadata        JSONB NOT NULL DEFAULT '{}'::jsonb,
    embedding       VECTOR(:dim) NOT NULL,
    created_at      TIMESTAMPTZ NOT NULL DEFAULT now(),
    updated_at      TIMESTAMPTZ NOT NULL DEFAULT now()
);
```

#### 索引

- `btree(user_id)`
- `btree(agent_id)`
- `btree(run_id)`
- 组合索引：`(user_id, agent_id, run_id)`
- `GIN(metadata)`
- `HNSW` 或 `IVFFLAT/HNSW` on `embedding`

### 9.2 history 表

直接复刻 mem0 的 SQLite history 结构，但落到 PG heap table：

```sql
CREATE TABLE mem0_history (
    id              UUID PRIMARY KEY,
    memory_id       UUID NOT NULL,
    old_memory      TEXT,
    new_memory      TEXT,
    event           TEXT NOT NULL,
    created_at      TIMESTAMPTZ NOT NULL,
    updated_at      TIMESTAMPTZ,
    is_deleted      BOOLEAN NOT NULL DEFAULT false,
    actor_id        TEXT,
    role            TEXT
);
```

#### 索引

- `btree(memory_id, created_at)`

### 9.3 graph 设计

优先选型：`Apache AGE`

#### 原因

- 基于 PostgreSQL 扩展
- Cypher 语义接近 mem0 当前图谱实现思路
- 更接近后续 `relations` 查询与实体/关系抽取模型

#### 存储策略

- 一个逻辑 graph：`mem0_graph`
- 节点和边都带 scope 属性：
  - `org_id`
  - `project_id`
  - `user_id`
  - `agent_id`
  - `run_id`
  - `memory_id`

#### graph 返回语义

- 只作为附加 `relations`
- 不改 vector 结果排序

### 9.4 过滤器编译

需要把 mem0 的增强 filters 编译成 SQL：

- `eq / ne / in / nin`
- `gt / gte / lt / lte`
- `contains / icontains`
- `AND / OR / NOT`
- `*`

实现建议：

- scope 字段映射到结构化列
- 其余字段优先映射 `metadata`
- 生成一个 `FilterAst`
- 由 `SqlFilterCompiler` 输出 SQL 片段和参数数组

### 9.5 存储层测试点

#### 参考

- `/workspaces/mem0/mem0/vector_stores/pgvector.py`
- `/workspaces/mem0/tests/vector_stores/test_pgvector.py`

#### 覆盖点

- 建表 / 建索引
- ANN 搜索距离与阈值处理
- CRUD
- history 与 memory 同事务一致性
- metadata filter 编译正确
- `get_all` / `search` 输出映射正确

---

## 10. Provider 抽象设计

### 10.1 接口

- `EmbedderAdapter`
  - `embed_add(text)`
  - `embed_search(text)`

- `LlmAdapter`
  - `extract_facts(messages, prompt_cfg)`
  - `decide_memory_actions(existing, facts, prompt_cfg)`
  - `extract_graph_entities(...)`
  - `extract_graph_relations(...)`

### 10.2 默认实现

一期优先支持 OpenAI-compatible provider：

- OpenAI
- Azure OpenAI（通过配置兼容）
- 其他 provider 后续复用同接口扩展

### 10.3 注意点

- 这些适配器不能直接在 worker 中调用 blocking HTTP
- 统一经 `mxs::thread_pool()` 执行
- 需要 timeout、retry、circuit breaker、并发上限

### 10.4 Provider 测试点

#### 参考

- `/workspaces/mem0/tests/llms/*.py`
- `/workspaces/mem0/tests/embeddings/*.py`

#### 覆盖点

- 正常返回 JSON
- malformed JSON 容错
- 超时 / 认证失败 / 429
- prompt 中包含 json 指令
- 对 response shape 的 normalize

---

## 11. SDK/API 兼容策略

## 11.1 Python / TS 客户端兼容策略

一期目标不是完整复刻 mem0 cloud 全部业务，而是保证：

1. 官方 Python client 能指向 MaxScale host 正常使用核心 Memory API
2. `mem0-ts` 的核心 client tests 能按相同 path/method/body 访问
3. 返回 JSON shape 满足现有断言

### 11.2 路由兼容重点

- 同时支持 `v1` 和 `v2` 入口
- `POST /v2/memories/` 用于 `getAll`
- `POST /v2/memories/search/` 用于 `search`
- 兼容 `org_id` / `project_id` 字段透传
- 接受 `async_mode` 字段，但一期内部仍走“请求内完成”

### 11.3 Ping 语义

`GET /v1/ping/` 返回：

- `status`
- `org_id`
- `project_id`
- 可选 `user_email`

这些值可以由 MaxScale service 参数提供，便于让 SDK 初始化逻辑跑通。

### 11.4 兼容测试来源

- `/workspaces/mem0/mem0-ts/src/client/tests/memoryClient.init.test.ts`
- `/workspaces/mem0/mem0-ts/src/client/tests/memoryClient.crud.test.ts`
- `/workspaces/mem0/mem0-ts/src/client/tests/memoryClient.search.test.ts`
- `/workspaces/mem0/mem0-ts/src/client/tests/memoryClient.users.test.ts`
- `/workspaces/mem0/mem0-ts/src/client/tests/memoryClient.batch.test.ts`
- `/workspaces/mem0/mem0-ts/src/client/tests/memoryClient.e2e.test.ts`

---

## 12. TDD 总体策略

### 12.1 采用的测试理论

这套方案不建议只沿用传统“单元测试越多越好”的思路，而是采用更适合协议网关/集成编排系统的组合策略：

1. **Testing Trophy**
   - 对 mem0-over-MaxScale 这种“协议 + 路由 + 存储 + provider 编排”系统，最高价值测试不是最底层单测，而是**模块测试、集成测试、兼容性 contract 测试**。
   - 单元测试仍然要有，但重点放在 parser、compiler、mapper、normalize 这类纯逻辑模块。

2. **Consumer-Driven Contract Testing**
   - 以 mem0 Python / TypeScript SDK 及其现有测试作为“消费者契约”。
   - 不是只测“我们的接口长得像”，而是要测“官方 client 在不改语义的前提下能跑通”。

3. **Risk-Based Test Selection**
   - 每个开发步骤不强制同时具备单元、模块、集成三层测试。
   - 但必须按变更风险挑选最有价值的层级：
     - 纯算法/纯映射逻辑：单元测试优先
     - protocol/router/session 交互：模块测试优先
     - 对外 API / 存储一致性 / provider 编排：集成测试与兼容性测试优先

4. **Behavioral Compatibility over Implementation Equality**
   - 我们不追求内部实现和 mem0 一模一样。
   - 我们追求**外部可观察行为**一致，包括：
     - 路由
     - 状态码
     - JSON shape
     - 字段提升规则
     - 边界条件
     - 错误语义

### 12.2 集成测试框架设计

执行原则：**集成测试环境的构建 + 集成测试脚手架 = 所有开发任务的硬前置。**
在测试环境脚本、数据重置能力、MaxScale 测试脚手架和 Python/TS 兼容 runner 就绪前，不开始协议、路由、存储和工作流实现。

#### 12.2.1 环境拓扑原则

围绕“all in PostgreSQL”的目标，测试环境采用**脚本驱动的本地 PostgreSQL 进程**，不依赖 Docker/容器。建议分成两个 profile：

##### Profile A：`single-pg`（默认）

- **一个 PostgreSQL 实例**同时承载：
  - `pgvector` 向量存储
  - `Apache AGE` 图存储
  - history heap table
- 这是默认开发和大多数集成测试的首选环境。

原因：

- mem0 core 的核心行为并不依赖多 PG 节点
- 启动快、重置快、可重复性更强
- 更适合 TDD 中高频执行

##### Profile B：`pg-repl`（可选）

- 一主一从或一主多从 PostgreSQL 本地进程组
- 主要用于后续验证：
  - 备份/恢复
  - 只读副本查询
  - 存储层故障注入
  - 复制延迟下的行为

结论：  
**默认不把“一组 PG 实例”作为主开发路径，而是把它作为增强型集成/可靠性环境。**

#### 12.2.2 环境脚本与测试脚手架

建议新增一套统一脚本，例如：

```text
script/mem0-it/
├── install.sh
├── init.sh
├── start.sh
├── stop.sh
├── reset.sh
├── seed.sh
├── wait.sh
├── env.sh
└── doctor.sh
```

各脚本职责建议如下：

- `install.sh`
  - 检查或安装 PostgreSQL 二进制、客户端工具以及 `pgvector` / 图扩展依赖
  - 优先复用宿主已有 PG；缺失时安装到 workspace-local 目录
  - 不依赖 Docker/容器镜像

- `init.sh <profile>`
  - 初始化 `single-pg` 或 `pg-repl`
  - 负责 data dir、端口分配、`postgresql.conf`、`pg_hba.conf`、日志目录、PID 文件约定
  - 如果图扩展需要额外 preload/config，在这里完成

- `start.sh <profile>`
  - 启动本地 PostgreSQL 进程组

- `stop.sh <profile>`
  - 停止本地 PostgreSQL 进程组并做必要清理

- `reset.sh <profile>`
  - **保留已安装二进制与进程拓扑，只清理数据**
  - 默认通过 drop/recreate database/schema、truncate 表、重建 graph 达到快速隔离
  - 可选 `--full` 模式删除 data dir 后重新 `initdb`

- `seed.sh`
  - 执行 schema、extension、基础账号、测试数据注入

- `wait.sh`
  - 等待 PG、MaxScale、health endpoint 就绪

- `env.sh`
  - 输出测试需要的环境变量，例如：
    - `MEM0_IT_PG_HOST`
    - `MEM0_IT_PG_PORT`
    - `MEM0_IT_PG_DB`
    - `MEM0_IT_MXS_HOST`
    - `MEM0_IT_MXS_PORT`

- `doctor.sh`
  - 检查扩展、端口、凭据、schema、版本

#### 12.2.3 PostgreSQL 环境要求

`single-pg` 默认的本地 PostgreSQL 环境需要保证：

- `postgres` / `initdb` / `pg_ctl` / `psql` 可用
- `CREATE EXTENSION IF NOT EXISTS vector`
- `CREATE EXTENSION IF NOT EXISTS age`
- AGE 如果需要额外配置（如 preload / `LOAD 'age'` / `search_path`），由脚本统一处理
- 推荐同时准备：
  - `pgcrypto`
  - `uuid-ossp`

建议在 `init.sh + seed.sh` 阶段自动执行：

1. 创建 cluster data dir 与基础配置
2. 创建测试数据库
3. 创建 graph
4. 创建 memory/history schema
5. 创建测试用户与权限
6. 初始化基础表和索引

#### 12.2.4 MaxScale 测试脚手架

建议在 MaxScale 侧建立两层脚手架：

##### C++ 集成测试脚手架

基于现有：

- `system-test/maxtest/`
- `PGTestConnections`

新增一个面向 mem0 HTTP 的测试助手，例如：

- `Mem0HttpTestConnections`

职责：

- 启动/连接 MaxScale
- 通过 `script/mem0-it/env.sh` 消费本地 PG 环境参数
- 发 HTTP 请求
- 校验响应
- 直连 PostgreSQL 验证 memory/history/graph 落库
- 提供常用断言：
  - `expect_status(...)`
  - `expect_json_path(...)`
  - `expect_memory_count(...)`
  - `expect_history_events(...)`

##### SDK 兼容测试脚手架

在 repo 内增加兼容测试 runner：

```text
test/mem0compat/
├── python/
├── ts/
└── fixtures/
```

职责：

- 将 mem0 Python / TS 现有测试按最小修改方式接到 MaxScale
- 统一注入 host、token、org/project、端口
- 对不适用于一期的测试做 manifest 管理

### 12.3 测试分层

#### L0：纯单元测试（可选）

适用对象：

- HTTP parser
- path dispatcher
- filter compiler
- response mapper
- `normalize_facts`
- provider response parser

目标：

- 快速
- 无网络依赖
- 精准锁定逻辑错误

#### L1：模块测试（可选）

适用对象：

- PG schema / repository
- pgvector 查询器
- history repository
- AGE adapter
- protocol 与 router 的组合
- worker callback / pending request 生命周期

目标：

- 验证模块边界
- 验证接口契约
- 发现 session / routing / callback 级问题

#### L2：集成测试（可选但推荐）

适用对象：

- MaxScale + `single-pg`
- MaxScale + provider mock/stub
- MaxScale + 真实 PostgreSQL schema

目标：

- 验证端到端 HTTP 行为
- 验证 memory/history/graph 一致性
- 验证状态码、JSON body、超时、取消

#### L3：兼容性测试（对外行为变更时必选）

这是新增的重点测试层，专门验证“和 mem0 行为是否兼容”。

覆盖面分成四类：

1. **API Contract Compatibility**
   - method
   - path
   - query/body 字段
   - status code
   - header

2. **Response Schema Compatibility**
   - `results` / `relations` 包装
   - `metadata` 嵌套
   - `user_id / agent_id / run_id / actor_id / role` 提升规则
   - `created_at / updated_at / hash / score` 类型

3. **Behavior Compatibility**
   - `infer=false` 是否跳过 LLM
   - 缺 scope 是否报错
   - `history` 顺序
   - `NONE` 分支副作用
   - malformed facts normalize
   - `get_all` / `search` 对 payload 不完整时的容错

4. **SDK Interop Compatibility**
   - `MemoryClient`
   - `AsyncMemoryClient`
   - `mem0-ts MemoryClient`
   - 未来可加 `vercel-ai-sdk`

### 12.4 兼容性测试来源与映射

#### TypeScript client contract tests

- `mem0-ts/src/client/tests/memoryClient.init.test.ts`
- `mem0-ts/src/client/tests/memoryClient.crud.test.ts`
- `mem0-ts/src/client/tests/memoryClient.search.test.ts`
- `mem0-ts/src/client/tests/memoryClient.users.test.ts`
- `mem0-ts/src/client/tests/memoryClient.batch.test.ts`
- `mem0-ts/src/client/tests/memoryClient.e2e.test.ts`

#### Python behavior tests

- `tests/test_memory.py`
- `tests/test_main.py`
- `tests/memory/test_main.py`
- `tests/memory/test_storage.py`

#### OSS behavior compatibility tests

- `mem0-ts/src/oss/tests/memory.add.test.ts`
- `mem0-ts/src/oss/tests/memory.crud.test.ts`
- `mem0-ts/src/oss/tests/graph-memory-parsing.test.ts`

#### 一期兼容性必测清单

| 兼容主题 | 关键断言 | 主要来源 |
|---|---|---|
| `ping/init` | API key 校验、`org_id/project_id` 注入、错误码语义 | `memoryClient.init.test.ts` |
| `add` 基础契约 | path、method、body、`results` 包装 | `memoryClient.crud.test.ts` |
| `add infer=false` | 不调用 LLM、原文直接落库、`event=ADD` | `memory.add.test.ts` |
| `add infer=true` | facts normalize、`ADD/UPDATE/DELETE/NONE` 行为 | `tests/test_memory.py`、`tests/memory/test_main.py` |
| `get/get_all` | 字段提升、空结果、列表包装、分页/过滤 | `memoryClient.crud.test.ts`、`memory.crud.test.ts` |
| `search` | `v2` 路径、filters 透传、空数组、score/metadata shape | `memoryClient.search.test.ts` |
| `update/delete/delete_all` | 时间戳、错误语义、scope 必填 | `memoryClient.crud.test.ts`、`memory.crud.test.ts` |
| `history` | 升序返回、字段完整、事件语义 | `memoryClient.crud.test.ts`、`tests/memory/test_storage.py` |
| `entities/batch` | `memoryId -> memory_id`、entity path、返回消息 | `memoryClient.users.test.ts`、`memoryClient.batch.test.ts` |
| payload 容错 | incomplete payload、flat list from postgres | `tests/test_memory.py` |
| graph relations | `results` 与 `relations` 分离、malformed graph JSON 容错 | `graph-memory-parsing.test.ts` |

### 12.5 每步开发的测试选择矩阵

| 变更类型 | 单元测试 | 模块测试 | 集成测试 | 兼容性测试 |
|---|---|---|---|---|
| parser / DTO / mapper | 强烈推荐 | 可选 | 可选 | 若影响对外字段则必选 |
| repository / filter compiler | 推荐 | 强烈推荐 | 推荐 | 若影响搜索/返回语义则推荐 |
| protocol / router / session | 可选 | 强烈推荐 | 强烈推荐 | 若影响 endpoint 行为则必选 |
| `infer=true` 工作流 | 推荐 | 推荐 | 强烈推荐 | 必选 |
| graph relations | 可选 | 推荐 | 强烈推荐 | 必选 |
| entities / batch / ping | 可选 | 推荐 | 强烈推荐 | 必选 |

### 12.6 测试先行规则

每个开发任务都必须遵循：

1. 先补测试或先引入 failing test
2. 优先补最能锁定风险的那一层测试
3. 再写最小实现使测试通过
4. 对外可见行为必须补一条兼容性测试
5. 再补系统级验证

---

## 13. 任务拆解（带设计点与测试点）

执行顺序原则：**任务 0 是全局硬前置。**
只有在本地 PG 环境脚本、数据清理/seed、MaxScale 集成测试脚手架、Python/TS 兼容 runner 全部可用后，才进入后续功能任务。

## 任务 0：实现测试框架底座与兼容性基座

### 设计要点

- 建立**纯脚本驱动**的 `single-pg` / `pg-repl` 两档环境 profile
- 提供 `install/init/start/stop/reset/seed/wait/env/doctor` 脚本
- 脚本负责 PostgreSQL 安装/检查、配置、启动、停机与数据清理
- `reset` 必须支持高频 TDD 场景下的快速数据隔离
- 建立 `Mem0HttpTestConnections` 或等价测试辅助
- 建立 `test/mem0compat/python` 与 `test/mem0compat/ts` 的运行入口
- 形成“环境就绪 -> MaxScale 就绪 -> SDK 直连 -> DB 校验”的统一测试流
- 作为后续所有任务的硬 gate，不完成不进入任务 1+

### 测试点

- 一条命令能完成 PG 检查/安装、初始化和启动
- `vector` / `age` / history schema 可用
- `reset` 后数据隔离正确
- MaxScale 指向该环境可正常启动
- Python / TS 兼容测试 runner 能读取统一环境变量

### 参考

- `system-test/maxtest/include/maxtest/pg_testconnections.hh`
- `system-test/maxtest/src/pg_testconnections.cc`
- `system-test/pg_rwsplit_basic.cc`
- `memory/pg_testconnections_usage.md`

---

## 任务 1：冻结兼容契约与测试基线

### 设计要点

- 整理一期必须支持的 endpoint / method / request body / response shape
- 建立 mem0 Python + TS 测试映射表
- 明确 `v1.1` 为主，`v1/v2` 路由并存
- 为每个对外 API 标记必须具备的兼容性断言

### 测试点

- 建立 contract fixture
- 让 TS client tests 能打到 MaxScale endpoint
- 让 Python 行为测试可复用到 MaxScale target
- 形成 endpoint -> 兼容测试文件 -> 断言点 的映射表

### 参考

- `mem0/client/main.py`
- `mem0-ts/src/client/tests/*.test.ts`

---

## 任务 2：定义 PostgreSQL schema 与 repository 接口

### 设计要点

- 确定 `mem0_memories` / `mem0_history` / graph schema
- 定义 `MemoryRepository` / `HistoryRepository` / `GraphRepository`
- 抽象出 `FilterAst` 与 `SqlFilterCompiler`

### 测试点

- 建表测试
- CRUD 测试
- filter 编译测试
- history 一致性测试
- profile `single-pg` 下的真实 PG 集成测试

### 参考

- `mem0/vector_stores/pgvector.py`
- `tests/vector_stores/test_pgvector.py`

---

## 任务 3：实现 HTTP protocol 骨架

### 设计要点

- 新增 `ProtocolModule`
- 新增 `ClientConnection`
- 完成 HTTP request parsing / response serialization
- 支持 keep-alive 和 JSON body

### 测试点

- 请求解析
- 错误请求
- keep-alive 多次请求
- header/query/body 提取
- `MemoryClient` 关键请求构造能被正确接收

### 参考

- `include/maxscale/protocol2.hh`
- `server/modules/protocol/Postgres/pgprotocolmodule.cc`
- `server/core/internal/httprequest.hh`

---

## 任务 4：实现 router + dispatcher 骨架

### 设计要点

- 新增 `Router` / `RouterSession`
- 注册 endpoint handler
- 建立 request-id / pending-job 管理

### 测试点

- method/path 分发
- 参数提取
- 404/405
- pending request 正确清理
- endpoint 层 contract 测试

### 参考

- `include/maxscale/router.hh`
- `server/modules/routing/pgreadwritesplit/`

---

## 任务 5：先打通不依赖 LLM 的读路径

### 设计要点

- 实现 `get / get_all / search / history`
- 搜索先走 PG + pgvector
- graph relations 先可空实现，但接口预留

### 测试点

- CRUD 读回
- search response shape
- metadata promotion
- history 排序
- `get/get_all/search/history` 兼容性测试

### 参考

- `mem0-ts/src/oss/tests/memory.crud.test.ts`
- `tests/test_memory.py`

---

## 任务 6：实现写路径基础版（`infer=false`）

### 设计要点

- `POST /v1/memories/` 支持 raw add
- `update / delete / delete_all`
- history 同步写入

### 测试点

- raw add 不调用 LLM
- update 后 `created_at` 保持、`updated_at` 更新
- delete 后 get 返回空
- delete_all 需要 scope
- `add/update/delete/delete_all` 兼容性测试

### 参考

- `mem0-ts/src/oss/tests/memory.add.test.ts`
- `mem0-ts/src/oss/tests/memory.crud.test.ts`

---

## 任务 7：实现 `infer=true` 的 mem0 核心链路

### 设计要点

- fact extraction
- existing memory search
- action decision
- `ADD / UPDATE / DELETE / NONE`
- facts normalize

### 测试点

- malformed facts 容错
- NONE 分支
- UPDATE/DELETE 的 history
- 多 facts 去重
- mem0 行为级兼容测试：`infer=true` 与 `normalize_facts`

### 参考

- `mem0-core-execution-analysis.md`
- `tests/memory/test_main.py`
- `tests/test_memory.py`

---

## 任务 8：实现 graph memory 与 `relations`

### 设计要点

- AGE graph schema
- entity extraction
- relation extraction
- search 时并行 graph search

### 测试点

- graph add
- graph search
- malformed graph JSON 容错
- `results` 与 `relations` 分离
- graph response 兼容性测试

### 参考

- `mem0-ts/src/oss/tests/graph-memory-parsing.test.ts`

---

## 任务 9：实现 entities / batch / ping 等兼容接口

### 设计要点

- `GET /v1/entities/`
- `DELETE /v2/entities/{type}/{name}/`
- `PUT/DELETE /v1/batch/`
- `GET /v1/ping/`

### 测试点

- path routing 正确
- `memoryId -> memory_id` 转换
- user/agent/app/run delete 路径正确
- ping 返回 org/project
- TS client contract tests 对应接口全部通过

### 参考

- `mem0-ts/src/client/tests/memoryClient.users.test.ts`
- `mem0-ts/src/client/tests/memoryClient.batch.test.ts`
- `mem0-ts/src/client/tests/memoryClient.init.test.ts`

---

## 任务 10：实现 provider 异步执行、超时与背压

### 设计要点

- thread pool 包装 provider 调用
- worker 回调恢复
- 超时、取消、并发上限
- 错误码映射

### 测试点

- timeout -> `504`
- 限流 -> `429/503`
- client disconnect 后 job 清理
- worker 不被阻塞

### 参考

- `server/core/http_sql.cc`
- `include/maxscale/session.hh` 中 `MXS_SESSION::Scope`

---

## 任务 11：接入 mem0 SDK contract tests

### 设计要点

- 复用 mem0 TS client tests
- 复用 Python client/OSS 测试子集
- 构建 MaxScale 测试配置与 fixture
- 对测试进行分层标记：contract / behavior / e2e / optional

### 测试点

- init / ping
- CRUD
- search
- batch
- entities
- e2e
- 行为兼容专项：
  - response shape
  - metadata promotion
  - malformed facts normalize
  - incomplete payload tolerance
  - history ordering

### 参考

- `mem0-ts/src/client/tests/*.test.ts`
- `mem0-ts/src/client/tests/memoryClient.e2e.test.ts`

---

## 任务 12：性能与可靠性验证

### 设计要点

- 多并发 HTTP 请求
- provider 慢调用
- Postgres 失败注入
- MaxScale reload / shutdown 行为

### 测试点

- 高并发不阻塞 worker
- pending jobs 不泄漏
- shutdown 时无 use-after-free
- PG 短暂不可用时错误可观测

### 参考

- MaxScale system-test 风格
- `system-test/pg_rwsplit_basic.cc`

---

## 14. 建议的开发顺序

1. 任务 1：冻结契约
2. 任务 2：schema/repository
3. 任务 3：HTTP protocol
4. 任务 4：router/dispatcher
5. 任务 5：读路径
6. 任务 6：写路径基础版
7. 任务 7：infer=true 核心链路
8. 任务 8：graph
9. 任务 9：兼容接口
10. 任务 10：异步与背压
11. 任务 11：SDK 回归
12. 任务 12：可靠性验证

---

## 15. 风险与待确认项

### 风险

1. **Apache AGE 可用性**
   - 需要确认目标 PostgreSQL 环境能装 AGE

2. **provider 调用成本**
   - 如果 LLM/embedding 全经 thread pool 包装，吞吐上限受线程池大小约束

3. **cloud API 与 OSS API 的细节差异**
   - `async_mode`、`project/webhook/export` 等存在云侧定制行为

4. **HTTP 兼容细节**
   - 一期若不支持 chunked，需确认 SDK 默认不会发送 chunked JSON body

### 待确认但不阻塞一期设计的事项

- graph 引擎最终选 AGE 还是其他 PG 图扩展
- 是否在一期纳入 project/webhook/feedback/export
- provider 默认只做 OpenAI-compatible 还是同时支持 Azure OpenAI

---

## 16. 验证出口

当以下条件全部满足时，一期实现可以视为设计落地成功：

1. MaxScale 启动一个 mem0 HTTP listener 成功
2. mem0 Python/TS 核心 client 能直连 MaxScale
3. `add/search/get/get_all/update/delete/history` contract tests 全通过
4. `infer=true` 链路通过行为回归
5. graph 打开时能返回 `relations`
6. worker 线程在 provider/PG 慢调用场景下不被阻塞
7. mem0 Python / TS 兼容性测试基线通过约定比例

---

## 17. 建议的里程碑定义

### M0：测试基座

- 本地 PG 安装/配置脚本
- `single-pg` 环境启动与数据清理脚本
- schema/extension seed
- MaxScale 启动脚手架
- Python / TS 兼容测试 runner

说明：**M0 未完成，不进入 M1 及之后的功能开发。**

### M1：可用骨架

- HTTP protocol
- router dispatcher
- schema/repository
- ping/get/get_all/history

### M2：核心可用

- add/search/update/delete/delete_all
- `infer=false`
- batch/entities

### M3：mem0 core 完整链路

- `infer=true`
- graph relations
- SDK contract tests

### M4：工程化

- 背压/超时/失败注入
- 性能验证
- 文档与配置收敛
