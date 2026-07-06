# PostgreSQL Extended Query 消息组合场景分析

> 基于 `docs/postgres/pg_protocol_analysis.md` 与 PostgreSQL 17.9 源码（`src/backend/tcop/postgres.c`、`src/interfaces/libpq/fe-exec.c`、`src/interfaces/libpq/fe-protocol3.c`）联合分析

---

## 1. 核心结论速览

| 场景 | 消息序列（前端→后端） | 关键源码位置 | 读写分离代理注意点 |
|------|----------------------|-------------|------------------|
| A. 标准完整 Extended Query | `Parse | Bind | Describe | Execute | Sync` | `fe-exec.c:1788-1897` | 5 条消息必须发往同一后端 |
| B. 复用 Prepared Statement | `Bind | Describe | Execute | Sync` | `fe-exec.c:1662-1670`（`command=NULL`） | 必须路由到持有该 stmt 的后端 |
| C. 仅预解析（Prepare） | `Parse | Sync` | `fe-exec.c:1573-1604` | 只需保证 stmt 创建在目标后端 |
| D. 多次 Execute（分页/挂起） | `Parse | Bind | Execute(N) | Execute(N) | ... | Sync` | `postgres.c:2202-2324` | PortalSuspended 后必须 pin 同一后端 |
| E. 同一 Stmt 多组参数 | `Parse | Bind(p1) | Execute | Bind(p2) | Execute | Sync` | `postgres.c:1630-2062` | 每次 Bind 创建/覆盖 portal，须在 same backend |
| F. Pipeline 批量 | `Parse|Bind|Execute | Parse|Bind|Execute | ... | Sync` | `fe-exec.c:1891-1897` + `PQpipelineSync` | 多个 Sync 边界，错误后 skip till sync |
| G. Describe/Close 穿插 | `Parse|Bind | Describe('P') | Execute | Sync` | `fe-exec.c:2509-2630` | Describe/Close 依赖对象所在后端 |
| H. 错误恢复 | `Parse | Bind(错) | Execute(被忽略) | Sync | ReadyForQuery` | `postgres.c:4516-4517` + `4746-4747` | `ignore_till_sync` 状态必须跟踪 |

---

## 2. 场景详解

### 场景 A：标准完整 Extended Query（Parse + Bind + Execute + Sync）

**触发 API**：`PQexecParams`、`PQsendQueryParams`

**前端发送序列**（`fe-exec.c:PQsendQueryGuts`）：
```
P(Parse, stmt="", query, paramTypes)
B(Bind, portal="", stmt="", params, resultFormat)
D(Describe, type='P', name="")     -- 显式请求 RowDescription
E(Execute, portal="", max_rows=0) -- max_rows=0 表示取全部
S(Sync)                             -- 非 pipeline 模式自动追加
```

**后端处理**（`postgres.c:4775-4965`）：
```
Parse      → exec_parse_message     → ParseComplete('1')
Bind       → exec_bind_message      → BindComplete('2')
Describe   → exec_describe_portal_message → RowDescription('T') 或 NoData('n')
Execute    → exec_execute_message   → DataRow('D')... → CommandComplete('C')
Sync       → finish_xact_command    → ReadyForQuery('Z')
```

**源码依据**：
- `fe-exec.c:1780-1783` 注释明确说明：
  > "We will send Parse (if needed), Bind, Describe Portal, Execute, Sync"
- `fe-exec.c:1887` `pqPutInt(0, 4, conn)` —— libpq 标准 API 的 `max_rows` 固定为 0。

---

### 场景 B：复用 Prepared Statement（跳过 Parse）

**触发 API**：`PQexecPrepared`、`PQsendQueryPrepared`

**前端发送序列**：
```
B(Bind, portal="", stmt="my_stmt", params, resultFormat)
D(Describe, type='P', name="")
E(Execute, portal="", max_rows=0)
S(Sync)
```

**源码依据**：
- `fe-exec.c:1662-1670` 调用 `PQsendQueryGuts(conn, NULL, stmtName, ...)`，其中 `command=NULL`，因此跳过了 Parse 消息构造（`if (command)` 条件为假）。

**代理含义**：
- 代理必须维护 `stmt_name → backend` 映射，因为 Bind 依赖的 prepared statement 只在特定后端会话中存在。
- 如果代理想把同一 stmt 分发到多个后端，需要在每个候选后端重放 Parse。

---

