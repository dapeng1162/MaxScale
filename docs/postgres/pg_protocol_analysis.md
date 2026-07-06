# PostgreSQL Frontend/Backend 协议分析文档

> 基于 PostgreSQL 17.9 源码分析
> 分析目的：为读写分离代理实现提供协议层参考

---

## 目录

1. [协议概述](#1-协议概述)
2. [消息类型总览](#2-消息类型总览)
3. [连接与认证流程](#3-连接与认证流程)
4. [简单查询协议](#4-简单查询协议)
5. [扩展查询协议](#5-扩展查询协议)
6. [COPY 操作协议](#6-copy-操作协议)
7. [管道化 (Pipelining)](#7-管道化-pipelining)
8. [消息格式详解](#8-消息格式详解)
9. [异步消息](#9-异步消息)
10. [取消请求](#10-取消请求)
11. [读写分离场景分析](#11-读写分离场景分析)
12. [关键源码文件](#12-关键源码文件)

---

## 1. 协议概述

### 1.1 基本信息

| 属性 | 值 |
|------|-----|
| 协议版本 | 3.0 (PostgreSQL 7.4+) |
| PostgreSQL 17.9 支持范围 | `PG_PROTOCOL_EARLIEST = 3.0`, `PG_PROTOCOL_LATEST = 3.0` |
| 默认端口 | 5432 (IANA 注册) |
| 传输层 | TCP/IP, Unix-domain sockets |
| 字节序 | 网络字节序 (大端) |

> 核实：PostgreSQL 17.9 源码中 `src/include/libpq/pqcomm.h` 将最新协议版本定义为 `PG_PROTOCOL(3,0)`。如果客户端请求更高的 minor version 或在 startup packet 中携带未知 `_pq_.` 协议选项，服务端可发送 `NegotiateProtocolVersion`，但连接实际仍按服务端支持的 3.0 语义继续。

### 1.2 协议特点

- **基于消息**：所有通信都以消息为单位
- **请求-响应模型**：前端发送请求，后端返回响应
- **全双工异步**：后端响应流可穿插 Notice/Notify/ParameterStatus 等附加消息，客户端需异步处理
- **事务状态感知**：ReadyForQuery 消息携带事务状态标识
- **连接前置协商**：StartupMessage 前可能先出现 SSLRequest、GSSENCRequest、CancelRequest，PG 17.9 还支持 direct SSL 握手

---

## 2. 消息类型总览

### 2.1 前端发送的消息 (PqMsg_*)

定义在 `src/include/libpq/protocol.h`：

| 消息标识 | 名称 | 用途 | 大小限制 |
|---------|------|------|---------|
| `'Q'` | PqMsg_Query | 简单查询 | PQ_LARGE_MESSAGE_LIMIT |
| `'P'` | PqMsg_Parse | 扩展查询-解析 | PQ_LARGE_MESSAGE_LIMIT |
| `'B'` | PqMsg_Bind | 扩展查询-绑定 | PQ_LARGE_MESSAGE_LIMIT |
| `'E'` | PqMsg_Execute | 扩展查询-执行 | PQ_SMALL_MESSAGE_LIMIT |
| `'C'` | PqMsg_Close | 关闭语句/入口 | PQ_SMALL_MESSAGE_LIMIT |
| `'D'` | PqMsg_Describe | 描述语句/入口 | PQ_SMALL_MESSAGE_LIMIT |
| `'H'` | PqMsg_Flush | 刷新输出缓冲区 | PQ_SMALL_MESSAGE_LIMIT |
| `'S'` | PqMsg_Sync | 同步点 | PQ_SMALL_MESSAGE_LIMIT |
| `'X'` | PqMsg_Terminate | 终止连接 | PQ_SMALL_MESSAGE_LIMIT |
| `'F'` | PqMsg_FunctionCall | 函数调用(已弃用) | PQ_LARGE_MESSAGE_LIMIT |
| `'f'` | PqMsg_CopyFail | COPY 失败 | PQ_SMALL_MESSAGE_LIMIT |
| `'d'` | PqMsg_CopyData | COPY 数据 | PQ_LARGE_MESSAGE_LIMIT |
| `'c'` | PqMsg_CopyDone | COPY 完成 | PQ_SMALL_MESSAGE_LIMIT |
| `'p'` | PqMsg_PasswordMessage | 密码响应 | 动态 |
| `'p'` | PqMsg_GSSResponse | GSS 响应 | 动态 |
| `'p'` | PqMsg_SASLInitialResponse | SASL 初始响应 | 动态 |
| `'p'` | PqMsg_SASLResponse | SASL 响应 | 动态 |

消息大小限制核实：

- `PQ_SMALL_MESSAGE_LIMIT = 10000`
- `PQ_LARGE_MESSAGE_LIMIT = MaxAllocSize - 1`，`MaxAllocSize = 0x3fffffff`，约 1GB
- startup packet 单独限制为 `MAX_STARTUP_PACKET_LENGTH = 10000`
- 认证阶段 token/SASL 消息有各自更小的限制

### 2.2 后端发送的消息

| 消息标识 | 名称 | 用途 |
|---------|------|------|
| `'R'` | PqMsg_AuthenticationRequest | 认证请求 |
| `'K'` | PqMsg_BackendKeyData | 后端密钥数据 (用于取消) |
| `'Z'` | PqMsg_ReadyForQuery | 就绪可查询 |
| `'C'` | PqMsg_CommandComplete | 命令完成 |
| `'1'` | PqMsg_ParseComplete | 解析完成 |
| `'2'` | PqMsg_BindComplete | 绑定完成 |
| `'3'` | PqMsg_CloseComplete | 关闭完成 |
| `'T'` | PqMsg_RowDescription | 行描述 |
| `'t'` | PqMsg_ParameterDescription | 参数描述 |
| `'D'` | PqMsg_DataRow | 数据行 |
| `'I'` | PqMsg_EmptyQueryResponse | 空查询响应 |
| `'n'` | PqMsg_NoData | 无数据 |
| `'s'` | PqMsg_PortalSuspended | 入口挂起 |
| `'E'` | PqMsg_ErrorResponse | 错误响应 |
| `'N'` | PqMsg_NoticeResponse | 通知响应 |
| `'A'` | PqMsg_NotificationResponse | 异步通知 |
| `'S'` | PqMsg_ParameterStatus | 参数状态 |
| `'G'` | PqMsg_CopyInResponse | Copy-In 响应 |
| `'H'` | PqMsg_CopyOutResponse | Copy-Out 响应 |
| `'W'` | PqMsg_CopyBothResponse | Copy-Both 响应 |
| `'V'` | PqMsg_FunctionCallResponse | 函数调用响应 |
| `'v'` | PqMsg_NegotiateProtocolVersion | 协议版本协商 |

---

## 3. 连接与认证流程

### 3.1 连接前置协商

正常 StartupMessage 没有消息类型字节，格式为：

```
Int32(length)
Int32(protocol_or_special_code)
String key/value pairs...
Byte1(0)
```

`protocol_or_special_code` 可能是协议版本，也可能是特殊请求码：

| 名称 | 十进制 | 十六进制 | 说明 |
|------|--------|----------|------|
| `PG_PROTOCOL(3,0)` | 196608 | `0x00030000` | 正常启动 |
| `CANCEL_REQUEST_CODE` | 80877102 | `0x04D2162E` | 取消请求，新连接发送 |
| `NEGOTIATE_SSL_CODE` | 80877103 | `0x04D2162F` | SSLRequest |
| `NEGOTIATE_GSS_CODE` | 80877104 | `0x04D21630` | GSSENCRequest |

TLS/GSS 协商流程：

- SSLRequest：客户端先发特殊 startup packet，服务端仅回 1 字节 `S` 或 `N`。收到 `S` 后进行 TLS 握手，然后再发送正常 StartupMessage。
- GSSENCRequest：同理，服务端回 1 字节 `G` 或 `N`。收到 `G` 后进行 GSSAPI 加密握手。
- PG 17.9 支持 direct SSL：如果连接第一个字节是 TLS handshake 的 `0x16`，服务端会尝试直接 TLS 握手；成功时要求 ALPN 为 `postgresql`。
- 如果 proxy 不终止 TLS/GSS，就不能解析 SQL，也就不能做基于 SQL 的读写分离；如果终止 TLS/GSS，则认证、channel binding 和后端连接安全性都要由 proxy 重新建模。

### 3.2 启动流程 ASCII 图

```
┌─────────┐                              ┌─────────┐
│ Frontend│                              │ Backend │
└────┬────┘                              └────┬────┘
     │                                        │
     │ 1. StartupMessage                       │
     │ ─────────────────────────────────────> │
     │    (user, database, params)              │
     │                                        │
     │ 2. AuthenticationRequest               │
     │ <───────────────────────────────────── │
     │    (R message, auth type)              │
     │                                        │
     │ 3. PasswordMessage / SASLResponse      │
     │ ─────────────────────────────────────> │
     │    (p message)                          │
     │    ... [may repeat] ...                │
     │                                        │
     │ 4. AuthenticationOk                    │
     │ <───────────────────────────────────── │
     │    (R message with status 0)           │
     │                                        │
     │ 5. ParameterStatus (multiple)          │
     │ <───────────────────────────────────── │
     │    (S message: server_version, etc.)   │
     │                                        │
     │ 6. BackendKeyData                      │
     │ <───────────────────────────────────── │
     │    (K message: PID, secret key)        │
     │                                        │
     │ 7. ReadyForQuery                       │
     │ <───────────────────────────────────── │
     │    (Z message: transaction status)     │
     │                                        │
```

`NegotiateProtocolVersion` 可能出现在 startup/auth 阶段，用于告知服务端支持的最高 minor version 和未识别的 `_pq_.` 选项；它后面仍会跟认证成功、认证失败或错误消息。

### 3.3 认证类型代码

定义在 `src/include/libpq/protocol.h`：

| 代码 | 名称 | 说明 |
|------|------|------|
| 0 | AUTH_REQ_OK | 认证成功 |
| 3 | AUTH_REQ_PASSWORD | 明文密码 |
| 5 | AUTH_REQ_MD5 | MD5 密码 (已弃用) |
| 7 | AUTH_REQ_GSS | GSSAPI 开始 |
| 8 | AUTH_REQ_GSS_CONT | GSSAPI 继续 |
| 9 | AUTH_REQ_SSPI | SSPI 协商 |
| 10 | AUTH_REQ_SASL | SASL 开始 |
| 11 | AUTH_REQ_SASL_CONT | SASL 继续 |
| 12 | AUTH_REQ_SASL_FIN | SASL 最终 |

### 3.4 事务状态标识 (ReadyForQuery)

后端发送的 `ReadyForQuery` ('Z') 消息包含一个字节的事务状态：

| 状态 | 含义 | 读写分离注意事项 |
|------|------|-----------------|
| `'I'` | Idle (空闲，不在事务块中) | 事务层面可重新决策，但仍要检查会话状态是否已同步 |
| `'T'` | In Transaction Block (事务中) | **必须保持同一后端会话** |
| `'E'` | Failed Transaction (失败事务) | 必须保持同一后端会话，直到 `ROLLBACK`/`COMMIT` 后回到 `'I'` |

注意：`'I'` 只表示当前没有打开的事务块，不表示“可任意切换后端”。prepared statements、portals、cursors、temporary objects、session GUC、LISTEN、advisory locks、sequence cache 等会话状态仍可能要求连接保持 pin 或先完成状态同步。

---

## 4. 简单查询协议

### 4.1 流程 ASCII 图

```
┌─────────┐                              ┌─────────┐
│ Frontend│                              │ Backend │
└────┬────┘                              └────┬────┘
     │                                        │
     │ 1. Query ('Q')                          │
     │ ─────────────────────────────────────> │
     │    "SELECT * FROM users WHERE id=1"    │
     │                                        │
     │ 2. RowDescription ('T') [返回行集时] │
     │ <───────────────────────────────────── │
     │    (列名, 类型OID, 格式等)              │
     │                                        │
     │ 3. DataRow ('D') [0行或多行]          │
     │ <───────────────────────────────────── │
     │ <───────────────────────────────────── │
     │    (每行数据)                          │
     │                                        │
     │ 4. CommandComplete ('C')               │
     │ <───────────────────────────────────── │
     │    "SELECT 3"                          │
     │                                        │
     │ 5. ReadyForQuery ('Z')                 │
     │ <───────────────────────────────────── │
     │    (事务状态)                          │
     │                                        │
```

### 4.2 多语句处理

一个 `Query` 消息可以包含多个 SQL 语句，用分号分隔：

```sql
INSERT INTO t VALUES(1); INSERT INTO t VALUES(2); SELECT * FROM t;
```

**响应序列**：
```
CommandComplete (INSERT 0 1)
CommandComplete (INSERT 0 1)
RowDescription
DataRow
DataRow
DataRow
CommandComplete (SELECT 3)
ReadyForQuery
```

### 4.3 隐式事务块

简单查询中的多条语句会作为一个隐式事务块执行：

```sql
-- 如果第二个语句失败，第一个语句也会回滚
INSERT INTO t VALUES(1); SELECT 1/0; INSERT INTO t VALUES(2);
```

关键语义：

- 多语句 Query 默认在一个隐式事务块中执行，除非语句串中包含显式事务控制命令改变边界。
- PostgreSQL 会先对整个 query string 做词法/语法解析；后面语句的语法错误可能导致前面语句也不执行。
- 运行期错误会发送 `ErrorResponse`，停止继续执行同一个 Query 消息中剩余的语句，然后发送 `ReadyForQuery`。
- 一个 Query 消息中间没有额外的 `ReadyForQuery`；proxy 不能按分号拆开后路由到不同后端。

读写分离含义：simple `Query` 消息是协议层最小路由单位。即使能解析出多条 SQL，也必须把整个消息路由到同一个后端，并按最保守的语句类型决定目标节点。

---

## 5. 扩展查询协议

扩展查询协议将查询处理分为多个独立阶段，支持预备语句重用和参数绑定。

### 5.1 典型流程 ASCII 图

```
┌─────────┐                              ┌─────────┐
│ Frontend│                              │ Backend │
└────┬────┘                              └────┬────┘
     │                                        │
     │ 1. Parse ('P')                          │
     │ ─────────────────────────────────────> │
     │    (stmt_name, query, param_types)     │
     │                                        │
     │ 2. ParseComplete ('1')                 │
     │ <───────────────────────────────────── │
     │                                        │
     │ 3. Bind ('B')                           │
     │ ─────────────────────────────────────> │
     │    (portal_name, stmt_name,            │
     │     param_formats, param_values,       │
     │     result_formats)                    │
     │                                        │
     │ 4. BindComplete ('2')                  │
     │ <───────────────────────────────────── │
     │                                        │
     │ 5. Execute ('E')                        │
     │ ─────────────────────────────────────> │
     │    (portal_name, max_rows)             │
     │                                        │
     │ 6. DataRow ('D') [如果返回行]          │
     │ <───────────────────────────────────── │
     │ <───────────────────────────────────── │
     │    ...                                  │
     │                                        │
     │ 7. CommandComplete ('C')               │
     │ <───────────────────────────────────── │
     │    或 PortalSuspended ('s') [max_rows] │
     │    或 EmptyQueryResponse/ErrorResponse │
     │                                        │
     │ 8. Sync ('S')                           │
     │ ─────────────────────────────────────> │
     │                                        │
     │ 9. ReadyForQuery ('Z')                 │
     │ <───────────────────────────────────── │
     │                                        │
```

如果客户端需要列元数据，通常会在 Execute 前发送 `Describe`：

```
Parse -> Bind -> Describe Portal -> Execute -> Sync
                  ^ RowDescription 或 NoData
```

`Execute` 本身不会触发 `RowDescription`。`RowDescription` 来自 `Describe`，或来自 simple query 协议中直接返回行集的语句。

### 5.2 各阶段详解

#### Parse 阶段

- **限制**：一个 Parse 消息只能包含**一条**SQL语句
- **命名语句**：`stmt_name` 为空字符串表示未命名语句
- **命名语句生命周期**：命名 prepared statement 持续到会话结束或 `Close Statement`
- **未命名语句生命周期**：未命名 prepared statement 会被下一个目标为未命名语句的 `Parse` 替换；simple `Query` 也会丢弃它；`Sync` 不会替换未命名语句
- **执行位置**：PostgreSQL 在 Parse 阶段执行基础解析、语义分析和重写；它已经可能访问 catalog 和失败

#### Bind 阶段

- **入口 (Portal)**：`portal_name` 为空表示未命名入口
- **参数绑定**：支持文本或二进制格式
- **格式代码**：0=文本, 1=二进制
- **生命周期**：命名 portal 持续到当前事务结束或 `Close Portal`；未命名 portal 会被下一个目标为未命名 portal 的 `Bind` 替换
- **执行位置**：Bind 会做参数输入转换并通常在此阶段取执行计划，因此必须和对应 prepared statement 在同一后端

#### Execute 阶段

- **max_rows=0**：返回所有行
- **max_rows>0**：返回指定行数后挂起 (PortalSuspended)
- **挂起后续**：可以再次 Execute 继续获取
- **终止消息**：非 COPY 的 Execute 通常以 `CommandComplete`、`EmptyQueryResponse`、`PortalSuspended` 或 `ErrorResponse` 之一结束；COPY 会先进入 Copy 子协议
- **PortalSuspended 影响**：portal 仍在后端持有执行状态，后续 Execute 必须路由到同一后端

### 5.3 Describe 消息

```
Describe ('D') + Type ('S'/'P') + Name
```

| 类型 | 响应 |
|------|------|
| `'S'` (Statement) | ParameterDescription ('t') + RowDescription ('T') 或 NoData ('n') |
| `'P'` (Portal) | RowDescription ('T') 或 NoData ('n') |

### 5.4 Close 消息

```
Close ('C') + Type ('S'/'P') + Name
```

关闭预备语句或入口，释放资源。

### 5.5 Sync 与错误恢复

`Sync` 是 extended query 的恢复边界：

- `Parse`、`Bind`、`Describe`、`Execute`、`Close` 任一阶段发生错误后，后端发送 `ErrorResponse`，随后丢弃前端消息直到遇到 `Sync`。
- 丢弃期间不会发送 `ReadyForQuery`；处理到 `Sync` 后才发送一个 `ReadyForQuery` 并恢复正常消息处理。
- 如果错误发生在处理 `Sync` 本身，不会进入“跳过到 Sync”模式，这保证每个 `Sync` 最多对应一个 `ReadyForQuery`。
- `Sync` 会关闭不在显式 `BEGIN`/`COMMIT` 事务块内的当前事务命令；如果已经处于显式事务块，`Sync` 不会提交或回滚该事务。

读写分离含义：extended query 不能只在 `Execute` 时才决定目标。prepared statement、portal、错误跳过状态和 `Sync` 计数都属于同一个后端会话的协议状态，proxy 必须跟踪并保持一致。

---

## 6. COPY 操作协议

### 6.1 Copy-In (客户端 → 服务器)

```
┌─────────┐                              ┌─────────┐
│ Frontend│                              │ Backend │
└────┬────┘                              └────┬────┘
     │                                        │
     │ 1. Query: COPY table FROM STDIN        │
     │ ─────────────────────────────────────> │
     │                                        │
     │ 2. CopyInResponse ('G')                │
     │ <───────────────────────────────────── │
     │    (格式, 列格式数组)                  │
     │                                        │
     │ 3. CopyData ('d') [多行]              │
     │ ─────────────────────────────────────> │
     │ ─────────────────────────────────────> │
     │                                        │
     │ 4. CopyDone ('c')                      │
     │ ─────────────────────────────────────> │
     │                                        │
     │ 5. CommandComplete ('C')               │
     │ <───────────────────────────────────── │
     │ 6. ReadyForQuery ('Z') [simple协议]    │
     │ <───────────────────────────────────── │
     │                                        │
```

如果 COPY FROM STDIN 由 extended query 发起，`CopyDone`/`CopyFail` 后还需要 `Sync` 才会收到 `ReadyForQuery`。libpq 的 `PQputCopyEnd()` 在 extended query 模式下会自动补发 `Sync`。

### 6.2 Copy-Out (服务器 → 客户端)

```
┌─────────┐                              ┌─────────┐
│ Frontend│                              │ Backend │
└────┬────┘                              └────┬────┘
     │                                        │
     │ 1. Query: COPY table TO STDOUT         │
     │ ─────────────────────────────────────> │
     │                                        │
     │ 2. CopyOutResponse ('H')               │
     │ <───────────────────────────────────── │
     │                                        │
     │ 3. CopyData ('d') [多行]              │
     │ <───────────────────────────────────── │
     │ <───────────────────────────────────── │
     │                                        │
     │ 4. CopyDone ('c')                      │
     │ <───────────────────────────────────── │
     │                                        │
     │ 5. CommandComplete ('C')               │
     │ <───────────────────────────────────── │
     │ 6. ReadyForQuery ('Z') [simple协议]    │
     │ <───────────────────────────────────── │
     │                                        │
```

### 6.3 Copy-Both (双向，用于流复制)

```
┌─────────┐                              ┌─────────┐
│ Frontend│                              │ Backend │
└────┬────┘                              └────┬────┘
     │                                        │
     │ 1. START_REPLICATION                   │
     │ ─────────────────────────────────────> │
     │                                        │
     │ 2. CopyBothResponse ('W')              │
     │ <───────────────────────────────────── │
     │                                        │
     │ 3. 双向 CopyData ('d')                 │
     │ <───────────────────────────────────── │
     │ ─────────────────────────────────────> │
     │                                        │
     │ 4. CopyDone ('c') - 任一方发送         │
     │ ─────────────────────────────────────> │
     │                                        │
     │ 5. CopyDone ('c') - 另一方发送         │
     │ <───────────────────────────────────── │
     │                                        │
```

### 6.4 COPY 状态机要点

- `CopyInResponse`、`CopyOutResponse`、`CopyBothResponse` 都包含整体格式、列数和每列格式。
- `COPY FROM STDIN` 的 `CopyData` 边界不要求与行边界一致；proxy 应按字节流转发，不应尝试按行拆分。
- `COPY TO STDOUT` 当前实现通常每行一个 `CopyData`，但 proxy 不应把业务语义绑定到消息边界。
- Copy-In 模式中后端会忽略 `Flush` 和 `Sync`，直到收到 `CopyData`、`CopyDone` 或 `CopyFail`。
- Copy-In 出错后，simple query 会丢弃该 Query 的剩余处理并发送 `ReadyForQuery`；extended query 会丢弃前端消息直到 `Sync`，再发送 `ReadyForQuery`。
- Copy-Out 过程中可能穿插 `NoticeResponse`、`ParameterStatus` 等异步消息。
- Copy-Both 主要用于 walsender/replication 连接；普通 SQL 读写分离 proxy 通常应将 replication 连接视为特殊模式，不参与 SQL 路由。

读写分离含义：进入 COPY 子协议后连接必须 tunnel 到发起 COPY 的后端，直到 COPY 模式退出并完成对应的 simple/extended 收尾。COPY FROM 非临时表是写操作，应路由主库；COPY TO 可读但仍受事务、快照、会话状态和复制延迟策略约束。

---

## 7. 管道化 (Pipelining)

### 7.1 概念

管道化允许前端在**不等待响应**的情况下连续发送多个请求，提高吞吐量。

### 7.2 管道化流程

```
┌─────────┐                              ┌─────────┐
│ Frontend│                              │ Backend │
└────┬────┘                              └────┬────┘
     │                                        │
     │ Parse | Bind | Execute | Parse | Bind | Execute | Sync
     │ ──────┬──────┬─────────┬───────────────────────────>│
     │       │      │         │                            │
     │       │      │         └─────────────────────────>  │
     │       │      │                                      │
     │       │      └───────────────────────────────────>   │
     │       │                                              │
     │       └──────────────────────────────────────────>   │
     │                                                      │
     │ <──────────────────────────────────────────────────  │
     │  ParseComplete | BindComplete | Describe响应         │
     │  Execute响应 | ... | ReadyForQuery                   │
     │                                                      │
```

### 7.3 关键规则

1. **Sync 作为边界**：Sync 结束一个可独立提交/回滚的 extended query 段
2. **错误处理**：某个 extended 消息出错后，后端跳过后续消息直到遇到 Sync
3. **响应顺序**：响应按请求顺序返回，但出错后被跳过的消息不会产生对应完成响应
4. **显式事务例外**：Sync 不会关闭 `BEGIN` 开启的显式事务块
5. **立即提交命令**：部分不能在事务块中执行的命令成功后会强制 immediate commit，随后 Sync 只负责返回 ReadyForQuery

### 7.4 ReadyForQuery 计数

前端通过计数 `ReadyForQuery` 消息确定管道完成：

```c
// 伪代码
int pending_syncs = 0;

// 发送管道
for (each query) {
    send_parse_bind_execute();
}
send_sync();
pending_syncs++;

// 接收响应
while (pending_syncs > 0) {
    msg = read_message();
    if (msg.type == 'Z') {  // ReadyForQuery
        pending_syncs--;
    }
}
```

---

## 8. 消息格式详解

### 8.1 消息通用结构

```
┌────────────────┬──────────────────────────────────────┐
│ Byte1          │ 消息类型标识 (如 'Q', 'P', 'R' 等)   │
├────────────────┼──────────────────────────────────────┤
│ Int32          │ 消息长度 (包括自身, 不含类型字节)    │
├────────────────┼──────────────────────────────────────┤
│ Byte[N]        │ 消息体                               │
└────────────────┴──────────────────────────────────────┘
```

### 8.2 关键消息格式

#### StartupMessage
```
Int32(length)                 // 包括自身
Int32(protocol_version)       // 通常为 196608 / 0x00030000
String(key)
String(value)
...
Byte1(0)                      // terminator 必须位于 packet 最后
```

StartupMessage 没有消息类型字节。SSLRequest、GSSENCRequest、CancelRequest 使用同样的 startup packet 外形，只是第二个 Int32 为特殊请求码。

#### Query ('Q')
```
Byte1('Q') + Int32(4 + len) + String(query_string)
```

#### Parse ('P')
```
Byte1('P')
Int32(4 + len)
String(stmt_name)           // 预备语句名
String(query)               // 查询字符串
Int16(numParams)            // 参数类型数量
Int32[paramTypes]           // 参数类型OID数组
```

#### Bind ('B')
```
Byte1('B')
Int32(4 + len)
String(portal_name)         // 入口名
String(stmt_name)           // 预备语句名
Int16(numPFormats)          // 参数格式代码数量
Int16[pFormats]             // 参数格式代码 (0=文本, 1=二进制)
Int16(numParams)            // 参数值数量
For each param:
    Int32(length)           // 值长度 (-1 = NULL)
    ByteN(value)            // 值数据
Int16(numRFormats)          // 结果格式代码数量
Int16[rFormats]             // 结果格式代码
```

#### Execute ('E')
```
Byte1('E')
Int32(4 + len)
String(portal_name)         // 入口名
Int32(max_rows)             // 最大返回行数 (0=无限制)
```

#### RowDescription ('T')
```
Byte1('T')
Int32(4 + len)
Int16(numFields)            // 字段数量
For each field:
    String(name)            // 字段名
    Int32(tableOID)         // 表OID
    Int16(columnNumber)     // 列号
    Int32(typeOID)          // 类型OID
    Int16(typeSize)         // 类型大小
    Int32(typeModifier)     // 类型修饰符
    Int16(format)           // 格式代码
```

#### DataRow ('D')
```
Byte1('D')
Int32(4 + len)
Int16(numColumns)           // 列数量
For each column:
    Int32(length)           // 值长度 (-1 = NULL)
    ByteN(value)            // 值数据
```

#### CommandComplete ('C')
```
Byte1('C')
Int32(4 + len)
String(tag)                 // 命令标签, 如 "SELECT 3", "INSERT 0 1"
```

#### ErrorResponse ('E') / NoticeResponse ('N')
```
Byte1('E'/'N')
Int32(4 + len)
Repeat:
    Byte1(field_type)       // 字段类型 (见下表)
    String(value)           // 字段值
Until Byte1(0)              // 空字节终止
```

错误字段类型：

| 类型 | 含义 |
|------|------|
| `'S'` | Severity (严重级别) |
| `'V'` | Severity (本地化的) |
| `'C'` | SQLSTATE 代码 |
| `'M'` | Message (主消息) |
| `'D'` | Detail (详情) |
| `'H'` | Hint (提示) |
| `'P'` | Position (位置) |
| `'W'` | Where (上下文) |

#### ReadyForQuery ('Z')
```
Byte1('Z')
Int32(5)
Byte1(status)               // 'I'=Idle, 'T'=In transaction, 'E'=Error
```

#### BackendKeyData ('K')
```
Byte1('K')
Int32(12)
Int32(process_id)
Int32(secret_key)
```

#### NegotiateProtocolVersion ('v')
```
Byte1('v')
Int32(4 + len)
Int32(protocol_version)      // 服务端支持的最高版本
Int32(num_options)
String[options]             // 未识别的 _pq_. 选项
```

#### CopyIn/CopyOut/CopyBoth Response ('G'/'H'/'W')
```
Byte1('G'/'H'/'W')
Int32(4 + len)
Byte1(overall_format)        // 0=text, 1=binary
Int16(num_columns)
Int16[column_formats]
```

---

## 9. 异步消息

客户端和 proxy 必须能在期望普通响应时处理以下异步或附加消息。`NoticeResponse`、`ParameterStatus` 可能与 COPY/查询响应交错；`NotificationResponse` 通常在命令边界附近发送，但不应把路由状态机写死到某个固定位置。

### 9.1 ParameterStatus ('S')

当会话参数变化时发送：

```
Byte1('S')
Int32(4 + len)
String(param_name)          // 如 "TimeZone", "client_encoding"
String(param_value)         // 新值
```

常见参数：
- `server_version`, `server_encoding`
- `client_encoding`, `TimeZone`, `DateStyle`
- `application_name`, `is_superuser`
- `in_hot_standby` (热备状态)

### 9.2 NotificationResponse ('A')

LISTEN/NOTIFY 机制：

```
Byte1('A')
Int32(4 + len)
Int32(PID)                  // 通知发送者的进程ID
String(channel)             // 通道名
String(payload)             // 负载字符串
```

---

## 10. 取消请求

### 10.1 取消流程 ASCII 图

```
┌─────────────────┐                         ┌─────────────────┐
│  Frontend Conn  │                         │  Backend Conn   │
│   (Main Conn)   │                         │   (Main Conn)   │
└────┬────────────┘                         └────┬────────────┘
     │                                            │
     │ 1. 正在执行长时间查询                        │
     │ ─────────────────────────────────────────> │
     │                                            │
     │ ┌──────────────┐                           │
     │ │用户决定取消  │                           │
     │ └──────┬───────┘                           │
     │        │                                   │
     │        ▼                                   │
     │ 2. 新建连接到服务器                          │
     │                                            │
     │ ┌──────────────┐                           │
     │ │ CancelRequest│                           │
     │ │ (PID, Key)   │                           │
     │ └──────┬───────┘                           │
     │        │                                   │
     │        └──────────────────────────────────>│
     │                                            │
     │                                     [取消原查询]
     │                                            │
     │ 3. 原连接返回 ErrorResponse                 │
     │ <───────────────────────────────────────── │
     │    "ERROR: canceling statement due to      │
     │           user request"                    │
     │                                            │
```

### 10.2 CancelRequest 格式

```
Int32(16)                   // 消息长度
Int32(80877102)             // 取消请求代码 (0x04D2162E)
Int32(PID)                  // 后端进程ID
Int32(secret_key)           // 密钥 (从 BackendKeyData 获得)
```

**重要**：

- 取消请求通过**新连接**发送，不通过原连接。
- 服务端处理后会直接关闭 cancel 连接，不在该连接上返回成功/失败响应。
- cancel 连接也可以先经过 SSLRequest 或 GSSENCRequest，再发送 CancelRequest。
- 读写分离 proxy 不应直接暴露真实后端的 `BackendKeyData`。如果一个客户端会话可能切换后端，应向客户端返回 proxy 生成的 PID/key，并维护其到当前执行后端 PID/key 的映射。

---

## 11. 读写分离场景分析

### 11.1 路由决策关键因素

```
┌─────────────────────────────────────────────────────────────┐
│                    读写分离代理路由决策                       │
├─────────────────────────────────────────────────────────────┤
│                                                             │
│  1. 事务状态检查 (ReadyForQuery 中的状态)                    │
│     ├── 'I' (Idle) → 可重新评估，但不能忽略会话状态          │
│     ├── 'T' (In Transaction) → 必须保持同一后端会话          │
│     └── 'E' (Error) → 必须保持同一后端直到退出失败事务      │
│                                                             │
│  2. SQL 语句类型分析                                         │
│     ├── 纯只读 SELECT/SHOW/EXPLAIN → 可考虑从库              │
│     ├── DML/DDL/COPY FROM/SELECT INTO → 主库                 │
│     ├── SELECT FOR UPDATE/SHARE、修改型 CTE → 主库           │
│     └── SET/LISTEN/LOCK/函数调用 → 按会话副作用判断          │
│                                                             │
│  3. 会话状态追踪                                             │
│     ├── 预备语句 (Named Prepared Statements)                 │
│     ├── 入口 (Portals)                                       │
│     ├── 会话参数 (ParameterStatus/GUC)                       │
│     ├── 临时对象、游标、LISTEN、advisory locks               │
│     └── BackendKeyData / cancel 映射                         │
│                                                             │
└─────────────────────────────────────────────────────────────┘
```

### 11.2 各消息类型的读写分离处理建议

#### 简单查询 (Query 'Q')

| 场景 | 处理建议 |
|------|---------|
| 单条纯只读 SELECT/SHOW/EXPLAIN | 可路由到从库，但要满足复制延迟、会话状态和函数副作用策略 |
| SELECT FOR UPDATE/SHARE | 主库或当前 pinned 后端，因为会申请行锁 |
| WITH 中包含 INSERT/UPDATE/DELETE/MERGE | 主库，PostgreSQL 会标记为 modifying CTE |
| `nextval()`/`setval()`、写 large object、会话锁等副作用函数 | 主库或会话固定节点 |
| 多条语句 | 整个 Query 作为一个路由单位，按最保守语句路由 |
| 事务控制语句 | 事务开始后 pin 到选定后端；显式事务结束并收到 `'I'` 后才可重新评估 |

#### 扩展查询 (Parse/Bind/Execute)

| 阶段 | 处理建议 |
|------|---------|
| Parse | 解析 SQL 并建立 prepared statement，必须发送到最终执行 prepared statement 的后端 |
| Bind | 依赖 prepared statement，创建 portal，必须在同一后端 |
| Describe | 依赖 prepared statement 或 portal，必须在对象所在后端 |
| Execute | 依赖 portal，必须在同一后端；`PortalSuspended` 后继续 pin |
| Close | 关闭对象所在后端的 prepared statement 或 portal |
| Sync | 只提供恢复/事务命令边界；不能自动重置 prepared statement、portal 和会话状态 |

#### 事务边界

```
┌─────────────┐
│ BEGIN       │ ──> 必须在主库执行，后续语句保持主库
├─────────────┤
│ SELECT ...  │ ──> 虽然在事务中，但仍走主库
├─────────────┤
│ INSERT ...  │ ──> 主库
├─────────────┤
│ COMMIT      │ ──> 主库提交
└─────────────┘
```

`BEGIN READ ONLY` 或 `START TRANSACTION READ ONLY` 理论上可以选择从库，但一旦选择就必须 pin 到该从库直到事务结束。保守实现可将所有显式事务先路由主库，后续再优化只读事务路由。

### 11.3 注意事项与限制

#### 1. 事务状态一致性

在读写分离场景中，事务状态的感知是确保数据一致性和协议一致性的核心。通过监听 `PqMsg_ReadyForQuery` ('Z')，代理可以维护客户端会话的事务生命周期。

- `I`：当前不在事务块中，但不代表所有会话状态已同步。
- `T`：处于事务块中，所有后续消息必须发往开启事务的同一后端。
- `E`：处于失败事务块中，除允许退出失败事务的命令外，其它命令会继续报错；proxy 必须保持同一后端直到收到 `I`。
- 多语句 simple Query 中间不会有 `ReadyForQuery`，因此必须在发送前完成整体路由决策。
- `SAVEPOINT`、`ROLLBACK TO SAVEPOINT`、`RELEASE SAVEPOINT` 不改变宏观 pin 规则，始终保持同一后端即可。

#### 2. 预备语句同步

需要区分 SQL 层和协议层 prepared statement：

- SQL 层 `PREPARE`/`EXECUTE` 是普通 SQL 命令，会在目标后端创建会话对象。
- 协议层 `Parse` 创建的 named prepared statement 只存在于该后端会话。
- unnamed prepared statement 和 unnamed portal 的生命周期较短，但也必须在同一后端完成 Parse/Bind/Execute。
- 如果 proxy 希望同一 named statement 可在多个后端执行，要么在所有候选后端重放 `Parse`，要么维护 statement 到后端的映射并在 Execute 时路由回原后端。
- `Close Statement`、`Close Portal`、simple `Query` 对 unnamed 对象的清理也要同步到状态机。

#### 3. 会话参数同步

```
客户端 ──SET TimeZone='Asia/Shanghai'──> 主库
                                        ↓
                              需要同步到从库
```

`ParameterStatus` 是服务端向客户端报告的状态，不是客户端设置请求本身。客户端的 `SET`、`RESET`、startup options、`set_config()` 等会改变后端会话状态。需要特别跟踪：

- `client_encoding`、`DateStyle`、`TimeZone`、`IntervalStyle`、`standard_conforming_strings`
- `application_name`、`search_path`、`role`、`session_authorization`
- `in_hot_standby`、`server_version` 等由后端报告但 proxy 可能需要虚拟化的状态
- `DISCARD ALL`、`DISCARD PLANS`、`DISCARD TEMP` 等会批量清理会话状态的命令

#### 4. COPY 操作

COPY 操作涉及大量数据传输：
- COPY TO (导出)：语义上是读，但仍要满足事务、会话状态、复制延迟和函数副作用策略；无法证明安全时走主库或当前 pinned 后端
- COPY FROM (导入)：非临时表必须主库；临时表也会制造会话状态，通常需要 pin

进入 COPY 子协议后，proxy 应进入 tunnel 模式并禁止重新路由，直到 Copy 子协议和对应 simple/extended 收尾都结束。

#### 5. 函数调用 (FunctionCall)

```
FunctionCall 'F' 消息
├── 需要分析函数特性
├── 只读函数 → 从库
└── 修改函数 → 主库
```

`FunctionCall` 是 fastpath 协议，客户端传的是函数 OID 和参数，不是 SQL 文本。除非 proxy 能基于 catalog 元数据确认函数无副作用且能保证参数/结果格式一致，否则应保守路由主库或 pin 到当前后端。SQL 中的函数调用同样不能只看外层 `SELECT`，例如 `nextval()`、`setval()` 会写序列状态。

#### 6. 异步消息与通知

- `NoticeResponse` 可与其它响应交错出现。
- `NotificationResponse` 当前通常在事务外、`ReadyForQuery` 前后发送，但客户端和 proxy 都不应假设固定位置。
- LISTEN/UNLISTEN/NOTIFY 有会话和事务语义。参与 LISTEN 的连接通常应 pin，或者由 proxy 实现通知订阅聚合。

#### 7. 加密与认证

- 不终止 TLS/GSS 的透明 TCP proxy 无法做 SQL 级读写分离。
- 终止 TLS/GSS 的 proxy 需要独立处理前端认证、后端认证、SCRAM/SASL、channel binding、`BackendKeyData` 虚拟化和 cancel 转发。
- 对客户端暴露的 `server_version`、SSL 状态、认证机制等信息应保持一致，避免同一逻辑会话随路由目标变化而变化。

### 11.4 代理实现建议

#### 状态机设计

```
        ┌─────────────┐
        │    IDLE     │  ReadyForQuery 'I'
        └──────┬──────┘
               │ Query / Parse
               ▼
        ┌─────────────┐
        │ ROUTE_DECIDE│  SQL分类 + 会话状态 + lag策略
        └──────┬──────┘
               │
     ┌─────────┴─────────┐
     ▼                   ▼
┌──────────┐        ┌──────────┐
│ SIMPLE   │        │ EXTENDED │  Parse/Bind/Describe/Execute/Close
└────┬─────┘        └────┬─────┘
     │                   │
     ▼                   ▼
┌──────────┐        ┌──────────┐
│ COPY     │        │ SKIP_SYNC│  extended error后跳过到Sync
└────┬─────┘        └────┬─────┘
     │                   │
     └─────────┬─────────┘
               ▼
        ┌─────────────┐
        │ PINNED_TX   │  ReadyForQuery 'T'/'E'
        └──────┬──────┘
               │ ReadyForQuery 'I' 且无其它pin原因
               ▼
        ┌─────────────┐
        │    IDLE     │
        └─────────────┘
```

#### 消息缓冲策略

对于扩展查询协议：
```
客户端 ──Parse──> 代理 (解析SQL并选择候选后端)
       ──Bind───> 代理 (必须发往prepared statement所在后端)
       ──Describe/Execute/Close──> 代理 (必须发往portal/statement所在后端)
       ──Sync────> 代理 (更新事务状态和错误恢复状态)
```

实现建议：

- 用协议 message boundary 做转发和缓冲，不用分号或字符串拼接恢复边界。
- 对 simple Query，解析出全部语句后整体决策；解析失败或不支持的语法走主库。
- 对 extended query，建立 `statement_name -> backend/session/sql_class` 和 `portal_name -> backend/session` 映射。
- 对 `ReadyForQuery` 维护 transaction status；对 extended error 维护 `ignore_till_sync` 类似状态。
- 对 COPY 维护 `copy_in/copy_out/copy_both` 模式并 tunnel 数据。
- 对 cancel 维护 proxy key 到真实后端 key 的映射。
- 对 session GUC 和 prepared statements 的跨后端同步采用白名单重放，无法证明安全时 pin。
- 对 replica lag 增加策略层：写后读、显式一致性需求、`SELECT txid_current()` 等场景应走主库或等待从库追上。

---

## 12. 关键源码文件

### 12.1 协议定义

| 文件 | 说明 |
|------|------|
| `src/include/libpq/protocol.h` | 消息类型标识符定义 |
| `src/include/libpq/pqcomm.h` | 协议版本、Startup/Cancel/SSL/GSS 特殊请求码、ALPN 名称、startup packet 长度限制 |
| `src/include/libpq/libpq.h` | `PQ_SMALL_MESSAGE_LIMIT`、`PQ_LARGE_MESSAGE_LIMIT` |
| `src/include/libpq/libpq-be.h` | 后端 Port 结构定义 |
| `doc/src/sgml/protocol.sgml` | 官方协议流程和消息格式说明 |
| `src/interfaces/libpq/libpq-int.h` | 前端内部结构定义 |

### 12.2 后端实现

| 文件 | 说明 |
|------|------|
| `src/backend/tcop/postgres.c` | 主消息处理循环，包含 `exec_simple_query`、`exec_parse_message`、`exec_bind_message`、`exec_execute_message`、`ignore_till_sync`、unnamed statement 清理 |
| `src/backend/tcop/pquery.c` | Portal 查询执行 |
| `src/backend/tcop/backend_startup.c` | startup packet、SSL/GSS/direct SSL、CancelRequest、`NegotiateProtocolVersion` |
| `src/backend/tcop/dest.c` | `ReadyForQuery`、`CommandComplete` 发送 |
| `src/backend/tcop/utility.c` | utility 命令、事务控制、只读事务限制 |
| `src/backend/executor/execMain.c` | 执行阶段只读检查、modifying CTE 判定路径 |
| `src/backend/commands/copy.c` | COPY FROM/TO 分派和只读事务限制 |
| `src/backend/commands/copyfromparse.c` | Copy-In 前端消息读取和 CopyData/CopyDone/CopyFail 处理 |
| `src/backend/commands/copyto.c` | Copy-Out 数据与 CopyDone 发送 |
| `src/backend/commands/async.c` | LISTEN/NOTIFY 通知发送时机 |
| `src/backend/libpq/pqcomm.c` | 底层通信实现 |
| `src/backend/libpq/pqformat.c` | 消息格式化 |
| `src/backend/libpq/auth.c` | 认证处理 |
| `src/backend/libpq/be-secure-openssl.c` | TLS/ALPN 处理 |

### 12.3 前端实现 (libpq)

| 文件 | 说明 |
|------|------|
| `src/interfaces/libpq/fe-protocol3.c` | 协议解析核心 (pqParseInput3) |
| `src/interfaces/libpq/fe-connect.c` | 连接建立、SSL/GSS/direct SSL 协商、startup/auth 状态机 |
| `src/interfaces/libpq/fe-cancel.c` | CancelRequest 发送 |
| `src/interfaces/libpq/fe-exec.c` | 查询执行、extended query 发送、COPY 结束时的 Sync 处理 |

---

## 附录：PqMsg_xxx 完整列表

### 前端消息 (Frontend Messages)

```c
// protocol.h 第19-33行
#define PqMsg_Bind                  'B'   // 扩展查询绑定
#define PqMsg_Close                 'C'   // 关闭语句/入口
#define PqMsg_Describe              'D'   // 描述语句/入口
#define PqMsg_Execute               'E'   // 执行入口
#define PqMsg_FunctionCall          'F'   // 函数调用(已弃用)
#define PqMsg_Flush                 'H'   // 刷新缓冲区
#define PqMsg_Parse                 'P'   // 解析SQL
#define PqMsg_Query                 'Q'   // 简单查询
#define PqMsg_Sync                  'S'   // 同步点
#define PqMsg_Terminate             'X'   // 终止连接
#define PqMsg_CopyFail              'f'   // COPY失败
#define PqMsg_GSSResponse           'p'   // GSS响应
#define PqMsg_PasswordMessage       'p'   // 密码消息
#define PqMsg_SASLInitialResponse   'p'   // SASL初始响应
#define PqMsg_SASLResponse          'p'   // SASL响应
```

### 后端消息 (Backend Messages)

```c
// protocol.h 第38-59行
#define PqMsg_ParseComplete           '1'   // 解析完成
#define PqMsg_BindComplete            '2'   // 绑定完成
#define PqMsg_CloseComplete           '3'   // 关闭完成
#define PqMsg_NotificationResponse    'A'   // 异步通知
#define PqMsg_CommandComplete         'C'   // 命令完成
#define PqMsg_DataRow                 'D'   // 数据行
#define PqMsg_ErrorResponse           'E'   // 错误响应
#define PqMsg_CopyInResponse          'G'   // Copy-In响应
#define PqMsg_CopyOutResponse         'H'   // Copy-Out响应
#define PqMsg_EmptyQueryResponse      'I'   // 空查询响应
#define PqMsg_BackendKeyData          'K'   // 后端密钥
#define PqMsg_NoticeResponse          'N'   // 通知响应
#define PqMsg_AuthenticationRequest   'R'   // 认证请求
#define PqMsg_ParameterStatus         'S'   // 参数状态
#define PqMsg_RowDescription          'T'   // 行描述
#define PqMsg_FunctionCallResponse    'V'   // 函数调用响应
#define PqMsg_CopyBothResponse        'W'   // Copy-Both响应
#define PqMsg_ReadyForQuery           'Z'   // 就绪查询
#define PqMsg_NoData                  'n'   // 无数据
#define PqMsg_PortalSuspended         's'   // 入口挂起
#define PqMsg_ParameterDescription    't'   // 参数描述
#define PqMsg_NegotiateProtocolVersion 'v'  // 协议版本协商
```

### 双方消息 (Both Directions)

```c
// protocol.h 第64-65行
#define PqMsg_CopyDone   'c'   // COPY完成
#define PqMsg_CopyData   'd'   // COPY数据
```

---

*文档版本: 1.1*
*分析日期: 2026-04-30*
*基于 PostgreSQL 17.9 源码*
