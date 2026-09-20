# mem0wrap Platform-compatible Native Process Design

更新时间：2026-04-27

依赖需求记录：[mem0-platform-requirements.md](/workspaces/maxscale/Development/mem0-platform-requirements.md)

## 本次实现总结

本次落地的是 `mem0protocol + mem0wrap` 的 native-process 数据面 v1：

- `mem0protocol` 接收 `Authorization: Token hmac-sha256:<64 lower hex>-<16位database_id>`，只做格式校验和 keep-alive 连接内 token 一致性校验。
- MaxScale 核心逻辑不生成 api key，不生成随机值，不做 key 去重，也不保存原始 `sk-*` key；这些动作由外部管控面完成。当前项目内只在测试脚本中使用固定样例 token。
- `mem0wrap` 的 `topology` 是 shard 级 key mapping，`servers=server1,server2` 表示一个主从复制实例组，不按 server 区分 `key_hashes`。
- 每个 shard 显式配置物理 PostgreSQL database，例如 `database=mem0_shard1`；token 后缀 `database_id` 派生租户 schema 和 role：`tenant_schema=user_<database_id>`、`tenant_role=mem0_tenant_<database_id>`。
- 路由路径是 `api_key_hash token -> shard -> 当前唯一 running master -> shard_database + tenant_schema + tenant_role`。未知 token 返回 `401`；缺 topology、无 running master、多 running master 或内部 topology 不一致返回 `503`。
- 静态配置的 `key_hashes` 使用英文逗号 `,` 分隔；REST/runtime 配置使用 JSON 字符串数组。
- runtime topology 更新必须完整校验，失败时保留旧 snapshot。
- `mem0wrap` v1 已实现 service-level `BackendPool`：独立 MaxScale worker 线程维护 Python backend slot，按 endpoint 复用 idle backend，支持容量限制、池满拒绝、失败替换和 idle 回收；单个 backend 仍串行处理一个请求。
- Python worker 加载 vendored mem0 `v2.0.1` 源码和 MaxScale 自定义 storage adapter，不修改 `/workspaces/mem0` 上游源码。

## 当前架构摘要

当前只保留 `mem0protocol + mem0wrap` native-process 路线。旧的 C++ 内实现 mem0 runtime 已移除，不再提供 legacy mem0 router 或通用 HTTP protocol 入口。

`mem0protocol` 只负责 mem0 platform HTTP 请求解析、body 解析、api key token 协议级验证和请求封装；`mem0wrap` 保留 MaxScale 的 filter 链、topology 路由和 backend 生命周期能力，把 mem0 业务流程和 PostgreSQL 访问放在原生 Python worker backend 内完成。

## 当前实现状态

截至 2026-04-27，代码中已经落地了 `mem0protocol + mem0wrap` native-process v1：

- 已新增 `mem0protocol` client protocol module，并在 `BUILD_POSTGRES` 时从 `server/modules/protocol/CMakeLists.txt` 构建。
- `mem0protocol` 当前要求 listener 启用 TLS；配置项为 `max_body_size`、`max_header_size`、`api_key_max_length`。
- `Mem0ClientConnection` 已实现 read/parse/route/reply 状态机、single in-flight request、keep-alive api key 一致性校验、request id 校验和关闭调度。
- mem0 request/response 通过 `GWBUF::ProtocolInfo` 承载，类型为 `mem0::protocol::RequestEnvelope` 和 `ResponseEnvelope`。
- HTTP parser 当前复用 `native_http` 基础解析能力，额外校验 `Authorization: Token hmac-sha256:<64 lower hex>-<16位database_id>`、body 大小/header 大小、GET/DELETE 无 body、POST/PUT body 为空或 JSON object。
- 已新增 `mem0wrap` router module，并在 `BUILD_POSTGRES` 时从 `server/modules/routing/CMakeLists.txt` 构建。
- `mem0wrap` 当前实现了 shard-scoped `topology` runtime 参数：可从静态 include section 或 REST JSON 读取 shard、server candidate set 和 `key_hashes`。
- `mem0wrap` 当前根据 `api_key_hash` token 查 topology，读取 shard 物理 database，派生 `tenant_schema=user_<database_id>` 和 `tenant_role=mem0_tenant_<database_id>`，并在 shard 的 server candidate set 中选择当前唯一 running master。
- `mem0wrap` 当前通过 service-owned `BackendPool` 启动和复用 Python worker backend，使用 `maxscale::ipc::Channel` 发送 `HELLO`、`SET_CONTEXT` 和 `CLIENT_REQUEST`，并把 `CLIENT_RESPONSE` 转回 `mem0protocol`。
- `BackendPool` v1 在专用 worker 线程内用 slot id、endpoint 和 idle-time 私有索引维护 backend slot：优先复用同 endpoint idle backend；容量允许时创建新 backend；达到总容量时可回收其它 endpoint 的最老 idle backend；池容量满时立即返回 `503 backend_pool_full`。
- Python worker 通过 `contextvars` 保存请求级 tenant context；PostgreSQL work 包在事务内，使用 `SET LOCAL ROLE` 和 `set_config('search_path', ..., true)` 切换 schema/role，避免租户状态写成全局变量。
- vendored mem0 `v2.0.1` 以 `3rd/mem0-2.0.1.tar.gz` 进入仓库，由 `cmake/BuildMem0Python.cmake` 校验 SHA256 并解包到 build 目录；安装时只安装 `mem0` 包、`pyproject.toml` 和 `LICENSE`。
- `mem0wrap` runtime topology update 校验失败时保留旧 snapshot；未知 key 返回 `401`，缺 topology、无 running master 或多 running master 返回 `503`。
- MaxScale core 已新增私有 include-section registry，允许 `mem0wrap` 的 `topology=shard1,shard2` 引用未合并的 `[type=include]` shard section。
- 已新增 core 私有 IPC 组件 `maxscale::ipc`，位于 `server/core/internal/ipc.hh` 和 `server/core/ipc.cc`，加入 `maxscale-common`，但不暴露为 installed public API。
- core IPC 当前提供 non-blocking close-on-exec `socketpair`、length-prefixed frame encode/decode、`FrameDecoder`、worker-owned `Pollable` `Channel`、input buffer、output queue、partial read/write、peer close/error callbacks。
- 已有单元测试覆盖 `mem0protocol` parser/response/protocol info、`mem0wrap` topology route decision、backend pool capacity/recycle/failure 行为、mock helper response、worker protocol payload 和 core IPC socketpair/frame/channel 行为。

尚未落地：

- 完整 `Mem0wrapRoutingCatalog`、api key active/inactive 判断和 backend connection context catalog。
- catalog reload、drain、cancel、health check、system tests 和真实 `MemoryClient` + PostgreSQL + provider 端到端路径。
- tenant schema/role/table/index bootstrap 和旧数据迁移。

## 关键依赖图

目标控制流：

```text
MemoryClient
  -> mem0protocol
  -> parse HTTP + mem0 API body
  -> validate Authorization token shape
  -> filters
  -> mem0wrap router
  -> topology lookup by api_key_hash token
  -> current running master + shard_database + tenant schema/role
  -> service-level BackendPool
  -> native Python mem0 worker backend
  -> platform route adapter
  -> mem0.Memory
```

数据库访问流：

```text
mem0.Memory
  -> MaxScalePostgres vector/history/graph storage adapter
  -> request transaction
  -> SET LOCAL ROLE + SET LOCAL search_path
  -> selected PostgreSQL primary endpoint
```

返回流：

```text
PostgreSQL backend
  -> mem0 worker backend
  -> IPC ClientResponse
  -> mem0wrap router
  -> filters
  -> mem0protocol
  -> MemoryClient
```

## 受影响文件范围

已落地文件：

- `server/modules/protocol/Mem0/mem0protocol.hh`
- `server/modules/protocol/Mem0/mem0protocol.cc`
- `server/modules/protocol/Mem0/mem0clientconnection.hh`
- `server/modules/protocol/Mem0/mem0clientconnection.cc`
- `server/modules/protocol/Mem0/mem0_protocol_info.hh`
- `server/modules/protocol/Mem0/mem0_error.hh`
- `server/modules/protocol/Mem0/mem0_http_parser.hh`
- `server/modules/protocol/Mem0/mem0_http_parser.cc`
- `server/modules/protocol/Mem0/mem0_http_response.hh`
- `server/modules/protocol/Mem0/mem0_http_response.cc`
- `server/modules/protocol/Mem0/test/*`
- `server/modules/routing/mem0wrap/mem0wrap_router.hh`
- `server/modules/routing/mem0wrap/mem0wrap_router.cc`
- `server/modules/routing/mem0wrap/mem0wrap_session.hh`
- `server/modules/routing/mem0wrap/mem0wrap_session.cc`
- `server/modules/routing/mem0wrap/mem0wrap_backend.hh`
- `server/modules/routing/mem0wrap/mem0wrap_backend.cc`
- `server/modules/routing/mem0wrap/mem0wrap_backend_pool.hh`
- `server/modules/routing/mem0wrap/mem0wrap_backend_pool.cc`
- `server/modules/routing/mem0wrap/mem0wrap_worker_protocol.hh`
- `server/modules/routing/mem0wrap/mem0wrap_worker_protocol.cc`
- `server/modules/routing/mem0wrap/mem0wrap_mock.hh`
- `server/modules/routing/mem0wrap/mem0wrap_mock.cc`
- `server/modules/routing/mem0wrap/script/maxscale-mem0wrap-worker`
- `server/modules/routing/mem0wrap/script/maxscale_mem0wrap_ipc.py`
- `server/modules/routing/mem0wrap/script/maxscale_mem0wrap_routes.py`
- `server/modules/routing/mem0wrap/script/maxscale_mem0wrap_stores.py`
- `server/modules/routing/mem0wrap/script/maxscale_mem0wrap_backend_context.py`
- `server/modules/routing/mem0wrap/test/*`
- `3rd/mem0-2.0.1.tar.gz`
- `3rd/mem0-2.0.1.tar.gz.sha256`
- `cmake/BuildMem0Python.cmake`
- `server/core/internal/ipc.hh`
- `server/core/ipc.cc`
- `server/core/test/test_ipc.cc`
- `server/modules/protocol/CMakeLists.txt`
- `server/modules/routing/CMakeLists.txt`
- `server/core/CMakeLists.txt`
- `server/core/test/CMakeLists.txt`

