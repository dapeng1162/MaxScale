# mem0 Platform-compatible Redesign Requirements

更新时间：2026-04-27

本文记录已经讨论确认的 MaxScale for mem0 重新设计需求。后续设计以本文为准。

## 目标

MaxScale for mem0 的最终用户入口应兼容 mem0 platform 风格的 Python SDK：

```python
from mem0 import MemoryClient

client = MemoryClient(
    api_key="<mem0 api key>",
    host="https://example.com"
)

client.add(
    messages=[{"role": "user", "content": "我喜欢吃火锅"}],
    user_id="user123",
)

results = client.search(query="我喜欢吃什么？", user_id="user123")
memories = client.get_all(user_id="user123")
```

目标不是暴露 `/workspaces/mem0/server/main.py` 的 OSS REST API。OSS server 使用 `/memories`、`/search` 等路径，而 platform client 使用 `/v1`、`/v2` 路径。

## 对外 API 需求

必须优先兼容 `/workspaces/mem0/mem0/client/main.py` 中 `MemoryClient(host=...)` 的请求行为：

- 初始化：`GET /v1/ping/`
- 添加记忆：`POST /v1/memories/`
- 搜索记忆：`POST /v2/memories/search/`
- 获取全部记忆：`POST /v2/memories/`
- 获取单条：`GET /v1/memories/{memory_id}/`
- 更新单条：`PUT /v1/memories/{memory_id}/`
- 删除单条：`DELETE /v1/memories/{memory_id}/`
- 历史：`GET /v1/memories/{memory_id}/history/`
- SDK reset shim：`GET /v1/entities/` 和 `DELETE /v2/entities/{type}/{name}/`

`MemoryClient` 会自动发送：

- `Authorization: Token <api_key>`
- `Mem0-User-ID: <md5(api_key)>`

当前 MaxScale 数据面要求这里的 `<api_key>` 是管控面签发的 hashed token：
`hmac-sha256:<64 lower hex>-<16位database_id>`。`Mem0-User-ID` 不是业务用户 ID，不用于数据归属。业务用户仍来自请求体或 filters 中的 `user_id`。

## MaxScale 和 mem0 的职责边界

MaxScale 不应继续在 C++ router 中完整复刻 mem0 的 API 和业务 workflow。

新的实现应作为一个独立 router 模块 `mem0wrap`，不继续扩展当前 `mem0` router。`mem0wrap` 的职责是包装原生 mem0 进程，而不是重新实现 mem0 runtime。

新的前端协议也应独立实现为 `mem0protocol`，不继续把 mem0 platform 入口直接挂在通用 `HTTP` protocol 上。`mem0protocol` 可以复用现有 HTTP protocol 的解析和异步桥接经验，但模块职责要面向 mem0 platform API。

新的运行模型：

- MaxScale 标准链路保持为 `client -> filter -> router -> backend`。
- `mem0protocol` 是 client protocol。
- `mem0wrap` 是 router。
- mem0 worker 进程实现为 `mem0wrap` router 后面的特殊 backend。
- MaxScale 启动一组独立 mem0 backend worker 进程。
- 每个 mem0 backend worker 进程运行原生 `/workspaces/mem0` Python 代码。
- MaxScale 和 worker 之间通过 IPC/pipe 消息通信。
- `mem0protocol` 接收前端 HTTP 请求。
- `mem0protocol` 解析 HTTP request line、headers、query params 和 mem0 API body。
- `mem0protocol` 只做 api key token 的协议级验证：必须存在，格式必须是 `Authorization: Token hmac-sha256:<64 lower hex>-<16位database_id>`。
- `mem0protocol` 不生成 api key，不计算 hash，不查 catalog，不判断 active/inactive，不选择 shard/backend。
- `mem0protocol` 不支持 HTTP pipelining，也不提供配置开关；同一连接同一时间只允许一个 in-flight request。
- 请求先经过已有 filter 链，再进入 `mem0wrap` router。
- `mem0wrap` router 把请求转发给一个 mem0 backend worker。
- 一个前端会话从 mem0 backend pool 中租用一个 worker，会话结束后归还。
- worker 被租出后，`mem0wrap` router 要把本次请求对应的 PostgreSQL 连接上下文传给 worker。

