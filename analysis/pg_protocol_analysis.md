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
| 协议版本 | 3.2 (PostgreSQL 18 引入) |
| 向后兼容 | 3.0 (PostgreSQL 7.4+) |
| 默认端口 | 5432 (IANA 注册) |
| 传输层 | TCP/IP, Unix-domain sockets |
| 字节序 | 网络字节序 (大端) |

### 1.2 协议特点

- **基于消息**：所有通信都以消息为单位
- **请求-响应模型**：前端发送请求，后端返回响应
- **全双工异步**：后端可随时发送异步消息 (Notice/Notify/ParameterStatus)
- **事务状态感知**：ReadyForQuery 消息携带事务状态标识

---

## 2. 消息类型总览

### 2.1 前端发送的消息 (PqMsg_*)

定义在 `src/include/libpq/protocol.h`：

| 消息标识 | 名称 | 用途 | 大小限制 |
|---------|------|------|---------|
| `'Q'` | PqMsg_Query | 简单查询 | PQ_LARGE_MESSAGE_LIMIT (1GB) |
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

### 3.1 启动流程 ASCII 图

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

### 3.2 认证类型代码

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

### 3.3 事务状态标识 (ReadyForQuery)

后端发送的 `ReadyForQuery` ('Z') 消息包含一个字节的事务状态：

| 状态 | 含义 | 读写分离注意事项 |
|------|------|-----------------|
| `'I'` | Idle (空闲) | 连接可以路由到任意节点 |
| `'T'` | In Transaction Block (事务中) | **必须保持会话一致性** |
| `'E'` | Failed Transaction (失败事务) | 需要回滚后才能重新路由 |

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
     │ 2. RowDescription ('T') [仅SELECT]    │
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

---

## 5. 扩展查询协议

扩展查询协议将查询处理分为多个独立阶段，支持预备语句重用和参数绑定。

### 5.1 完整流程 ASCII 图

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
     │ 6. RowDescription ('T') [如果需要]    │
     │ <───────────────────────────────────── │
     │                                        │
     │ 7. DataRow ('D')                        │
     │ <───────────────────────────────────── │
     │    ...                                  │
     │                                        │
     │ 8. CommandComplete ('C')               │
     │ <───────────────────────────────────── │
     │    或 PortalSuspended ('s')            │
     │    (如果 max_rows 达到限制)            │
     │                                        │
     │ 9. Sync ('S')                           │
     │ ─────────────────────────────────────> │
     │                                        │
     │ 10. ReadyForQuery ('Z')                │
     │ <───────────────────────────────────── │
     │                                        │
```

### 5.2 各阶段详解

#### Parse 阶段

- **限制**：一个 Parse 消息只能包含**一条**SQL语句
- **命名语句**：`stmt_name` 为空字符串表示未命名语句
- **生命周期**：未命名语句在下一个 Parse 或 Sync 时被替换

#### Bind 阶段

- **入口 (Portal)**：`portal_name` 为空表示未命名入口
- **参数绑定**：支持文本或二进制格式
- **格式代码**：0=文本, 1=二进制

#### Execute 阶段

- **max_rows=0**：返回所有行
- **max_rows>0**：返回指定行数后挂起 (PortalSuspended)
- **挂起后续**：可以再次 Execute 继续获取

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
     │                                        │
```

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
     │  ParseComplete | BindComplete | RowDescription       │
     │  DataRow | CommandComplete | ... | ReadyForQuery     │
     │                                                      │
```

### 7.3 关键规则

1. **Sync 作为边界**：Sync 消息标志一个提交段的结束
2. **错误处理**：出错后后端会跳过所有消息直到遇到 Sync
3. **响应顺序**：响应按请求顺序返回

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

---

## 9. 异步消息

后端可能在任何时间发送以下异步消息：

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
Int32(80877102)             // 取消请求代码 (0x12345678)
Int32(PID)                  // 后端进程ID
Int32(secret_key)           // 密钥 (从 BackendKeyData 获得)
```

**重要**：取消请求通过**新连接**发送，不通过原连接。

---

## 11. 读写分离场景分析

### 11.1 路由决策关键因素