后续新增文件建议：

- `server/modules/routing/mem0wrap/mem0wrap_api_key_context.hh`
- `server/modules/routing/mem0wrap/mem0wrap_routing_catalog.hh`
- `server/modules/routing/mem0wrap/mem0wrap_routing_catalog.cc`

后续修改文件建议：

- `Documentation/Routers/Mem0wrap.md`

## 风险热点

- API key 生成、原始 key 保存、随机值去重和 HMAC 计算都属于外部管控面；MaxScale 核心逻辑不生成 key。
- API key token 在 `mem0protocol` 层只做协议级验证和连接内一致性校验；topology lookup、active 判断和 shard/backend 选择都属于 `mem0wrap` router 或后续 catalog。
- `mem0protocol` 和 `mem0wrap` 之间需要稳定的 mem0 request envelope。当前 envelope 携带的是 `api_key_hash` token，不能携带原始 `sk-*` key，也不能把路由结果或 mem0 业务规则散进 protocol parser。
- mem0 worker 是 `mem0wrap` 的特殊 backend，不是普通 PostgreSQL `SERVER`。
- worker backend 直接连接 PostgreSQL，因此 `mem0wrap` 必须在租出 worker backend 后下发正确的 PostgreSQL 连接上下文。
- worker backend 进程可能缓存 Python `Memory` 对象；必须避免 api key / database context 在 worker backend 间串租户。
- 一主一备的 backend group 需要明确 active primary 选择。第一版全部走 catalog 标记的 active primary，避免复制延迟影响 search/get_all。
- directory sharding 必须查路由表，不能运行时重算 hash，否则扩容会导致存量 key 重分布。
- backend 连接地址和认证信息会进入 worker 进程，必须避免日志泄露，并在 backend 切换时关闭旧连接池。
- 现有 `RoutingWorker::ConnectionPool` 只接受 `BackendConnection/DCB`，按 `SERVER*` 分组；不能直接拿来保存 mem0 worker 进程。
- graph 使用 AGE 时内部会创建 AGE catalog 表，但对产品语义仍抽象为一个 graph 逻辑表。

哪里最不该动：

- 不应把 mem0 platform route 继续扩散到 C++ command 家族。
- 不应让通用 HTTP protocol 知道 vector/history/graph 细节。
- 不应继续把 mem0 platform 入口挂在通用 `HTTP` protocol 上，第一版应新增 `mem0protocol`。
- 不应让 `mem0protocol` 做 api key hash、catalog lookup 或 sharding。
- 不应修改 PostgreSQL protocol 基础包格式来表达 mem0 业务语义。
- 不应在 MaxScale 数据面实现 PostgreSQL SQL proxy。
- 不应为了复用进程池而修改 `RoutingWorker::ConnectionPool`。

## 方案评估

### 方案 1

#### 核心思路

继续使用当前 C++ `Command + Backend` runtime，在 C++ 中实现 platform-compatible API、api key、sharding 和存储。

#### 适合的设计模式

- `Command`
- `State`
- `Adapter`

#### 为什么选这个模式，不选什么

它适合完全由 MaxScale 控制业务逻辑的场景，但和“不完全复刻 mem0 API 逻辑”的目标冲突。

#### 对现有代码侵入性

短期小，长期大。每增加 platform 行为都要修改 parser、command、backend 和测试。

#### 运行时开销

最低，没有 IPC。

#### 可测试性

已有测试基础较好，但 mem0 上游变化会持续增加测试负担。

#### 未来扩展性

差。

### 方案 2

#### 核心思路

MaxScale 只做 HTTP reverse proxy，把请求转发给 mem0 server/sidecar。

#### 适合的设计模式

- `Proxy`
- `Facade`

#### 为什么选这个模式，不选什么

它最少复刻 API，也天然支持 mem0 直连数据库。但 mem0 server/sidecar 会自建 HTTP 服务端口，MaxScale 对 worker 生命周期、会话租用和 backend connection context 的控制较弱。

#### 对现有代码侵入性

C++ 小，部署和安全边界大。

#### 运行时开销

多一跳 HTTP。

#### 可测试性

端到端容易，DB 路由、worker backend pool 和请求级 backend 切换难验证。

#### 未来扩展性

API 跟随性好，但不符合“MaxScale 启动和调度 mem0 进程池、通过消息通信”的目标。

### 方案 3

#### 核心思路

MaxScale 运行原生 mem0 worker backend pool。HTTP 请求先由 client protocol 做 api key token 协议级验证，再由 router 完成 topology/catalog lookup 和 shard/backend Database 选择，最后把请求和 backend connection context 转给 worker。worker 运行原生 mem0 core，并由 Python storage adapter 直接连接对应 PostgreSQL。

#### 适合的设计模式

- `Adapter`：Python storage adapter 适配 mem0 vector/history/graph 接口。
- `Facade`：IPC protocol 隐藏 frame、request id、backend context 下发和 error mapping。
- request operation：C++ 只保留通用 request handoff，不实现 mem0 workflow。
- `State`：process pool 显式管理 worker 状态。
- `Factory Method`：创建 mem0wrap session/backend lease。

#### 为什么选这个模式，不选什么

它同时满足：

- 对外兼容 `MemoryClient(api_key, host)`。
- 不在 C++ 中继续复刻 mem0 业务 workflow。
- worker 直接访问 PostgreSQL，减少一层 MaxScale DB proxy。
- MaxScale 仍根据 api key 做 catalog routing、active primary 选择和 worker 调度。

#### 对现有代码侵入性

中等偏低。新增 process pool、IPC、routing catalog、backend context 下发和 Python worker adapter。删除 DB proxy 需求后，不需要在 MaxScale 内维护 SQL request/response 生命周期。

#### 运行时开销

前端请求仍有一次本机 IPC，但 DB query 不再往返 MaxScale。接受 worker 直连数据库带来的连接管理和 secret 管理成本。

#### 可测试性

好。可以分别测试 api key 路由、pool、IPC、backend reconfigure、fake worker 和真实 PostgreSQL。

#### 未来扩展性

最好。

### 方案 4

#### 核心思路

新增独立 `mem0wrap` router，并把每个 mem0 worker 进程建模为 `mem0wrap` router 后面的特殊 backend endpoint。标准链路保持为：

```text
client -> filter -> mem0wrap router -> mem0 worker backend
```

`mem0wrap` router 只负责认证上下文、sharding、worker backend 选择、`SET_CONTEXT` 和响应转发。原生 mem0 业务逻辑和 PostgreSQL 访问仍在 Python worker backend 内完成。当前 v1 已将 worker backend 抽象收敛到 service-level `BackendPool`，由 pool 在专用 worker 线程内做排队、复用、创建、失败替换和 idle 回收。

#### 适合的设计模式

- `Adapter`：`Mem0wrapBackend` 把 Python worker 进程适配为 router 后端。
- `Facade`：IPC protocol 隐藏 frame、backend reconfigure 和错误映射。
- `State`：`Mem0wrapBackendPool` 管理 worker backend 生命周期。
- `Factory Method`：`mem0wrap` router 创建 session/backend lease。
- `Strategy`：后续可替换 worker backend 选择策略。

#### 为什么选这个模式，不选什么

它比方案 3 更贴近 MaxScale 标准链路。worker 不再是 router 内部的“旁路执行器”，而是 router 下游 backend。这样 filter、router、backend 的职责更清晰，也方便后续把 worker backend 的状态、统计和 drain 行为暴露成管理面对象。

不选择把 mem0 worker 塞进现有 `RoutingWorker::ConnectionPool`，因为该连接池持有的是 `BackendConnection/DCB`，并且按 `SERVER*` 和数据库协议连接生命周期设计。mem0 worker 是进程和 IPC endpoint，不满足该接口。

#### 对现有代码侵入性

中等。需要新增 `mem0wrap` router 模块和特殊 backend endpoint，但不改现有 `mem0` router，不改 `RoutingWorker::ConnectionPool`，也不改 PostgreSQL/MariaDB backend protocol。

#### 运行时开销

与方案 3 相同：前端请求有一次本机 IPC，DB query 由 worker 直连 PostgreSQL。相比方案 3，多的是 backend endpoint 抽象本身，运行时成本很小。

#### 可测试性

好。可以独立测试：

- `mem0wrap` router route/lease 行为。
- `Mem0wrapBackendPool` endpoint 绑定、选择、排队、失败替换、idle 回收和后续 drain。
- `SET_CONTEXT` backend context configure。
- filter 链透传和 router-to-backend 响应路径。
- worker backend 崩溃和重启。

#### 未来扩展性

最好。它保留 MaxScale 的标准链路，后续可把 mem0 worker backend 的健康状态、池统计、drain、reload 和 per-backend diagnostics 接到 MaxCtrl/REST。

## 推荐方案

采用方案 4：`mem0wrap` router + special mem0 worker backend pool。

当前只保留 `router=mem0wrap`。legacy C++ mem0 router 已放弃并从构建中移除。

前端入口采用新增 `protocol=mem0protocol`。`mem0protocol` 不继承通用 `HTTP` protocol 的认证模型，也不复用 `http.client_api_key` 静态配置；它借鉴现有 HTTP protocol 的异步桥接模式，重新实现面向 mem0 platform 的请求解析和 response 写回。