worker 需要访问数据库时：

```text
mem0 worker -> PostgreSQL backend
```

返回链路：

```text
PostgreSQL backend -> mem0 worker backend -> mem0wrap router -> filter -> mem0protocol
```

worker 直接连接 PostgreSQL，不再通过 MaxScale router 做 DB proxy。

`mem0wrap` 第一版不要求 worker backend 成为通用 `SERVER` 或通用数据库协议 backend；它可以是 `mem0wrap` router 内部的特殊 backend endpoint，但行为和生命周期要按 router-to-backend 链路建模。

## API key token、topology 和后端 DB 映射

api key 的生成属于外部管控面，不属于 MaxScale 数据面。当前数据面约定是：

1. 管控面生成原始 api key，并保证其中 16 位随机 database id 不与既有 key 冲突。
2. 管控面对原始随机值计算 HMAC-SHA256 hash。
3. 管控面下发给客户端和 MaxScale 的 token 是 `hmac-sha256:<64 lower hex>-<16位database_id>`。
4. MaxScale 只校验 token 格式、查 topology，并从 token 后缀派生 database 名。

database 名派生规则：

```text
token = hmac-sha256:<64 lower hex>-<database_id>
database = user_<database_id>
```

`database_id` 当前要求 16 位 `[A-Za-z0-9]`。MaxScale 不负责生成 `database_id`，也不负责在请求路径上做去重；生成和去重必须在管控面完成。测试代码只使用固定样例 token 来验证协议和路由，不在核心逻辑里生成 key。

`mem0protocol` 层职责：

1. 从 `Authorization: Token <token>` 解析 token。
2. 验证 header 存在、scheme 是 `Token`。
3. 验证 token 符合 `hmac-sha256:<64 lower hex>-<16位database_id>`。
4. 把 token 作为 `api_key_hash` 放入 mem0 request envelope，转发给 `mem0wrap` router。
5. 同一 keep-alive 连接上，如果后续请求更换 token，必须拒绝请求并关闭连接。

`mem0wrap` router 层职责：

1. 根据 `api_key_hash` 查内存 topology。
2. 找到 `shard_id` 和派生出的 `database`。
3. 在该 shard 的 server candidate set 中选择当前唯一 running master。
4. 返回 route decision；未知 token 返回 `401`，topology 缺失、无 running master 或多 running master 返回 `503`。
5. 后续 worker pool 落地后，把 shard/database/server 解析出的 backend 连接上下文传给租出的 mem0 backend worker。

基本映射关系：

```text
api_key_hash token -> shard -> current running master -> user_<database_id>
```

一个 Database 对应一组 mem0 存储表。正常情况下一个 api key token 对应一个 Database；如果未来需要 key rotation，可以由管控面让多个 token 使用同一个 database id。

不能使用单个静态 `http.client_api_key` 作为最终模型。`mem0protocol` 也不能保留 `http.client_api_key` 这种静态单 key 模型作为认证来源。

backend 连接上下文至少需要包含：

- backend id 或 connection id。
- route generation，用于 catalog reload 后识别旧连接。
- active primary 的 host、port、database、user、password 或等价 secret 引用。
- TLS/SSL 配置。
- connect/query timeout。
- 可选 standby 信息，仅在已提升或被管控面标记为 active primary 后使用。

连接地址和认证信息只能在 MaxScale 内部和 worker IPC 中传递，不能进入前端响应、普通日志或 metrics label。

## 管控面职责

api key 的创建、api key token 到 shard/Database 的绑定、后端 Database 创建、扩展安装和表结构创建不由 MaxScale 数据面完成。

最终模型中这些动作属于外部管控面：

- 创建原始 api key，并保证 16 位 `database_id` 唯一。
- 计算并保存 `api_key_hash` token，格式为 `hmac-sha256:<64 lower hex>-<16位database_id>`。
- 选择 shard/backend group/Database，Database 名按 `user_<database_id>` 派生。
- 在对应 Database 中创建或迁移 `vector/history/graph` 表和索引。
- 生成或维护 backend 连接地址、认证信息和 secret。
- 生成或更新 MaxScale 可读取的 topology；后续 worker pool 版本可扩展为 api key catalog 和 shard catalog。
- 调用 MaxScale 管理 API 通知 `mem0wrap` router 刷新 topology/catalog。