### 场景 C：仅预解析（Prepare）

**触发 API**：`PQprepare`、`PQsendPrepare`

**前端发送序列**：
```
P(Parse, stmt="my_stmt", query, paramTypes)
S(Sync)
```

**源码依据**：
- `fe-exec.c:1573-1604`：只构造 Parse，然后追加 Sync（非 pipeline 模式）。
- `entry->queryclass = PGQUERY_PREPARE`。

**后端响应**：
```
ParseComplete('1')
ReadyForQuery('Z')
```

---

### 场景 D：多次 Execute（Portal Suspended / 分页获取）

**触发条件**：客户端显式发送 `Execute(portal, max_rows=N)` 且 `N > 0`

> **重要**：libpq 标准 API（`PQexecParams`、`PQexecPrepared`）的 `max_rows` 固定为 0，**不会**触发此场景。此场景需要：
> - 客户端自行构造协议消息；或
> - 使用支持 `fetchSize` 的驱动（JDBC、psycopg2、asyncpg 等）。

**消息序列**：
```
P(Parse) | B(Bind) | E(Execute, max_rows=100)
                     ← DataRow x100 + PortalSuspended('s')
E(Execute, max_rows=100)
                     ← DataRow x100 + PortalSuspended('s')
E(Execute, max_rows=100)
                     ← DataRow x50 + CommandComplete('C')
S(Sync)
                     ← ReadyForQuery('Z')
```

**后端源码依据**（`postgres.c:2096-2324`）：
```c
// 2202-2207
/*
 * If we re-issue an Execute protocol request against an existing portal,
 * then we are only fetching more rows rather than completely re-executing
 * the query from the start. atStart is never reset for a v3 portal, so we
 * are safe to use this check.
 */
execute_is_fetch = !portal->atStart;

// 2255-2261
completed = PortalRun(portal, max_rows, true, true, receiver, receiver, &qc);

// 2313-2317
if (!completed)
{
    /* Portal run not complete, so send PortalSuspended */
    if (whereToSendOutput == DestRemote)
        pq_putemptymessage(PqMsg_PortalSuspended);
    ...
}
```

**代理含义**：
- PortalSuspended 表示 portal 仍持有执行状态（cursor 位置、锁、快照）。
- 后续所有 Execute（同名 portal）必须路由到**同一后端**。
- 代理不应在 PortalSuspended 期间切换后端。

---

### 场景 E：同一 Prepared Statement 多组参数（多次 Bind + Execute）

**消息序列（Named Portal 版本）**：
```
P(Parse, stmt="s1", query)
B(Bind, portal="p1", stmt="s1", params_set_1)
E(Execute, portal="p1")
B(Bind, portal="p2", stmt="s1", params_set_2)
E(Execute, portal="p2")
C(Close, type='P', "p1")   -- 可选
C(Close, type='P', "p2")   -- 可选
S(Sync)
```

**消息序列（Unnamed Portal 版本）**：
```
P(Parse, stmt="", query)
B(Bind, portal="", stmt="", params_set_1)
E(Execute, portal="")
B(Bind, portal="", stmt="", params_set_2)  -- 覆盖上一个 unnamed portal
E(Execute, portal="")
S(Sync)
```

**后端源码依据**：
- `postgres.c:1630-2062` `exec_bind_message`：创建 portal，unnamed portal 会被下一个 unnamed Bind 覆盖。
- `postgres.c:2101-2324` `exec_execute_message`：按 portal_name 查找并执行。

**代理含义**：
- Bind 创建的 portal 只在当前后端会话中存在。
- 如果代理要支持 unnamed portal 覆盖，必须确保覆盖发生在同一后端。

---

### 场景 F：Pipeline 模式下的批量 Extended Query

**触发 API**：`PQenterPipelineMode` + `PQsendQueryParams` / `PQsendQueryPrepared` + `PQpipelineSync`

**消息序列**：
```
P | B | E          -- Query 1（无 Sync，因为 pipeline 模式）
P | B | E          -- Query 2
P | B | E          -- Query 3
S                  -- PQpipelineSync 发送的 Sync
P | B | E          -- Query 4
S                  -- 又一个 Sync
```

**前端源码依据**（`fe-exec.c:1891-1897`）：
```c
/* construct the Sync message if not in pipeline mode */
if (conn->pipelineStatus == PQ_PIPELINE_OFF)
{
    ... // 发送 Sync
}
```