## `mem0protocol` 异步桥接设计

现有 HTTP protocol 已经把“同步 HTTP 请求/响应”接到了 MaxScale 异步框架：

- `ready_for_reading()` 从 client DCB 读取字节流，累积到 connection input buffer。
- parser 从 buffer 中取出一个完整 HTTP request。
- protocol 构造带 request id 的 MaxScale packet，并通过 downstream `routeQuery()` 交给 filter/router。
- router 异步完成后调用 protocol 的 `clientReply()`。
- `clientReply()` 校验 request id，构造 HTTP response，写回 client DCB。
- keep-alive 时连接回到读取下一个 request 的状态；非 keep-alive 或错误时关闭连接。

`mem0protocol` 按同一模型实现，但请求数据类型和校验规则独立：

1. 从 DCB 读取 HTTP/1.1 请求字节。
2. 解析 request line、headers、query params 和 body framing。
3. 校验 body framing 和 body 形态，保留原始 body 给 router/worker 转发。
4. 提取 `Authorization: Token <api_key_hash>`，校验 token 符合 `hmac-sha256:<64 lower hex>-<16位database_id>`。
5. 同一 keep-alive 连接记录 first api key token；后续请求如果更换 token，返回 `401` 并关闭连接。
6. 生成 `Mem0RequestEnvelope`，把 `api_key_hash` token 放在 protocol-private 字段中交给 downstream。
7. 调用 downstream `routeQuery()`，进入 MaxScale filter 链和 `mem0wrap` router。
8. `clientReply()` 接收 `Mem0ResponseEnvelope`，根据 request id 写回 HTTP status、headers、body。

`mem0protocol` 不做：

- api key 生成或 HMAC 计算。
- catalog lookup。
- active/inactive 判断。
- shard/backend group 选择。
- PostgreSQL connection context 生成。
- mem0 business workflow。

## 新增/修改的类和接口

### `Mem0ProtocolModule`

新增 client protocol module，注册名建议为 `mem0protocol`。它负责创建 `Mem0ClientConnection`，并暴露 protocol 参数：

- request body 最大大小。
- header 最大大小。
- api key 最大长度。

当前实现已注册为 `mem0protocol`，并要求 listener 使用 TLS。`mem0protocol` 不支持 HTTP pipelining，也不提供开关。同一连接同一时间只允许一个 in-flight request；如果在等待 router response 时收到新的 request 数据，protocol 返回 `409` 并关闭连接。

### `Mem0ClientConnection`

对应现有 `HttpClientConnection` 的 mem0 专用实现：

- owns client DCB。
- owns input buffer。
- owns current request id。
- owns optional first api key fingerprint for keep-alive consistency check。
- implements `ready_for_reading()`。
- implements `clientReply()`。
- maps parser/protocol errors to HTTP responses。

状态建议：

```text
READING_REQUEST -> WAITING_ROUTER_RESPONSE -> READING_REQUEST
READING_REQUEST -> CLOSING
WAITING_ROUTER_RESPONSE -> CLOSING
```

第一版不支持同一连接并发多个 request。这样可以保持 request id、api key 一致性和 response ordering 简单。

当前实现状态：

- 已设置轻量 `ProtocolData`，声明每个 request 会产生 response，不支持事务恢复。
- `ready_for_reading()` 负责 TLS handshake、读取 DCB、累积 input buffer、调用 parser。
- `route_request()` 在首次请求时启动 MaxScale session，生成递增 request id，并通过 downstream `routeQuery()` 进入 filter/router。
- `clientReply()` 校验 `ResponseEnvelope.request_id`，根据 router 返回的 `close_connection` 和当前 keep-alive 状态构造 HTTP response。
- 错误响应会禁用 reads，等待 write queue flush 后关闭 client DCB。

### `Mem0RequestEnvelope`

`mem0protocol` 生成、`mem0wrap` 消费的 request protocol info：

```cpp
struct Mem0RequestEnvelope
{
    uint64_t                          request_id {0};
    std::string                       method;
    std::string                       path;
    std::map<std::string, std::string> query_params;
    std::map<std::string, std::string> headers;
    std::string                       body;
    std::string                       api_key_hash;    // hmac-sha256:<64 lower hex>-<16位database_id>
    bool                              keep_alive {false};
};
```

要求：

- `api_key_hash` 只允许传到 `mem0wrap` router，用于 topology lookup、tenant schema/role 派生和 worker context 构造，不输出原始 `sk-*` key。
- 原始 `sk-*` key 不进入 MaxScale 数据面，不写日志、不进入 metrics label、不转发给 Python worker。
- 传给 worker 的 `SET_CONTEXT` 必须只包含派生 tenant context 和 backend/provider context；`CLIENT_REQUEST` 不含明文 api key。
- 需要脱敏 dump 时只输出 api key fingerprint 或 api key id。

### `Mem0ResponseEnvelope`

`mem0wrap` 返回、`mem0protocol` 写回 client 的 response protocol info：

```cpp
struct Mem0ResponseEnvelope
{
    uint64_t                          request_id {0};
    int                               status {200};
    std::map<std::string, std::string> headers;
    std::string                       body;
    bool                              close_connection {false};
};
```

当前实现中 `status` 使用 `uint16_t`，response builder 支持 `200/400/401/405/409/500/503` 的 reason phrase；未知 status 目前使用 `Internal Server Error` reason phrase。

### `ApiKeyContext`

`mem0wrap` router 在收到 `Mem0RequestEnvelope.api_key_hash` 并完成 topology/catalog lookup 后生成的上下文：

```cpp
struct ApiKeyContext
{
    std::string api_key_id;
    std::string api_key_hash;
    std::string tenant_id;
    std::string org_id;
    std::string project_id;
    std::string shard_id;
    std::string database;
    std::string backend_group;
    std::string connection_id;
    uint64_t    route_generation {0};
    bool        active {false};
};
```

`api_key_hash` 由外部管控面计算并下发，MaxScale 路由表不存明文 api key。
`tenant_id`、`org_id`、`project_id` 只作为平台元数据透传给 worker 或日志诊断使用，第一版不参与表名/schema 名生成。

### `Mem0wrapRoutingCatalog`

router-owned catalog，负责：

- `api_key_hash -> ApiKeyContext`
- `shard_id -> BackendGroup`
- `connection_id -> BackendConnectionContext`
- backend group active primary/standby 状态
- route diagnostics

第一版 catalog 可来自 MaxScale 配置或只读 catalog 文件；后续可接 REST admin 或独立 control DB。

### `BackendConnectionContext`

router 下发给 worker 的本次请求 DB 连接上下文：

```cpp
struct BackendConnectionContext
{
    std::string connection_id;
    std::string shard_id;
    std::string database;
    std::string host;
    uint16_t    port {5432};
    std::string username;
    std::string password;          // Sensitive. Never log.
    std::string sslmode;
    std::string application_name;
    uint64_t    route_generation {0};
    int64_t     connect_timeout_ms {3000};
    int64_t     query_timeout_ms   {10000};
};
```

第一版可以由 catalog 直接提供完整连接信息；更安全的后续版本可以只在 catalog 中保存 secret 引用，由 MaxScale 在下发前从本地 secret store 或管控面拉取短期凭证。

### `reload-catalog` module command

`mem0wrap` router 暴露一个修改类 module command，用于管控面或测试 bootstrap 脚本通知 MaxScale 重新加载 catalog：

```text
mem0wrap reload-catalog <service-name>
```

实现要求：

- 重新读取 api key catalog 和 shard catalog。
- 校验 catalog 内 shard、backend group、Database 引用完整。
- 校验 backend connection context 字段和 secret 引用完整。
- 全部校验通过后原子替换 router 内存 catalog。
- 校验失败时保留旧 catalog。
- 不执行任何 DDL。

### `BackendGroup`

```cpp
struct BackendGroup
{
    std::string group_id;
    std::string active_primary_connection_id;
    std::string standby_connection_id;
};
```

第一版：

- reads use active primary
- writes use active primary
- standby only after catalog marks it as promoted active primary

### `Mem0ProtocolApiKeyValidator`

`mem0protocol` 内部的轻量校验步骤：

1. 解析 `Authorization: Token <api_key_hash>`。
2. 校验 header 存在。
3. 校验 scheme 等于 `Token`。
4. 校验 token 匹配 `hmac-sha256:<64 lower hex>-<16位database_id>`。
5. 同一 keep-alive session 中 api key token 变化时拒绝请求并关闭连接。
6. 把 token 放入 `Mem0RequestEnvelope.api_key_hash`。

它不生成 key、不计算 hash、不调用 catalog resolver、不生成 `ApiKeyContext`。

### `Mem0wrapApiKeyResolver`

`mem0wrap` router 内部的 api key token 后处理：

1. 从 `Mem0RequestEnvelope.api_key_hash` 查 topology 或后续 `Mem0wrapRoutingCatalog`。
2. 判断 key 是否存在且 active。
3. 从 shard topology 读取物理 database。
4. 从 token 后缀派生 `tenant_schema=user_<database_id>` 和 `tenant_role=mem0_tenant_<database_id>`。
5. 生成 `ApiKeyContext` 或当前 `WorkerTenant`。
6. 后续 operation、worker IPC 和日志只使用派生上下文，不传播原始 `sk-*` key。

### `Mem0wrapBackendPool`

router-owned special backend pool。当前实现名为 `BackendPool`，由 `Router` 创建并在 service 生命周期内持有：