MaxScale 的职责是：

- 读取 topology；后续 worker pool 版本再读取 catalog。
- 由 `mem0protocol` 做 api key token 协议级校验。
- 由 `mem0wrap` router 查 topology 并选择当前唯一 running master。
- 根据 topology 选择 shard Database 和 active primary 连接上下文。
- 后续 worker pool 落地后，把 backend 连接上下文下发给租出的 mem0 backend worker。
- 不在请求路径中创建 api key、Database、表或索引。

为了测试方便，需要保留一个测试 bootstrap 脚本作为管控面的替身。脚本负责创建测试 api key token、写入 topology 或未来 catalog、准备 DB secret、创建 PostgreSQL 表结构和索引，然后调用 MaxScale 管理 API 通知 `mem0wrap` router reload。

## Sharding 需求

router 层需要根据 api key 做简单 sharding。

不希望完全 hash，因为扩容可能逐个添加 shard/backend。推荐方向是 directory-based sharding：

```text
api_key_hash -> shard_id -> backend_group -> Database -> active backend connection
```

当前已落地的 `mem0wrap` topology 是 shard-scoped key mapping，不把 key 绑定到某个物理 server。`servers=server1,server2` 表示同一个 shard 的一组主从复制实例，运行时始终按当前唯一 running master 路由。

INI 配置示例：

```ini
[shard1]
type=include
servers=server1,server2
key_hashes=hmac-sha256:aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa-ab12cd34ef56gh78,hmac-sha256:bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb-cd34ef56gh78ij90
```

REST/runtime topology 示例：

```json
{
  "schema_version": 1,
  "generation": 12,
  "shards": {
    "shard1": {
      "servers": {
        "server1": {},
        "server2": {}
      },
      "key_hashes": [
        "hmac-sha256:aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa-ab12cd34ef56gh78"
      ]
    }
  }
}
```

当前 validation 规则：

- `schema_version` 必须是 `1`，`generation` 必须是非负整数。
- `shards` 非空，每个 shard 的 `servers` 非空。
- REST 的 server object 必须是空对象；INI 只接受 `type`、`servers`、`key_hashes`。
- 每个 server 名必须能在 MaxScale server registry 中找到。
- `key_hashes` 必须非空；INI 使用英文逗号 `,` 分隔，REST 使用字符串数组。
- key hash token 必须匹配 `hmac-sha256:<64 lower hex>-<16位database_id>`。
- topology 中任意位置出现重复 token 都视为配置错误。
- 无效 runtime update 不替换旧 snapshot。

每个 backend group 是一主一备：

```text
backend_group:
  primary_backend
  standby_backend
```

第一版：

- 所有读写都走 primary。
- standby 只用于 failover；worker 只有在 catalog 标记 standby 已提升为 active primary 后才连接它。
- 扩容时新增 shard，新 api key 分配到新 shard，老 api key 不自动迁移。
- hash 可以用于创建 key 时给出候选 shard，但运行时必须查显式路由表。

mem0 backend pool 需要支持动态 backend 切换：

- worker 启动时不绑定固定 PostgreSQL backend。
- router 从 pool 租出 worker 后，先发送 backend 连接上下文。
- worker 如果当前 active backend 和本次请求一致，可以复用已有连接池。
- worker 如果 backend id 或 route generation 不一致，必须关闭旧 PostgreSQL 连接池，更新 mem0 storage 配置，再处理请求。
- backend 切换失败时，当前请求返回错误，worker 不得带着旧连接继续处理新请求。

mem0 backend pool 与 MaxScale 现有持久连接池的关系：

- 不修改当前 `RoutingWorker::ConnectionPool`。
- 不把 mem0 worker 进程塞进当前 `BackendConnection/DCB` 连接池。
- 可以复用当前连接池的元信息语义，例如 `backend_id`、`curr_size`、`max_size`、`times_empty`、`times_found`、idle/max-age、drain/close-by-backend 等统计和配置概念。
- mem0 backend pool 必须是 `mem0wrap` 自己的进程池/endpoint pool。