**后端源码依据**（`postgres.c:4746-4747`）：
```c
if (ignore_till_sync && firstchar != EOF)
    continue;
```

**关键规则**：
1. **Sync 是 pipeline 的段边界**。每个 Sync 最终对应一个 `ReadyForQuery('Z')`。
2. **错误传播**：如果 Query 2 的 Bind 出错，后端设置 `ignore_till_sync = true`，Query 3 的 P/B/E 全部被丢弃（不处理、不响应），直到遇到 Sync，然后发一个 `ErrorResponse + ReadyForQuery`。
3. **Flush 请求**：`PQsendFlushRequest` 发送 `Flush('H')`，要求后端立即刷新输出缓冲区，但**不产生** `ReadyForQuery`。

**代理含义**：
- Pipeline 模式下，代理必须在消息边界处转发，不能按查询拆分后路由到不同后端（因为 prepared statement 和 portal 属于同一会话）。
- 需要维护 `pending_syncs` 计数，通过收到的 `ReadyForQuery` 数量确认 pipeline 完成。

---

### 场景 G：Describe / Close 穿插在 Extended Query 中

**触发 API**：`PQsendDescribePortal`、`PQsendDescribePrepared`、`PQsendClosePrepared`、`PQsendClosePortal`

**Describe Portal 序列**：
```
D(Describe, type='P', name="my_portal")
S(Sync)
```
**响应**：`RowDescription('T')` 或 `NoData('n')` + `ReadyForQuery('Z')`

**Describe Statement 序列**：
```
D(Describe, type='S', name="my_stmt")
S(Sync)
```
**响应**：`ParameterDescription('t')` + `RowDescription('T')` 或 `NoData('n')` + `ReadyForQuery('Z')`

**Close 序列**：
```
C(Close, type='S', name="my_stmt")
S(Sync)
```
**响应**：`CloseComplete('3')` + `ReadyForQuery('Z')`

**源码依据**：
- `fe-exec.c:2617-2622`：非 pipeline 模式下，Describe/Close 自动追加 Sync。
- `postgres.c:4921-4953`：处理 Describe；`postgres.c:4875-4919`：处理 Close。

**代理含义**：
- Describe/Close 只能作用于对象所在的后端，代理必须记录 `stmt_name → backend` 和 `portal_name → backend`。

---

### 场景 H：错误恢复（Skip Till Sync）

**消息序列示例**：
```
P(Parse, stmt="", "SELECT * FROM t")   -- 成功
B(Bind, portal="", stmt="")           -- 成功
E(Execute, portal="", max_rows=0)     -- 运行时出错（如表被删除）
                     ← ErrorResponse('E')
P(Parse, stmt="", "SELECT 1")         -- 被后端忽略！
B(Bind...)                            -- 被后端忽略！
S(Sync)                               -- 结束 skip 状态
                     ← ReadyForQuery('Z')
```

**后端源码依据**（`postgres.c:4500-4517` 与 `4746-4747`）：
```c
// 4516-4517：extended query 消息出错后设置 skip 标志
if (doing_extended_query_message)
    ignore_till_sync = true;

// 4746-4747：主循环中跳过所有消息直到 Sync
if (ignore_till_sync && firstchar != EOF)
    continue;

// 439-442：收到 Sync 后恢复正常
 case PqMsg_Sync:
     ignore_till_sync = false;
     ...
```

**关键细节**：
- 被跳过的消息**不会**产生任何完成响应（没有 ParseComplete、BindComplete 等）。
- 如果错误发生在 Sync 本身，不会进入 skip 模式，保证每个 Sync 最多对应一个 ReadyForQuery。
- 在 aborted transaction 中，只有包含 COMMIT/ROLLBACK 的 portal 才能执行（`postgres.c:2230-2236`）。

**代理含义**：
- 代理必须实现 `ignore_till_sync` 的等效状态机。
- 在 skip 期间，代理不应期待被跳过消息的响应。
- 错误响应后收到的第一个 `ReadyForQuery` 标志着恢复点。

---

## 3. 组合场景总图