- 启动一个专用 `mxb::Worker`，所有 pool、backend slot 和索引状态都在该 worker 上访问。
- `submit()` 从 frontend session 所在 worker 投递 `BackendPoolRequest` 到 pool worker；completion 再投递回原 session worker。
- 按 endpoint key `address:port` 查找 idle backend；同一 backend 内每次请求仍会下发完整 `SET_CONTEXT`，因此 database、tenant schema/role 和 provider 配置按请求更新。
- `submit()` 使用 admission control 限制已投递但尚未完成 `handle_submit()` 的请求数，默认上限等于 `backend_pool_max_backends`，避免 MaxScale worker message queue 无界堆积。
- 容量允许时创建新的 Python worker backend；每个 endpoint 的 backend 数受 `backend_pool_max_backends_per_endpoint` 限制，总数受 `backend_pool_max_backends` 限制。
- 容量满且其它 endpoint 有 idle backend 时，回收最老的其它 endpoint idle backend 后为新 endpoint 创建 backend。
- pool worker 内部按 slot id、endpoint 和 idle time 维护私有索引，避免常用路径扫描整个 backend 表。
- 所有 slot 忙且无法在 `backend_pool_max_backends_per_endpoint` / `backend_pool_max_backends` 限制内新建 backend 时，立即返回 `503 backend_pool_full`。
- backend submit 失败或 worker 回包标记失败时，slot 标记 failed，完成当前请求后移除。
- idle backend 按 `backend_pool_idle_timeout` 回收；`0s` 表示请求完成后不保留 idle backend。
- `diagnostics()` 暴露 backend pool stats。
- active request 按 `backend_request_timeout` 建立 pool-worker-owned dcall；超时后返回 `504 backend_request_timeout`，取消 dcall 并移除 failed worker。
- frontend session close 通过 `BackendPoolRequestHandle` 取消 active request；pool 发送 `CANCEL_REQUEST` frame 后终止 worker，避免把可能仍在执行 PostgreSQL 查询的进程归还到 idle pool。
- idle backend 复用前检查 process/channel health，不健康的 slot 会被移除并计入 health failure diagnostics。
- 当前 cancel 是 MaxScale 侧终止 worker 的可靠取消，不依赖 Python worker 协作式中断正在执行的查询。

状态：

```text
POOL_STOPPED -> POOL_RUNNING -> POOL_STOPPED
BACKEND_NEW -> ACTIVE -> IDLE -> ACTIVE
ACTIVE -> FAILED -> REMOVED
IDLE -> RECYCLED
```

当前统计字段：

- `worker_running`
- `worker_id`
- `pending_submits`
- `active_requests`
- `total_backends`
- `idle_backends`
- `max_backends_per_endpoint`
- `max_backends`
- `idle_timeout_seconds`
- `request_timeout_seconds`
- `backend_starts`
- `backend_failures`
- `backend_recycles`
- `backend_cancellations`
- `backend_health_failures`
- `pending_submit_rejects`

### `Mem0wrapRequestOperation`

`mem0wrap` session 内的一次 frontend request operation：

- 接收 `Mem0RequestEnvelope`。
- 通过 `Mem0wrapApiKeyResolver` 生成 `ApiKeyContext`。
- 从 routing catalog 解析 `BackendConnectionContext`。
- 向 `Mem0wrapBackendPool` 提交带 `WorkerRequestContext` 的请求。
- pool 选择或创建匹配 endpoint 的 backend，并在 backend 内先发送 `SET_CONTEXT`。
- `CONTEXT_READY` 后发送 `CLIENT_REQUEST`。
- completion 处理 `CLIENT_RESPONSE`。
- 处理 worker fatal、timeout、frontend close。

### `Mem0wrapBackend`

`mem0wrap` router 的特殊 backend endpoint：

- owns one Python worker process handle。
- owns IPC fd/socketpair。
- tracks active request and transient `READY/CONTEXT/RESPONSE` wait flags。
- exposes `submit()` to `BackendPool`。
- emits `CLIENT_RESPONSE` to the pool completion handler。
- current implementation restarts by replacing failed slots in `BackendPool`; graceful drain remains future work。

它不是通用 `SERVER`，也不产生 `BackendDCB`。第一版不要为它实现普通数据库 protocol。

### `Mem0wrapBackendConfigurator`

request-owned backend 配置步骤：

- 生成不包含明文 api key 的 `SET_CONTEXT` frame。
- frame 内包含 backend 连接地址和认证信息。
- 当前 v1 在 `Backend` 层只按 endpoint `address:port` 判断能否复用 worker；每次 request 都重新发送 `SET_CONTEXT`，让 worker 按本次 database、tenant schema/role 和 provider 配置执行。
- 后续 catalog 版本可比较 `connection_id/route_generation/backend_fingerprint`，一致时跳过部分重配置。
- `CONTEXT_READY` 后才允许发送 `CLIENT_REQUEST`。
- `CONTEXT_ERROR` 时返回 `503` 或 `500`，并根据错误类型决定 worker 是否可继续复用。

### 当前 `mem0wrap` native-process v1

当前 `mem0wrap` 模块实现了带 topology lookup 的 worker-backed router：

- module 名称为 `mem0wrap`，状态 `EXPERIMENTAL`。
- `protocols()` 只接受 `mem0protocol`。
- `diagnostics()` 返回 `native_process` mode、topology generation、shard 数量和 `backend_pool` stats。
- service 参数 `topology` 支持静态 include section 列表和 REST/runtime JSON；每个 shard 必须配置 `database`。
- service 参数支持 worker/backend/provider 配置：`backend_user`、`backend_password`、`worker_python`、`worker_script`、`mem0_source_dir`、`llm_*`、`embedding_*`。
- service 参数支持 backend pool runtime 配置：`backend_pool_max_backends_per_endpoint`、`backend_pool_max_backends`、`backend_pool_idle_timeout`、`backend_request_timeout`；`backend_pool_max_queue` 仅为兼容旧配置保留，已忽略。
- `Session::routeQuery()` 从 `GWBUF::ProtocolInfo` 读取 `RequestEnvelope`；缺失 envelope 时返回 `500`。
- 有效 request 先按 `api_key_hash` token 选择 route；未知 token 返回 `401`，topology 缺失或 shard 内没有唯一 running master 返回 `503`。
- route 成功时构造 `WorkerRequestContext`，包含 topology generation、server endpoint、shard database、tenant schema/role 和 provider 配置。
- `BackendPool` 在 service-level pool worker 内维护 Python backend slots，并通过 `HELLO/READY`、`SET_CONTEXT/CONTEXT_READY`、`CLIENT_REQUEST/CLIENT_RESPONSE` 完成请求；timeout/frontend-close cancel 会终止当前 worker 并替换 slot。
- `Session` 同一时间只允许一个 in-flight request；worker 回包按 request id 写回 `ResponseEnvelope` 并异步 flush 给 `mem0protocol`。
- `mem0wrap_mock` 保留为单元测试 helper，不再是正常 route 成功路径。

该 v1 的 backend pool 已具备基础排队、复用、失败替换、idle 回收、request timeout、frontend close cancel、idle health pruning 和 diagnostics；后续仍需补 catalog reload、graceful drain 和更完整的管理面诊断。

## 现有连接池复用评估

现有 MaxScale 持久连接池位于 `RoutingWorker::ConnectionPool`，关键约束是：

- pool group 按 `SERVER*` 分组。
- pool entry 持有 `mxs::BackendConnection*`。
- 连接对象背后是 `BackendDCB` 和协议 backend connection。
- 复用判断依赖 `BackendConnection::can_reuse()` / `reuse()`。
- 归还依赖 `Session::can_pool_backends()`、`BackendDCB::move_to_conn_pool()`、server `persistpoolmax/persistmaxtime`。
- pool 的 fd handler、hangup、close、stats 都围绕 DCB 生命周期。

因此第一版不复用现有连接池实现，也不修改它来支持 mem0 worker 进程。原因：

- mem0 worker backend 是进程和 IPC endpoint，不是数据库 protocol connection。
- 把进程伪装成 `BackendConnection/DCB` 会污染 DCB、SERVER、protocol 的语义。
- worker backend 需要 `SET_CONTEXT`、Python Memory 对象、PostgreSQL connection/pool 和 request-local context，复用条件和 DB 连接复用不同。
- 修改当前连接池会影响所有 MariaDB/PostgreSQL backend，风险过大。

可以复用的部分：

- 元信息命名：`backend_id`、`connection_id`、`route_generation`。
- 统计语义：`curr_size`、`max_size`、`times_empty`、`times_found`。
- 配置语义：最大池大小、最小 ready 数、idle max time、drain timeout。
- 管理面展示方式：按 backend/pool 输出 JSON diagnostics。
- 生命周期概念：idle、leased、draining、dead、close-by-backend。

当前实现：

- 已新增 `Mem0wrapBackendPool`，独立管理 mem0 worker backend。
- 内部结构借鉴连接池的容量、idle 和 diagnostics 语义，但不 include 或依赖私有 `RoutingWorker::ConnectionPool`。
- 如需后续统一展示，可以抽一个只读 stats DTO，而不是让进程池继承连接池。
- `SERVER` 元信息可以用于描述 PostgreSQL active primary connection，但不用于表示 mem0 worker backend。

### Python worker

新增脚本：

- `maxscale-mem0wrap-worker`
- `maxscale_mem0wrap_ipc.py`
- `maxscale_mem0wrap_routes.py`
- `maxscale_mem0wrap_stores.py`

worker 内职责：

- 运行 platform route adapter。
- 导入原生 `mem0.Memory`。
- 使用 direct PostgreSQL storage adapters。
- request-local 保存 tenant context 和当前 cursor，避免跨租户状态污染。
- endpoint database/user/password 变化时关闭旧 PostgreSQL connection 并重建 mem0 storage 配置；同 connection 不同 tenant 只做事务局部 schema/role 切换。

## ownership 规则