```
┌─────────────────────────────────────────────────────────────┐
│                    读写分离代理路由决策                       │
├─────────────────────────────────────────────────────────────┤
│                                                             │
│  1. 事务状态检查 (ReadyForQuery 中的状态)                    │
│     ├── 'I' (Idle) → 可根据SQL类型路由                      │
│     ├── 'T' (In Transaction) → 必须保持主库会话             │
│     └── 'E' (Error) → 必须主库回滚                          │
│                                                             │
│  2. SQL 语句类型分析                                         │
│     ├── SELECT → 从库 (只读副本)                            │
│     ├── INSERT/UPDATE/DELETE → 主库                         │
│     ├── BEGIN/COMMIT/ROLLBACK → 关键事务控制                 │
│     └── SET/SHOW → 视情况而定                               │
│                                                             │
│  3. 会话状态追踪                                             │
│     ├── 预备语句 (Named Prepared Statements)                 │
│     ├── 入口 (Portals)                                       │
│     └── 会话参数 (ParameterStatus)                          │
│                                                             │
└─────────────────────────────────────────────────────────────┘
```

### 11.2 各消息类型的读写分离处理建议

#### 简单查询 (Query 'Q')

| 场景 | 处理建议 |
|------|---------|
| 单条 SELECT | 可路由到从库 |
| 多条语句 | **谨慎**：需要分析每条语句 |
| 事务控制语句 | 必须主库，保持会话状态 |

#### 扩展查询 (Parse/Bind/Execute)

| 阶段 | 处理建议 |
|------|---------|
| Parse | 分析 SQL，决定路由目标 |
| Bind | 必须在同一节点执行 |
| Execute | 保持与 Parse/Bind 相同节点 |
| Sync | 可重置路由决策 |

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

### 11.3 注意事项与限制

#### 1. 事务状态一致性

当 ReadyForQuery 返回 `'T'` (In Transaction) 时：
- **不能**将后续查询路由到不同节点
- 会话状态必须在同一节点保持
在读写分离场景中，事务状态的感知是确保数据一致性（避免主从延迟导致的读取不一致）和事务完整性的核心。通过监听 `PqMsg_ReadyForQuery` ('Z')，代理可以准确维护客户端会话的事务生命周期。

*   **事务状态指示器**：后端发来的 `ReadyForQuery` ('Z') 消息包含一个单字节负载，明确指出当前的事务状态：
    *   `I` (Idle)：空闲状态，当前不在事务块中。
    *   `T` (Transaction)：在事务块中（例如执行了 `BEGIN` 之后）。
    *   `E` (Error)：在失败的事务块中（例如事务中某条 SQL 报错，必须执行 `ROLLBACK` 才能退出）。
*   **隐式与显式事务的识别**：
    *   **显式事务**：客户端显式发送 `BEGIN` 或 `START TRANSACTION`。此时代理收到 'T' 状态，必须将连接“钉死（Pin）”在当前选定的后端节点（通常是写库，除非是明确的只读事务 `BEGIN READ ONLY`）。
    *   **隐式事务（多语句）**：如果在一个 `Query` ('Q') 消息中包含多条 SQL 语句（`SELECT ...; UPDATE ...;`），PostgreSQL 会在一个隐式事务中执行它们。虽然在多语句执行中间不会有 'Z' 消息中断，但代理必须通过提前的 SQL 解析将整个批处理路由到写库。
*   **连接锁定与路由绑定 (Connection Pinning)**：
    *   一旦进入事务态 (`T` 或 `E`)，代理**绝不能**再进行读写分离。所有的查询（包括普通的 `SELECT`）都必须路由到开启事务的同一个后端节点。这保证了事务内的“读己之所写（Read Your Own Writes）”以及 MVCC 快照的强一致性。
    *   只有当代理接收到事务结束（收到 `I` 状态的 'Z' 消息），意味着接收到了 `COMMIT` 或 `ROLLBACK` 并成功处理后，代理才能解除该会话与特定后端节点的绑定，并在下一条 SQL 到来时重新开启读写分离逻辑。