## PostgreSQL 存储需求

后端完全使用 PostgreSQL：

- vector 使用 pgvector。
- graph 使用 PostgreSQL graph 能力，例如 Apache AGE。
- history 使用 PostgreSQL 表，不使用 SQLite。

每个 api key 对应的 Database 中有三个逻辑表：

- vector 表
- history 表
- graph 表

vector 表不是“pgvector 表”本身，而是一张带有 pgvector `vector(n)` 列的 PostgreSQL 表。

表名在每个 Database 内固定，不按 `tenant_id/org_id/project_id` 动态拼接。

表结构必须服务后续查询需求，不能只按写入最小字段建表。第一版索引至少覆盖：

- 按 `id` 获取单条 memory。
- 按 `user_id` 获取用户全部 memory。
- 按 `user_id + agent_id` 获取某用户在某 agent 下的 memory。
- 按 `user_id + run_id` 获取某次会话/运行的 memory。
- 按 `user_id + agent_id + run_id` 缩小向量搜索范围。
- 按 `app_id` 或 `source` 做应用维度过滤。
- 按 `hash + scope` 做重复 memory 检测。
- 按 `created_at/updated_at` 做时间范围查询和排序。
- 按 `metadata` 做 JSONB 条件过滤。
- 按 `memory_id + created_at` 查询 history。
- 按 graph entity/relation 的 JSONB 或数组字段做图检索候选过滤。

## 数据字段需求

关键字段应从 JSONB payload 中提升为显式列，便于过滤、索引和隔离。

核心字段包括：

- `id`
- `vector`
- `data`
- `hash`
- `user_id`
- `agent_id`
- `app_id`
- `run_id`
- `actor_id`
- `role`
- `memory_type`
- `source`
- `metadata`
- `created_at`
- `updated_at`
- `deleted_at`

其中：

- `user_id` 是业务用户维度。
- `agent_id` 是 agent 维度，一个 api key 需要支持多个 agent。
- `app_id` 是应用维度。
- `run_id` 是会话/运行维度，适合 session memory。
- `actor_id` 是消息发送者或群聊参与者维度。
- `source` 是调用方或应用来源维度，例如 OpenClaw。
- `metadata` 保留扩展字段。

## 从 mem0 源码得到的约束

`/workspaces/mem0` OSS core 写入 vector payload 时，稳定自动写入的是：

- `user_id`
- `agent_id`
- `run_id`

不会自动写入：

- `Mem0-User-ID`
- `org_id`
- `project_id`
- `app_id`

因此 MaxScale native-process 模式不能指望原生 mem0 自动保存所有平台维度。worker storage adapter 必须主动注入或提升需要的字段。

## 从 OpenClaw 得到的参考

`/workspaces/mem0/openclaw` 的 mem0 使用方式：

- platform 模式使用 `MemoryClient`。
- 主要通过 `user_id` 做 namespace。
- 会话/短期记忆使用 `run_id=sessionKey`。
- 长期记忆不带 `run_id`。
- 多 agent 隔离通过把 agent 编进 `user_id`，例如 `baseUserId:agent:agentId`。
- subagent session 被视为临时，不写入独立 namespace。
- 写入时带 `source="OPENCLAW"`。

我们的设计应支持更正式的一等 `agent_id` 字段，同时兼容把 agent 编进 `user_id` 的客户端模式。

## 初始隔离策略

第一版不强制每个 agent 单独建表。

推荐：

- 一个 api key 对应一个 Database。
- Database 内固定三张逻辑表。
- `agent_id`、`user_id`、`run_id`、`app_id` 作为列和索引。
- 如果后续确实需要物理隔离，再按 `agent_id` 做 PostgreSQL partition。

## 非目标

第一版不要求：

- 完整复刻 mem0 platform 的所有 project/export/webhook/feedback API。
- worker 直接开放 HTTP 端口。
- 每个 agent 立即创建独立物理表。
- 完全依赖 hash sharding。
- MaxScale 作为 worker 的 PostgreSQL SQL proxy。