- `Mem0wrapRouter` owns service-level `BackendPool` and future `Mem0wrapRoutingCatalog`。
- 当前 `BackendPool` owns pool worker and backend slots。
- `Backend` owns child process handle and IPC fd/channel。
- `Mem0wrapSession` owns one in-flight request id and response callback path。
- Python worker owns one active PostgreSQL connection and one active mem0 `Memory`/storage configuration at a time。
- DB tenant context must be request-local even when PostgreSQL connection is reused。
- 后续引入 cancel/drain 时，如果 worker 仍有 pending PostgreSQL query，必须 cancel；cancel 失败则 kill/restart，不可直接归还。

## 线程安全约束

- session state 只能在 owner worker 上访问。
- IPC fd readiness 回调必须投递到 owning MaxScale worker。
- routing catalog 可以多线程读，更新需要 copy-on-write 或 mutex。
- 当前 `BackendPool` backend slots 只在 pool worker 上访问；session completion 必须投递回原 frontend session worker。
- late `CLIENT_RESPONSE` / `CONTEXT_READY` / `CONTEXT_ERROR` 必须按 request id 和 backend state 丢弃。
- 同一 mem0 worker backend 同一时间只服务一个 frontend request。
- worker 侧 context configure 必须串行执行，不能和 request handler 并发修改同一个 PostgreSQL connection/pool。

## 错误处理策略

### API key 错误

- 缺少 `Authorization`：`401`。
- 格式不是 `Token <key>`：`401`。
- key 不存在或 inactive：`401`。
- key route 找不到 backend group：`503`。

### Shard/backend 错误

- catalog 中存在 active primary：把 active primary 连接上下文下发给 worker。
- primary unavailable：worker 返回 DB connect/query error，当前请求失败。
- standby 已由管控面或监控链路标记为 promoted active primary：reload catalog 后使用新 active primary。
- primary unavailable 但未完成提升：返回 `503` 或 worker 连接失败后的 `503`。
- 第一版不做自动读写分离。

### Worker 错误

- worker start timeout：service readiness 失败或 pool 补进程失败。
- worker crash during request：当前 request 返回 `503`，worker 标记 DEAD。
- invalid IPC frame：当前 request 返回 `500`，worker kill/restart。
- frontend close：发送 cancel，超时后 kill worker。

### DB 错误

worker 的 direct PostgreSQL adapter 捕获 SQLSTATE、message、connection id 和 route generation。worker 决定是否补偿或返回 HTTP error；MaxScale 只接收最终 `CLIENT_RESPONSE`，不解析 SQL result。

## 配置项与默认值

当前已实现的 `mem0protocol` 配置项：

- `max_body_size`，默认 `16Mi`。
- `max_header_size`，默认 `64Ki`。
- `api_key_max_length`，默认 `512`。

当前已实现的 `mem0wrap` service 参数：

- `topology`，支持静态 include section 列表，也支持 REST/runtime JSON object。
- `backend_user` / `backend_password`，Python worker 连接 shard PostgreSQL database 使用的 broker login role。
- `worker_python`，默认 `python3`。
- `worker_script`，默认优先使用源码树脚本，其次使用安装目录 `maxscale-mem0wrap-worker`。
- `mem0_source_dir`，默认优先使用 build tree 解包的 vendored mem0 源码，其次使用安装目录 `share/maxscale/mem0wrap/mem0-2.0.1`。
- `llm_base_url` / `llm_api_key` / `llm_model`。
- `embedding_base_url` / `embedding_api_key` / `embedding_model` / `embedding_dimensions`，`embedding_dimensions` 默认 `1536`。
- `backend_pool_max_queue`，默认 `128`，可 runtime 修改但已忽略，仅用于兼容旧配置。
- `backend_pool_max_backends_per_endpoint`，默认 `50`，可 runtime 修改。
- `backend_pool_max_backends`，默认 `200`，可 runtime 修改。
- `backend_pool_idle_timeout`，默认 `300s`，可 runtime 修改；`0s` 表示请求完成后不保留 idle backend。

静态配置示例：

```ini
[server1]
type=server
address=127.0.0.1
port=3001

[server2]
type=server
address=127.0.0.1
port=3002

[shard1]
type=include
servers=server1,server2
database=mem0_shard1
key_hashes=hmac-sha256:aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa-ab12cd34ef56gh78,hmac-sha256:bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb-cd34ef56gh78ij90

[Mem0wrap-Service]
type=service
router=mem0wrap
topology=shard1
backend_user=mem0_broker
backend_password=mem0_broker_password
llm_base_url=https://provider.example.com/v1
llm_api_key=provider-key
llm_model=model
embedding_base_url=https://provider.example.com/v1
embedding_api_key=provider-key
embedding_model=embedding-model
embedding_dimensions=1536
backend_pool_max_backends_per_endpoint=50
backend_pool_max_backends=200
backend_pool_idle_timeout=300s
```

REST/runtime topology 示例：

```json
{
  "schema_version": 1,
  "generation": 12,
  "shards": {
    "shard1": {
      "database": "mem0_shard1",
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

完整 listener/service 配置示例：

```ini
[Mem0-Listener]
type=listener
service=Mem0wrap-Service
protocol=mem0protocol
port=8080
ssl=true
ssl_key=/etc/maxscale/mem0protocol-key.pem
ssl_cert=/etc/maxscale/mem0protocol-cert.pem
mem0protocol.max_body_size=16Mi
mem0protocol.max_header_size=64Ki
mem0protocol.api_key_max_length=512

[Mem0wrap-Service]
type=service
router=mem0wrap
topology=shard1
backend_user=mem0_broker
backend_password=mem0_broker_password
worker_python=python3
embedding_dimensions=1536
llm_base_url=https://provider.example.com/v1
llm_api_key=provider-key
llm_model=model
embedding_base_url=https://provider.example.com/v1
embedding_api_key=provider-key
embedding_model=embedding-model
```

后续目标配置会在此基础上增加 `worker_start_timeout`、`request_timeout`、`ipc_frame_max_size`、catalog 路径和 secret resolver 参数。

Shard catalog example:

```json
{
  "shards": [
    {
      "shard_id": "shard_001",
      "database": "mem0_001",
      "backend_group": "bg_001",
      "active_primary_connection_id": "pg1-primary",
      "standby_connection_id": "pg2-standby"
    }
  ],
  "connections": [
    {
      "connection_id": "pg1-primary",
      "host": "pg1.example.internal",
      "port": 5432,
      "database": "mem0_001",
      "username": "mem0_key_001",
      "password_secret": "file:/etc/maxscale/secrets/mem0_key_001_pg_password",
      "sslmode": "require"
    },
    {
      "connection_id": "pg2-standby",
      "host": "pg2.example.internal",
      "port": 5432,
      "database": "mem0_001",
      "username": "mem0_key_001",
      "password_secret": "file:/etc/maxscale/secrets/mem0_key_001_pg_password",
      "sslmode": "require"
    }
  ]
}
```

API key catalog example:

```json
{
  "keys": [
    {
      "api_key_id": "key_001",
      "api_key_hash": "hmac-sha256:...",
      "tenant_id": "tenant_001",
      "org_id": "org_001",
      "project_id": "project_001",
      "shard_id": "shard_001",
      "active": true
    }
  ]
}
```

## 管控面与测试 bootstrap

api key 创建、后端 Database 选择、表结构创建和 schema migration 不放在 MaxScale 数据面内。未来由外部管控面负责：

- 创建原始 api key，并保证 16 位 `database_id` 唯一。
- 对原始随机值计算 HMAC-SHA256，生成 `hmac-sha256:<64 lower hex>-<16位database_id>` token。
- 选择 `shard_id/backend_group/shard_database`；tenant schema 和 role 由 token 后缀派生。
- 分配 PostgreSQL 连接地址、用户、密码或 secret 引用。
- 在目标 Database 中安装或校验 `vector`、`age` 等扩展。
- 创建或迁移 `mem0_vector`、`mem0_history`、`mem0_graph` 以及索引。
- 原子更新当前 topology；后续 catalog 版本再更新 `mem0wrap_api_key_catalog` 和 `mem0wrap_shard_catalog`。
- 调用 MaxScale 管理 API 通知 `mem0wrap` router reload topology/catalog。

MaxScale 只消费这些结果：

- 启动时读取 topology。
- reload 时重新读取 topology 并原子替换内存路由表；无效更新保留旧 snapshot。
- 校验 topology 的 shard、server 和 key token 格式。
- 请求到来时把 backend connection context 和 tenant context 下发给 worker。
- 不在 frontend 请求路径上创建 api key、Database、表或索引。

测试阶段由 mem0wrap 专用 schema/bootstrap 脚本充当管控面的最小替身，负责创建 tenant schema、tenant role、vector/history/graph 表结构以及 topology 配置输入。

```bash
python3 system-test/scripts/mem0_locomo_runner.py \
  --maxscale-router mem0wrap \
  --client-api-key "hmac-sha256:aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa-tenant0000000001" \
  --embedding-dimensions 1024 \
  --conversation-limit 1 \
  --session-limit 2 \
  --question-limit 5
```

脚本执行顺序：

1. 校验 `psql` 可用和目标 PostgreSQL 可连接。
2. 校验或创建测试所需 extension。
3. 创建 tenant schema、tenant role、vector/history/message 表和必要授权。
4. 生成包含静态 topology include section 的 MaxScale 配置。
5. 启动 MaxScale 并通过 `mem0protocol + mem0wrap` 执行 add/search/eval。

## PostgreSQL schema

每个 api key 对应的 Database 内三张逻辑表：

bootstrap 脚本和未来管控面负责执行 DDL；MaxScale native router 不执行 DDL，也不作为 schema bootstrap 的 DB client。

### `mem0_vector`

```sql
CREATE TABLE mem0_vector (
    id          UUID PRIMARY KEY,
    embedding   vector(1536) NOT NULL,
    data        TEXT NOT NULL,
    hash        TEXT,
    user_id     TEXT,
    agent_id    TEXT,
    app_id      TEXT,
    run_id      TEXT,
    actor_id    TEXT,
    role        TEXT,
    memory_type TEXT NOT NULL DEFAULT 'semantic',
    source      TEXT,
    metadata    JSONB NOT NULL DEFAULT '{}',
    created_at  TIMESTAMPTZ NOT NULL DEFAULT now(),
    updated_at  TIMESTAMPTZ NOT NULL DEFAULT now(),
    deleted_at  TIMESTAMPTZ
);
```

Indexes:

```sql
CREATE INDEX mem0_vector_user_created_idx
    ON mem0_vector (user_id, created_at DESC)
    WHERE deleted_at IS NULL;

