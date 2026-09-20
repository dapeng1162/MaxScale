# mem0 Core 功能缺口 Todo

更新时间：2026-04-03

## 统计口径

本清单基于以下三部分对照整理：

- [refactor.md](/workspaces/maxscale/refactor.md)
- [mem-arch.md](/workspaces/maxscale/mem-arch.md)
- 当前 `server/modules/routing/mem0` 实现

本清单明确排除：

- `reorder` / `rerank`
- 多 provider / 多 store
- Python `MemoryClient` 的平台侧扩展能力：
  - `batch_*`
  - `exports`
  - `summary`
  - `project settings`
- `AsyncMemory` 这种本地 SDK 形态差异

## 结论

当前这份对照范围内，MaxScale 侧已经完成了 mem0 的主 CRUD/检索/维护主链：

- `add(infer=false)`
- `add(infer=true)`
- `add(procedural_memory)`
- `get`
- `get_all(v1/v2)`
- `search(v1/v2)`
- `update`
- `delete`
- `delete_all`
- `history`
- `reset()`

最近一次 parity review 确认的 3 个关注项都已经在当前代码中收口：

- [x] `search/get_all` 返回 shape parity
- [x] `actor_id` 查询过滤 parity
- [x] `v1 search/get_all` 的 `filters` 能力 parity

## P0

已完成并不应再列入缺口的 graph 能力包括：

- 真实 AGE graph write backend
- `add/update/delete/delete_all` 的 graph 生命周期 hook
- `search()` / `get_all()` 的 graph read path
- `relations` 返回 shape 以及对应 system/AB gate

## P1

当前没有剩余的 P1 parity 缺口。补充说明：

- `search()` / `get_all()` 的响应 shape 已统一为对象 envelope，`results` 永远存在，`relations` 仅在 graph read 成功时追加。
- `actor_id` 已作为一等过滤条件接入 `search/get_all`：
  - `search(v1)` 支持顶层 `actor_id`
  - `search(v2)` 支持顶层 `actor_id`，以及 `filters.actor_id`
  - `get_all(v1)` 支持 query param `actor_id`
  - `get_all(v2)` 支持顶层 `actor_id`，以及 `filters.actor_id`
  - SQL 编译层会把它下推到 `mxs_mem0.memories.actor_id` 列，而不是落到 `metadata` JSONB 过滤
- `filters` 当前已经在两个 API version 上打通：
  - `search(v1/v2)` 都接受 body `filters`
  - `get_all(v1)` 接受 query param `filters=<urlencoded json object>`
  - `get_all(v2)` 接受 body `filters`
  - 顶层 owner scope / `actor_id` 继续覆盖 `filters` 中同名字段
- MaxScale 侧已经实现完整的 metadata filter AST、SQL 编译层，以及 `search/get_all` 的 request / backend / live coverage。
- 由于 `/workspaces/mem0` 当前 `vector_stores/pgvector.py` 只支持简单等值过滤，A/B gate 只能覆盖 simple equality 子集；高级 filters 仍由 MaxScale 自己的 unit/system tests gate。

## P2

当前没有未完成的 P2 项。

## 已完成

- Graph write backend 已实现真实 AGE write path，并保持 best-effort 语义
- Graph 生命周期已经覆盖 `add/update/delete/delete_all`
- `search()` / `get_all()` 已接入 graph read，并在成功时返回 `relations`
- `search()` / `get_all()` 的 `relations` 已有 system test 和 A/B gate
- `search()` / `get_all()` 的高级 metadata filters 已实现
- `search()` 的 `threshold` 已实现
- `POST /v1/memories/` 已支持 `metadata` object，并在 direct / infer / procedural 写路径保留 metadata
- `Message.name` 已解析，并在 direct add 的 vector/history 写入中传播为 `actor_id`
- `procedural_memory` 已支持 caller `prompt`，对应 request / runtime / provider payload 已有回归覆盖
- `infer=true` 的 `NONE` 分支已对齐到 session overlay 语义：
  - 当 action 带 `memory_id` 且请求里带 `agent_id` 或 `run_id` 时，会更新保留 memory 的 session identifiers
  - 不改 `memory` / `embedding`
  - 不追加 history
  - 不进入 API `results`
- `reset()` 已实现：
  - 新增 `POST /v1/memories/reset/`
  - 受 `enable_reset_api` 配置保护，默认关闭
  - 清空 `mxs_mem0.memories` / `mxs_mem0.memory_history`
  - graph 已配置时清空 graph 内容但保留 graph 基础设施
  - reset 期间其它 mem0 API 返回维护态错误
  - 已有 `mem0_http_reset` / `mem0_ab_reset`

## 当前不应当再算缺口的项

这些已经完成，不应再重复列入 todo：

- `add(infer=false)`
- `add(infer=true)` 主 workflow
- `procedural_memory` 基础写路径
- `get`
- `get_all(v1/v2)` 基础读取
- `search(v1/v2)` 基础 vector search
- `update`
- `delete`
- `delete_all`
- `history`
- `search()/get_all()` 的 `relations`
- `search/get_all` 的对象 envelope shape
- `search/get_all` 的 `actor_id` 列级过滤
- `add()` 的 metadata 输入
- `add()` 的 direct actor_id / message name 传播
- `procedural_memory` 的自定义 `prompt`
- `infer=true` 的 `NONE` 细节 parity
- `reset()`

## 建议实现顺序

当前这份对照范围内已经没有剩余 parity 缺口。如后续新增目标，再重新生成阶段性清单。