```
┌─────────────────────────────────────────────────────────────────────┐
│                    Extended Query 消息组合全景                        │
├─────────────────────────────────────────────────────────────────────┤
│                                                                     │
│  【基础单元】                                                        │
│   Parse → Bind → [Describe] → Execute → [Close] → Sync             │
│                                                                     │
│  【组合 1：完整查询】                                                │
│   P | B | D | E | S                                                 │
│   ← 1 | ← 2 | ← T/n | ← D...C/s | ← Z                              │
│                                                                     │
│  【组合 2：复用 Prepared Statement】                                 │
│   B | D | E | S          (Parse 已在之前完成)                        │
│                                                                     │
│  【组合 3：仅 Prepare】                                              │
│   P | S                                                               │
│                                                                     │
│  【组合 4：分页/挂起（多次 Execute）】                               │
│   P | B | E(N) | E(N) | ... | E(N) | S                               │
│           ↑      ↑           ↑                                      │
│         PortalSuspended('s') 可重复，直到 CommandComplete('C')         │
│                                                                     │
│  【组合 5：同一 Stmt 多组参数（多次 Bind+Execute）】                 │
│   P | B(p1) | E | B(p2) | E | S                                      │
│                                                                     │
│  【组合 6：Pipeline 批量】                                           │
│   P|B|E | P|B|E | ... | S | P|B|E | ... | S                          │
│   (无中间 ReadyForQuery，每个 Sync 对应一个 Z)                        │
│                                                                     │
│  【组合 7：Pipeline 错误恢复】                                       │
│   P|B|E | P|B(错) | E(忽略) | P(忽略) | S | Z                        │
│   ← 1|2|D...C | ← E |              (被忽略的消息无响应)              │
│                                                                     │
│  【组合 8：Describe/Close 独立操作】                                 │
│   D('S',name) | S    或    D('P',name) | S                           │
│   C('S',name) | S    或    C('P',name) | S                           │
│                                                                     │
└─────────────────────────────────────────────────────────────────────┘
```

---

## 4. 对 MaxScale pgreadwritesplit 的关键启示

### 4.1 路由决策时机

| 消息 | 是否可重新路由 | 原因 |
|------|--------------|------|
| Parse | **是**（仅限该消息） | 可解析 SQL 文本决定目标后端 |
| Bind | **否** | 依赖 prepared statement，必须在 Parse 所在后端 |
| Execute | **否** | 依赖 portal，必须在 Bind 所在后端 |
| Describe | **否** | 依赖 stmt/portal，必须在对象所在后端 |
| Close | **否** | 操作对象必须在对象所在后端 |
| Sync | **否**（仅恢复/结束） | 错误恢复边界，不能切换后端 |

### 4.2 状态机必须跟踪的协议状态

```c
// 伪代码
struct PgClientSession {
    // 事务状态
    char txn_status; // 'I' / 'T' / 'E'

    // Extended query 状态
    bool ignore_till_sync;      // 错误恢复：跳过消息直到 Sync
    bool in_pipeline;           // 是否在 pipeline 模式
    int pending_syncs;          // 等待的 ReadyForQuery 计数

    // 对象到后端的映射
    map<string, Backend*> named_stmts;   // stmt_name → backend
    map<string, Backend*> named_portals; // portal_name → backend

    // Unnamed 对象
    Backend* unnamed_stmt_backend;  // 当前持有 unnamed stmt 的后端
    Backend* unnamed_portal_backend;// 当前持有 unnamed portal 的后端

    // PortalSuspended 标记
    set<string> suspended_portals; // 挂起的 portal，后续 Execute 必须 same backend
};
```

### 4.3 必须 Pin 到同一后端的情况

1. **事务内**（`txn_status == 'T'` 或 `'E'`）：所有消息必须同一后端。
2. **PortalSuspended 后**：同名 portal 的后续 Execute 必须同一后端。
3. **Prepared Statement 存在期间**：对该 stmt 的 Bind/Describe/Execute/Close 必须同一后端。
4. **Pipeline 段内**：从段开始到 Sync 之间的所有消息必须同一后端（因为错误恢复是段级别的）。

### 4.4 常见陷阱

- **不要**在收到 `ReadyForQuery('I')` 后就立即丢弃 `named_stmts` 映射。Prepared statement 生命周期是**会话级别**的，不是事务级别的。
- **不要**在 Sync 后自动清理 unnamed portal。Sync 不会关闭 portal（显式事务中 portal 存活到事务结束；隐式事务中 portal 也不被 Sync 清理）。
- **注意** `Simple Query('Q')` 会丢弃 unnamed prepared statement（`postgres.c:1059` `drop_unnamed_stmt()`），代理需要同步这一行为。