CREATE INDEX mem0_vector_user_agent_created_idx
    ON mem0_vector (user_id, agent_id, created_at DESC)
    WHERE deleted_at IS NULL;

CREATE INDEX mem0_vector_user_run_created_idx
    ON mem0_vector (user_id, run_id, created_at DESC)
    WHERE deleted_at IS NULL;

CREATE INDEX mem0_vector_user_agent_run_idx
    ON mem0_vector (user_id, agent_id, run_id)
    WHERE deleted_at IS NULL;

CREATE INDEX mem0_vector_app_created_idx
    ON mem0_vector (app_id, created_at DESC)
    WHERE deleted_at IS NULL AND app_id IS NOT NULL;

CREATE INDEX mem0_vector_source_created_idx
    ON mem0_vector (source, created_at DESC)
    WHERE deleted_at IS NULL AND source IS NOT NULL;

CREATE INDEX mem0_vector_hash_scope_idx
    ON mem0_vector (hash, user_id, agent_id, run_id)
    WHERE deleted_at IS NULL AND hash IS NOT NULL;

CREATE INDEX mem0_vector_updated_idx
    ON mem0_vector (updated_at DESC)
    WHERE deleted_at IS NULL;

CREATE INDEX mem0_vector_metadata_gin_idx
    ON mem0_vector USING gin (metadata jsonb_path_ops);

CREATE INDEX mem0_vector_embedding_hnsw_idx
    ON mem0_vector USING hnsw (embedding vector_cosine_ops)
    WHERE deleted_at IS NULL;
```

查询覆盖：

- `get(memory_id)` 走 primary key。
- `get_all(user_id)` 走 `mem0_vector_user_created_idx`。
- `get_all(user_id, agent_id)` 走 `mem0_vector_user_agent_created_idx`。
- session/run 查询走 `mem0_vector_user_run_created_idx` 或 `mem0_vector_user_agent_run_idx`。
- vector search 先用 `user_id/agent_id/run_id/metadata` 过滤候选，再用 HNSW 做相似度排序。
- add/update 的重复检测走 `mem0_vector_hash_scope_idx`。

### `mem0_history`

```sql
CREATE TABLE mem0_history (
    id          UUID PRIMARY KEY,
    memory_id   UUID NOT NULL,
    event       TEXT NOT NULL,
    old_memory  TEXT,
    new_memory  TEXT,
    user_id     TEXT,
    agent_id    TEXT,
    app_id      TEXT,
    run_id      TEXT,
    actor_id    TEXT,
    role        TEXT,
    input       JSONB,
    metadata    JSONB NOT NULL DEFAULT '{}',
    created_at  TIMESTAMPTZ NOT NULL DEFAULT now(),
    updated_at  TIMESTAMPTZ,
    is_deleted  BOOLEAN NOT NULL DEFAULT false
);
```

Indexes:

```sql
CREATE INDEX mem0_history_memory_created_idx
    ON mem0_history (memory_id, created_at DESC);

CREATE INDEX mem0_history_user_agent_run_created_idx
    ON mem0_history (user_id, agent_id, run_id, created_at DESC);

CREATE INDEX mem0_history_event_created_idx
    ON mem0_history (event, created_at DESC);

CREATE INDEX mem0_history_metadata_gin_idx
    ON mem0_history USING gin (metadata jsonb_path_ops);
```

### `mem0_graph`

对产品层暴露为 graph 表：

```sql
CREATE TABLE mem0_graph (
    memory_id   UUID PRIMARY KEY,
    user_id     TEXT,
    agent_id    TEXT,
    app_id      TEXT,
    run_id      TEXT,
    actor_id    TEXT,
    entity_names TEXT[] NOT NULL DEFAULT '{}',
    relation_names TEXT[] NOT NULL DEFAULT '{}',
    entities    JSONB NOT NULL DEFAULT '[]',
    relations   JSONB NOT NULL DEFAULT '[]',
    metadata    JSONB NOT NULL DEFAULT '{}',
    created_at  TIMESTAMPTZ NOT NULL DEFAULT now(),
    updated_at  TIMESTAMPTZ NOT NULL DEFAULT now(),
    deleted_at  TIMESTAMPTZ
);
```

Indexes:

```sql
CREATE INDEX mem0_graph_user_agent_run_idx
    ON mem0_graph (user_id, agent_id, run_id)
    WHERE deleted_at IS NULL;

CREATE INDEX mem0_graph_user_created_idx
    ON mem0_graph (user_id, created_at DESC)
    WHERE deleted_at IS NULL;

CREATE INDEX mem0_graph_entity_names_gin_idx
    ON mem0_graph USING gin (entity_names);

CREATE INDEX mem0_graph_relation_names_gin_idx
    ON mem0_graph USING gin (relation_names);

CREATE INDEX mem0_graph_entities_gin_idx
    ON mem0_graph USING gin (entities jsonb_path_ops);

CREATE INDEX mem0_graph_relations_gin_idx
    ON mem0_graph USING gin (relations jsonb_path_ops);

CREATE INDEX mem0_graph_metadata_gin_idx
    ON mem0_graph USING gin (metadata jsonb_path_ops);