*   **错误事务状态 (`E`) 的处理**：
    *   如果在事务执行期间发生错误（如违反唯一约束，语法错误等），后端会返回 `ErrorResponse` ('E')，随后的 `ReadyForQuery` 会携带负载 `E`。
    *   在此状态下，任何后续除 `ROLLBACK` 或 `COMMIT`（效果同 `ROLLBACK`）之外的命令都会被后端忽略并返回错误。代理必须继续将请求路由给原后端，直到收到 'I' 状态，防止状态机在此期间被重置而导致请求错乱。
*   **保存点 (Savepoints) 的穿透**：
    *   在事务内部可能会使用 `SAVEPOINT` / `ROLLBACK TO SAVEPOINT`。这些操作不会改变宏观的 'T' 或 'E' 状态（除非完全回滚退出事务），因此代理不需要针对子事务实现特殊的连接切换，始终维持连接 Pin 状态即可。

#### 2. 预备语句同步

如果使用命名预备语句：
- 需要在所有节点同步预备语句
- 或者在代理层维护语句映射

#### 3. 会话参数同步

```
客户端 ──SET TimeZone='Asia/Shanghai'──> 主库
                                        ↓
                              需要同步到从库
```

#### 4. COPY 操作

COPY 操作涉及大量数据传输：
- COPY TO (导出)：可以从从库执行
- COPY FROM (导入)：必须主库

#### 5. 函数调用 (FunctionCall)

```
FunctionCall 'F' 消息
├── 需要分析函数特性
├── 只读函数 → 从库
└── 修改函数 → 主库
```

### 11.4 代理实现建议

#### 状态机设计

```
                    ┌─────────────┐
        ┌───────────│    IDLE     │◄────────────┐
        │           │   ('Z':'I') │             │
        │           └──────┬──────┘             │
        │                  │                     │
        │    Parse/Query   │                     │
        │   (分析SQL类型)   │                     │
        │                  ▼                     │
        │           ┌─────────────┐              │
        │     ┌────►│   PARSING   │              │
        │     │     │   BINDING   │              │
        │     │     └──────┬──────┘              │
        │     │            │ Execute             │
        │     │            ▼                     │
        │     │     ┌─────────────┐              │
        │     └─────┤  EXECUTING  │──────────────┤
        │           └─────────────┘   Sync       │
        │                                        │
        │           ┌─────────────┐              │
        └──────────►│ TRANSACTION │──────────────┘
                    │   ('Z':'T') │  Commit/Rollback
                    └─────────────┘
```

#### 消息缓冲策略

对于扩展查询协议：
```
客户端 ──Parse──> 代理 (缓冲，等待路由决策)
       ──Bind───> 代理 (缓冲)
       ──Execute─> 代理 (根据SQL类型决定目标)
                 │
                 ├── SELECT → 从库
                 └── 其他   → 主库
```

---

## 12. 关键源码文件

### 12.1 协议定义

| 文件 | 说明 |
|------|------|
| `src/include/libpq/protocol.h` | 消息类型标识符定义 |
| `src/include/libpq/libpq-be.h` | 后端 Port 结构定义 |
| `src/interfaces/libpq/libpq-int.h` | 前端内部结构定义 |

### 12.2 后端实现

| 文件 | 说明 |
|------|------|
| `src/backend/tcop/postgres.c` | 主消息处理循环，包含 exec_simple_query, exec_parse_message, exec_bind_message, exec_execute_message |
| `src/backend/tcop/pquery.c` | Portal 查询执行 |
| `src/backend/tcop/backend_startup.c` | 后端启动和认证流程 |
| `src/backend/libpq/pqcomm.c` | 底层通信实现 |
| `src/backend/libpq/pqformat.c` | 消息格式化 |
| `src/backend/libpq/auth.c` | 认证处理 |

### 12.3 前端实现 (libpq)

| 文件 | 说明 |
|------|------|
| `src/interfaces/libpq/fe-protocol3.c` | 协议解析核心 (pqParseInput3) |
| `src/interfaces/libpq/fe-connect.c` | 连接建立 |
| `src/interfaces/libpq/fe-exec.c` | 查询执行 |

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

*文档版本: 1.0*
*分析日期: 2026-03-02*
*基于 PostgreSQL 17.9 源码*