```

如果启用 AGE：

- bootstrap 创建 `age` extension。
- bootstrap 创建 AGE graph，例如 `mem0_age_graph`。
- `mem0_graph` 保存 memory 到 graph document 的快照和索引。
- AGE graph 保存可遍历实体关系。

## IPC 协议

当前实现分为两层：

- core 私有 IPC 层：已实现，位于 `maxscale::ipc`，只处理 socket、frame 边界、buffer 和 worker poll 事件。
- mem0wrap 业务协议层：已实现 JSON payload frame，定义 `HELLO/READY`、`SET_CONTEXT/CONTEXT_READY/CONTEXT_ERROR`、`CLIENT_REQUEST/CLIENT_RESPONSE`、`CANCEL_REQUEST`、`LOG`、`FATAL`。

Transport 第一版使用每个 backend 一个 Unix `socketpair(AF_UNIX, SOCK_STREAM)`。core helper 创建的 fd 已设置 non-blocking 和 close-on-exec。`Backend` 使用 `posix_spawnp` file actions 把 child-side fd `dup2` 到固定 fd `3`，然后执行：

```text
<worker_python> <worker_script> --ipc-fd 3 --mem0-source <mem0_source_dir>
```

当前 core frame header：

```text
uint32_t frame_len_be
uint16_t frame_type_be
uint16_t flags_be
uint64_t request_id_be
payload bytes
```

约束：

- `frame_len` 包含 length 字段之后的 header 和 payload，即 `12 + payload_size`。
- core IPC 不定义 magic/version/session_id/message_id，也不理解 mem0wrap 业务 message type。
- payload 对 core IPC 完全 opaque；mem0wrap 业务 payload 使用 compact JSON，便于 C++/Python 联调和错误排查。
- 最大 frame size 由 `FrameDecoder`/`Channel` 构造参数控制，默认 16 MiB；后续如暴露 `ipc_frame_max_size` 参数，应传入该参数。
- frame 长度小于 12 或超过上限时 decoder 返回错误，channel 调用 `on_error` 并关闭 fd。

当前 core `Channel` 行为：

- owns parent-side fd。
- 注册到指定 `mxb::Worker` epoll。
- 监听 `EPOLLIN | EPOLLRDHUP | EPOLLHUP | EPOLLERR`，有待写数据时追加 `EPOLLOUT`。
- 支持 input buffer、output queue、partial read、partial write、multiple frames in one read。
- callbacks 为 `on_frame`、`on_closed`、`on_error`。

当前 mem0wrap 业务层 frame types：

- `HELLO = 1`
- `READY = 2`
- `SET_CONTEXT = 3`
- `CONTEXT_READY = 4`
- `CONTEXT_ERROR = 5`
- `CLIENT_REQUEST = 6`
- `CLIENT_RESPONSE = 7`
- `CANCEL_REQUEST = 8`
- `FATAL = 9`
- `LOG = 10`

`SET_CONTEXT` 包含：

- `generation`
- `endpoint.server_name`
- `endpoint.address`
- `endpoint.port`
- `endpoint.database`
- `endpoint.backend_user`
- `endpoint.backend_password`
- `tenant.shard_id`
- `tenant.schema`
- `tenant.role`
- `providers.llm_*`
- `providers.embedding_*`

`CLIENT_REQUEST` 包含：

- method
- path
- query params
- headers
- body
- request id

worker 收到 `SET_CONTEXT` 后：

1. 校验 endpoint、database、tenant schema/role 等必填字段。
2. 如果 `MEM0WRAP_WORKER_MOCK=1`，只保存 context 并返回 `CONTEXT_READY`。
3. 否则按 endpoint 配置持久 PostgreSQL 连接，并按 provider 配置懒加载原生 `mem0.Memory`。
4. 成功返回 `CONTEXT_READY`，失败返回 `CONTEXT_ERROR`。

`CLIENT_REQUEST` 只在 `CONTEXT_READY` 后发送。第一版同一 backend 同一时间只处理一个 frontend request。

## Worker backend 绑定和租户切换

worker 启动后加载 vendored mem0 源码路径和 MaxScale route/storage adapter。当前 `BackendPool` 是 service-level pool：router session 把请求投递到 pool worker，pool worker 针对 endpoint `address:port` 复用或创建 Python backend slot。

router 每次请求执行：

1. 根据 `api_key_hash` 找到 shard。
2. 在 shard server candidate set 中选择当前唯一 running master。
3. 读取 shard 物理 database。
4. 从 token 后缀派生 tenant schema/role。
5. 构造 `WorkerRequestContext`。
6. 将 `BackendPoolRequest` 投递给 service-level `BackendPool`。
7. pool 优先选择同 endpoint idle backend；否则按容量创建新 backend，或在总容量满时回收其它 endpoint idle backend。
8. 如果 worker backend 还未启动，启动并等待 `READY`。
9. 每次请求都发送 `SET_CONTEXT`，收到 `CONTEXT_READY` 后发送 `CLIENT_REQUEST`。

worker 维护：

- active endpoint key：address、port、database、backend user/password。
- persistent PostgreSQL connection。
- mem0 `Memory` object，按 provider key 复用。
- request-local context 和 cursor，通过 `contextvars` 暴露给 storage adapter。

切换规则：

- 如果 endpoint `address:port` 一致，复用 Python worker；本次 database、tenant schema/role 和 provider 配置仍通过新的 `SET_CONTEXT` 下发。
- 如果 endpoint 不一致，pool 会尝试寻找或创建匹配 endpoint 的 backend；总容量满时只回收其它 endpoint 的 idle backend，不抢占 active backend。
- 如果所有可用 backend 都 busy 且无法在池容量限制内新建 backend，请求立即返回 `503 backend_pool_full`。
- backend submit 失败或 worker 失败时，当前请求返回 `503`，slot 标记 failed 并在安全点移除；后续新请求可触发创建替代 backend。
- 同一 backend 不允许并发处理两个 frontend request；session 层也会拒绝同 session 第二个 in-flight request。
- 请求执行时 worker 使用事务局部 schema/role 切换：

```sql
BEGIN;
SET LOCAL ROLE "mem0_tenant_<id>";
SELECT set_config('search_path', '"user_<id>", extensions', true);
-- mem0 SQL work
COMMIT;
```

安全约束：

- backend password 不写入普通日志。
- IPC debug dump 必须脱敏 password。
- `CLIENT_RESPONSE` 不包含 backend 连接信息。
- worker crash log 不应打印完整 DSN。
- 第一版可使用长效 DB 密码；后续管控面可以改成短期凭证或 secret reference。

## Platform route adapter

worker 内 `maxscale_mem0wrap_routes.py` 负责把 platform route 转成 mem0 core 调用。

第一版必须支持：

- `GET /v1/ping/`
- `POST /v1/memories/`
- `POST /v3/memories/add/`
- `GET /v1/memories/`
- `POST /v1/memories/`
- `POST /v1/memories/search/`
- `POST /v1/search/`
- `POST /search`
- `POST /v3/memories/`
- `POST /v3/memories/search/`
- `GET /v1/memories/{memory_id}/`
- `PUT /v1/memories/{memory_id}/`
- `DELETE /v1/memories/{memory_id}/`
- `GET /v1/memories/{memory_id}/history/`
- `POST /v1/memories/reset/`
- `POST /v1/reset/`
- `POST /reset`

route adapter 只做 platform HTTP 到 mem0 core 的参数映射，不实现业务 workflow。

## Storage adapter

worker 内 `maxscale_mem0wrap_stores.py` 提供：

- `MaxScalePostgresConnection`
- `MaxScalePostgresVectorStore`
- `MaxScalePostgresHistoryStore`
- `MaxScalePostgresGraphStore`

这些 adapter：

- 直接连接 `SET_CONTEXT` 指定的 PostgreSQL endpoint 和 shard database。
- 从 request-local context 获取 tenant schema/role，并从 `MaxScalePostgresConnection` 获取当前事务 cursor。
- 在每个 request transaction 内用 `SET LOCAL ROLE` 和 `search_path` 切换租户。
- 按 mem0 vector/history/graph 操作构造 SQL 并在 worker 内执行。
- 将 `user_id/agent_id/app_id/run_id/data/created_at` 等写入显式字段。
- 将额外字段写入 `metadata`。
- 不允许从请求体覆盖 backend host/user/password。
- endpoint 切换时必须关闭旧连接，避免连接串库；同 endpoint 不同 tenant 请求必须只通过事务局部设置隔离。

## backward compatibility 影响

legacy C++ mem0 模块已移除。mem0 对外入口统一为 `protocol=mem0protocol` + `router=mem0wrap`。

`mem0wrap` 与旧 C++ mem0 schema 不共用表。需要独立 bootstrap。旧数据迁移作为后续任务。

旧 C++ mem0 bootstrap 工具已移除；测试和未来管控面只负责 mem0wrap tenant schema/bootstrap。

worker backend 直连 PostgreSQL 后，`mem0wrap` 不复用旧 `VectorBackend/HistoryBackend/GraphBackend` 的 PostgreSQL session 代码。

对外 HTTP 目标兼容 `MemoryClient(api_key, host)` 核心 memory API；platform 的 project/export/webhook/feedback 不作为第一版目标。

## 实施状态和后续步骤

已完成：

1. 增加需求文档和 native design 文档。
2. 增加 `mem0protocol` module，并接入 `server/modules/protocol/CMakeLists.txt`。
3. 实现 `Mem0ClientConnection` 的 read/parse/route/reply 状态机。
4. 增加 `RequestEnvelope` 和 `ResponseEnvelope` protocol info。
5. 在 `mem0protocol` 层解析 HTTP request、query params、headers 和 body framing。
6. 在 `mem0protocol` 层验证 `Authorization: Token hmac-sha256:<64 lower hex>-<16位database_id>` 的协议格式和 keep-alive api key token 一致性。
7. 增加 `mem0wrap` router module，并接入 `server/modules/routing/CMakeLists.txt`。
8. 增加 `mem0wrap` shard-scoped topology 参数、INI include section 解析、REST JSON 解析、round-trip persistence 和 runtime update 校验。
9. 增加 `mem0wrap` route selector：`api_key_hash token -> shard -> 当前唯一 running master -> shard_database + tenant_schema + tenant_role`。
10. 移除 route selector 中的 shard assert，缺失 shard 时返回 `invalid_topology` 错误。
11. 增加 `mem0wrap` mock response helper，用于单元测试 route decision 和响应 envelope。
12. 增加 core 私有 IPC codec/channel C++ 实现，并接入 `maxscale-common`。
13. vendor `/workspaces/mem0` 最新稳定 tag `v2.0.1` 到 `3rd/mem0-2.0.1.tar.gz`，并增加 SHA256 校验。
14. 增加 `mem0_python_source` CMake target，构建时解包 vendored mem0 source，安装时只安装 `mem0` 包、`pyproject.toml` 和 `LICENSE`。
15. 将 shard topology 从 `database=user_<database_id>` 改为显式 `shard.database`，token 后缀只派生 `tenant_schema` 和 `tenant_role`。
16. 增加 mem0wrap worker protocol payload 编码/解析。
17. 增加 Python backend process spawn，通过 fd 3 和 worker 交换 IPC frame。
18. 增加 Python worker、route adapter、request-local context 和 PostgreSQL vector/history/graph adapter。
19. 增加 service-level `BackendPool`，支持 per-endpoint/total backend cap、pool-full rejection、failed backend replacement、idle backend recycle 和 diagnostics。
20. `Session::routeQuery()` 从 mock response 路径切换到 `BackendPool::submit()`，异步回写 worker `CLIENT_RESPONSE`。

下一批实现：

1. 增加 `ApiKeyContext` 和 routing catalog 数据结构，用于 active/inactive、secret 引用和 catalog reload。
2. 增加 shard/backend group/connection catalog、`BackendConnectionContext` 和 secret resolver。
3. 增加 `reload-catalog` module command。
4. 在当前 `BackendPool` 基础上补 graceful drain、catalog-aware health 和更细的 per-backend diagnostics。
5. 将当前 endpoint `address:port` 复用规则推广为 catalog-aware lease/return/reconfigure 规则。
6. 扩展测试 bootstrap 脚本，创建测试 api key、catalog、DB secret、tenant role/schema、表结构和索引，并调用 `reload-catalog`。
7. 增加 system tests。
8. 用 `MemoryClient(host=maxscale)` 做真实 PostgreSQL/provider smoke test。
9. 做 `/workspaces/mem0` direct 与 MaxScale native AB 对比。

## 后续开发顺序

从当前 native-process v1 继续，按控制面优先：

1. API key + routing catalog。
2. `reload-catalog` module command。
3. connection catalog + secret resolver。
4. 测试 bootstrap 脚本。
5. `BackendPool` catalog-aware reconfigure / drain / cancel。
6. graceful drain、catalog-aware cancel/health check。
7. real PostgreSQL tenant schema/role bootstrap。
8. full `MemoryClient` API。
9. reset/entities shim。
10. failover 和 sharding 验证。

## 测试策略

当前已落地测试：

- `mem0protocol_info`：验证 request/response protocol info carrying structured envelope。
- `mem0protocol_parser`：验证 api key header、body shape、header/body limit、query/path/body 解析。
- `mem0protocol_response`：验证 HTTP response 构造。
- `mem0protocol_mock_router`：验证 `mem0protocol` 到 mock router 的基本集成路径。
- `mem0wrap_topology`：验证 include-section/REST topology、shard database、tenant schema/role 派生、master 选择和错误路径。
- `mem0wrap_worker_protocol`：验证 worker context/request payload 编码和 response payload 解析。
- `mem0wrap_backend_pool`：验证 submit admission control、per-endpoint pool-full rejection、total limit 下回收其它 endpoint idle backend、failed backend replacement、request timeout、active cancel、idle health pruning 和后续请求可重新创建 backend。
- `mem0wrap_mock`：验证测试 helper response 不泄露原始 `sk-*` key，并返回 route decision。
- `test_ipc`：验证 socketpair flags、frame partial/coalesced decode、oversized frame reject、worker add/remove、peer close、partial write。

### 方案 1

#### 单元测试点

C++ parser、command、backend SQL builder。

#### 集成测试点

当前 MaxScale mem0wrap tests。

#### 回归测试点

现有 `mem0protocol_*`、`mem0wrap_*` 和 `mem0wrap` system smoke。

#### 并发/竞态/异常路径测试

现有 backend timeout、reset gate、graph late result。

#### 边界条件

platform API drift。

#### mock/stub/fake 的建议

继续使用 fake command runtime。

#### 哪些必须先写测试，哪些可以后补

新增 mem0wrap route/worker 行为前必须补对应单元或 system smoke。

### 方案 2

#### 单元测试点

HTTP proxy forwarding。

#### 集成测试点

MaxScale -> sidecar HTTP。

#### 回归测试点

platform route compatibility。

#### 并发/竞态/异常路径测试

sidecar crash、connect timeout。

#### 边界条件

难覆盖 MaxScale 进程池租用、请求级 backend 切换和 catalog generation 更新。

#### mock/stub/fake 的建议

fake sidecar。

#### 哪些必须先写测试，哪些可以后补

sidecar failure tests 必须先写。

### 方案 4

#### 单元测试点

- `mem0protocol` HTTP request parser。
- `mem0protocol` body parser。
- `mem0protocol` api key format validator。
- `mem0protocol` keep-alive api key consistency。
- `Mem0RequestEnvelope` / `Mem0ResponseEnvelope` packet encoding。
- routing catalog lookup。
- shard assignment。
- `reload-catalog` 失败时保留旧 catalog。
- backend connection context 生成和脱敏。
- `Mem0wrapBackendPool` capacity/recycle/failure handling and future drain。
- `BackendPool` / `Backend` state transition。
- worker backend fingerprint 比较。
- IPC frame codec。
- process state machine。
- lease RAII。
- stale response filtering。
- table SQL builder。

#### 集成测试点

- `router=mem0wrap` + fake worker backend。
- `mem0protocol` + filter + `mem0wrap` router + fake backend 链路。
- bootstrap 脚本创建 api key catalog、shard catalog、DB secret、表和索引。
- bootstrap 脚本调用 `reload-catalog` 后 MaxScale 能识别新 key。
- fake worker + `SET_CONTEXT`。
- real worker backend context switch。
- real worker + PostgreSQL pgvector。
- real worker + PostgreSQL AGE。

#### 回归测试点

- `MemoryClient(api_key, host)` init/add/search/get_all。
- update/delete/history。
- entities reset shim。

#### 并发/竞态/异常路径测试

- pool exhaustion。
- frontend close while DB query in flight。
- worker crash during request。
- primary backend down。
- standby present but not promoted。
- api key inactive。
- catalog reload with invalid hash, missing shard, missing backend, missing table/index。
- catalog reload with unreadable DB secret。
- leased worker switches from backend A to backend B。
- leased worker sees same backend generation and reuses pool。
- same backend handles tenant A then tenant B without schema/role leakage。
- same keep-alive session changes api key。
- late worker response after cancel。

#### 边界条件

- missing `Authorization`。
- invalid `Token` format。
- unknown key。
- no route for key。
- graph disabled。
- empty `agent_id`。
- only `run_id` supplied。
- OpenClaw-style `user_id` containing `:agent:`。

#### mock/stub/fake 的建议

- `FakeRoutingCatalog`
- `FakeWorkerProcess`
- `FakeSecretResolver`
- `FakeBackendConnectionContext`
- fake provider for LLM/embedding
- live PostgreSQL only for final gates

#### 哪些必须先写测试，哪些可以后补

必须先写：

- `mem0protocol` api key format validation。
- `mem0wrap` api key catalog validation。
- catalog route lookup。
- `Mem0wrapBackendPool` lifecycle（基础 capacity/recycle/failure tests 已落地，drain/cancel 仍需补）。
- IPC codec。
- `SET_CONTEXT` / `CONTEXT_READY` / `CONTEXT_ERROR` roundtrip。
- backend context failure。
- fake ping request。

可以后补：

- full AB parity。
- AGE lifecycle。
- failover soak。

## 验收标准

当前已验证状态：

- `protocol=mem0protocol` 能解析 mem0 platform 风格 HTTP request，并验证 api key header 格式。
- `protocol=mem0protocol` 能把 request envelope 转发到 `router=mem0wrap`。
- `router=mem0wrap` 能根据 topology 选择 shard database、当前唯一 running master、tenant schema 和 tenant role。
- `router=mem0wrap` 能启动 Python worker，通过 `HELLO`、`SET_CONTEXT`、`CLIENT_REQUEST` 收到 `CLIENT_RESPONSE`。
- `router=mem0wrap` 能启动 service-level `BackendPool`，并通过 pool 完成 worker request handoff。
- core IPC C++ 层能创建 socketpair、编码/解码 frame、处理 partial read/write、peer close 和 oversized frame。
- vendored mem0 `v2.0.1` archive 无 `.git`，SHA256 校验通过，CMake 可解包并安装所需源码。
- `/workspaces/run2` 中 `mem0wrap`、`mem0protocol` 和 `pp_sqlite` 能被 MaxScale 配置检查和短时启动加载。

第一阶段：

- `protocol=mem0protocol` 能承接 `MemoryClient` HTTP 请求。
- `protocol=mem0protocol` 能解析 mem0 platform request/body，并验证 api key header 格式。
- `protocol=mem0protocol` 能把请求通过 filter 链转发到 `router=mem0wrap`。
- `router=mem0wrap` 能对 api key token 做 topology/catalog/active 检查并选中 shard database、tenant schema 和 tenant role。
- `router=mem0wrap` 保持 `client -> filter -> router -> backend` 链路。
- `router=mem0wrap` 能生成 backend connection context 并传给 worker backend。
- `router=mem0wrap` 能通过 module command reload catalog。
- reload 失败时旧 catalog 继续生效。
- `router=mem0wrap` 能启动 `Mem0wrapBackendPool`，并暴露 backend/recycle/failure diagnostics。
- `GET /v1/ping/` 经 mem0 worker backend 返回。
- unknown api key 返回 401。
- missing shard 返回 503。

第二阶段：

- `MemoryClient(api_key, host).add/search/get_all` 成功。
- 数据写入 api key 对应 Database。
- `mem0_vector/mem0_history/mem0_graph` 三张表存在。
- 表结构和索引由测试 bootstrap 脚本或未来管控面创建，不由 MaxScale 请求路径创建。
- `user_id/agent_id/app_id/run_id/data/created_at` 是显式字段。
- worker 直接连接 PostgreSQL，DB 请求不经过 MaxScale SQL proxy。

第三阶段：

- 一主一备 shard failover 路径可验证。
- 新 shard 可逐个加入，新 api key 分配到新 shard，老 key 不迁移。
- OpenClaw platform 使用方式能跑通 long-term/session/per-agent 场景。

## reviewer 关注点

- `mem0protocol` 是否只解析 HTTP/body、验证 api key header 格式、生成 request envelope，没有夹带 mem0 business workflow。
- `mem0protocol` 是否没有做 api key hash、catalog lookup、active 判断或 shard/backend 选择。
- `mem0wrap` 是否只消费 `api_key_hash` token，并避免传播原始 `sk-*` key。
- api key 是否不以明文存储。
- runtime 是否查显式 route table，而不是直接 hash 到 shard。
- `reload-catalog` 是否原子替换并在失败时保留旧 catalog。
- 是否保持 `client -> filter -> mem0wrap router -> mem0 worker backend` 链路。
- 是否没有修改 `RoutingWorker::ConnectionPool` 来容纳进程。
- `Mem0wrapBackendPool` 是否只复用连接池元信息语义，不依赖私有连接池实现。
- standby 是否不会在第一版承担读请求。
- backend password/DSN 是否脱敏，是否不会进普通日志或 frontend response。
- worker backend reconfigure 是否关闭旧连接池，避免串库。
- request-local context 是否避免跨 api key 污染。
- 三张表是否满足字段显式化。
- 表和索引创建是否只在 bootstrap/管控面完成，不进入数据面请求路径。
- 新增函数圈复杂度是否不超过 10。
- 类成员变量是否按项目要求垂直对齐并注释 owner/state/error/handle 类成员。

## QA 验证清单

- `MemoryClient(api_key, host)` 初始化成功。
- bootstrap 脚本能生成 catalog、创建三张表和索引，并调用 MaxScale reload。
- 缺少 `Authorization` 或格式错误时由 `mem0protocol` 返回 `401`。
- api key 不存在或 inactive 时由 `mem0wrap` 返回 `401`，错误清晰。
- 请求能经过 `mem0protocol`、filter 后进入 `mem0wrap`，再到 mem0 worker backend。
- worker 收到正确的 backend connection context。
- 同一 worker 切换不同 backend 时旧连接池被关闭。
- add 后 `mem0_vector` 中有对应 `user_id/data/created_at`。
- search 使用对应 api key 的 Database，不串库。
- get_all 按 `user_id` 返回。
- 同一个 api key 下不同 `agent_id` 可隔离查询。
- `run_id` 可表达 session memory。
- primary down 时请求失败或使用已提升 primary，行为可观测。
- 新增 shard 后新 key 可落新 shard，旧 key 不受影响。
- worker crash 后 pool 补进程。
- frontend close 后 worker direct PostgreSQL query 被 cancel 或 worker 被重启。
