# MaxScale 项目分析文档索引

## 分析文档列表

本目录包含对 MariaDB MaxScale 项目的深度技术分析文档。

### 📁 分析文档

| 文档 | 说明 | 关键内容 |
|------|------|---------|
| [mxs_core_framework.md](./mxs_core_framework.md) | **核心框架分析** | 架构设计、责任链模式、核心类、请求处理流程 |
| [mysql_rwsplit_analysis.md](./mysql_rwsplit_analysis.md) | **MySQL 读写分离分析** | 路由决策、SQL 分类、后端选择、MySQL 协议 |
| [pg_protocol_analysis.md](./pg_protocol_analysis.md) | **PostgreSQL 协议分析** | 消息格式、连接流程、扩展查询、管道化 |
| [documentation_structure_analysis.md](./documentation_structure_analysis.md) | **文档结构分析** | 文档体系、学习路径、与代码对应关系 |
| [filters_analysis.md](./filters_analysis.md) | **过滤器模块分析** | 过滤器类型、接口、链式处理、核心过滤器 |
| [monitors_analysis.md](./monitors_analysis.md) | **监控器模块分析** | 监控流程、故障转移、状态更新、与路由器交互 |

## 快速导航

### 1. 想理解 MaxScale 整体架构

阅读顺序：
1. [mxs_core_framework.md](./mxs_core_framework.md) - 核心框架
2. [documentation_structure_analysis.md](./documentation_structure_analysis.md) - 文档体系
3. [monitors_analysis.md](./monitors_analysis.md) - 监控器
4. [filters_analysis.md](./filters_analysis.md) - 过滤器

### 2. 想深入理解读写分离

阅读顺序：
1. [mysql_rwsplit_analysis.md](./mysql_rwsplit_analysis.md) - 读写分离实现
2. [mxs_core_framework.md](./mxs_core_framework.md) - 请求处理流程
3. [monitors_analysis.md](./monitors_analysis.md) - 监控器如何影响路由

### 3. 想了解协议层实现

阅读顺序：
1. [pg_protocol_analysis.md](./pg_protocol_analysis.md) - PostgreSQL 协议 (最详细)
2. [mysql_rwsplit_analysis.md](./mysql_rwsplit_analysis.md) - MySQL 协议参考章节
3. [mxs_core_framework.md](./mxs_core_framework.md) - DCB/网络层

### 4. 想开发新模块

阅读顺序：
1. [mxs_core_framework.md](./mxs_core_framework.md) - 接口定义
2. [filters_analysis.md](./filters_analysis.md) - 过滤器开发示例
3. [monitors_analysis.md](./monitors_analysis.md) - 监控器开发参考

## 核心架构图

```
┌─────────────────────────────────────────────────────────────────────────────┐
│                           MaxScale 整体架构                                  │
├─────────────────────────────────────────────────────────────────────────────┤
│                                                                             │
│  ┌─────────────────────────────────────────────────────────────────────┐   │
│  │                        配置层 (Configuration)                        │   │
│  │  - maxscale.cnf 解析                                                │   │
│  │  - 运行时配置管理                                                     │   │
│  └─────────────────────────────────────────────────────────────────────┘   │
│                                    │                                        │
│                                    ▼                                        │
│  ┌─────────────────────────────────────────────────────────────────────┐   │
│  │                      核心框架 (Core Framework)                       │   │
│  │                                                                      │   │
│  │   ┌───────────┐   ┌───────────┐   ┌───────────┐   ┌───────────┐     │   │
│  │   │MainWorker │   │ RoutingWorker Pool                              │   │
│  │   │(监听端口) │   │ (处理连接/路由)                                  │   │
│  │   └───────────┘   └───────────┘   └───────────┘   └───────────┘     │   │
│  │        │                                                             │   │
│  │        ▼                                                             │   │
│  │   ┌─────────────────────────────────────────────────────────────┐   │   │
│  │   │                   DCB / Session 管理                         │   │   │
│  │   │  - ClientDCB: 客户端连接                                     │   │   │
│  │   │  - BackendDCB: 后端连接                                      │   │   │
│  │   │  - MXS_SESSION: 会话状态                                     │   │   │
│  │   └─────────────────────────────────────────────────────────────┘   │   │
│  └─────────────────────────────────────────────────────────────────────┘   │
│                                    │                                        │
│                                    ▼                                        │
│  ┌─────────────────────────────────────────────────────────────────────┐   │
│  │                        模块层 (Modules)                              │   │
│  │                                                                      │   │
│  │   ┌─────────────┐   ┌─────────────┐   ┌─────────────┐              │   │
│  │   │  Protocol   │   │   Monitor   │   │   Filter    │              │   │
│  │   │             │   │             │   │             │              │   │
│  │   │ MariaDB     │   │ mariadbmon  │   │ Cache       │              │   │
│  │   │ PostgreSQL  │   │ galeramon   │   │ Masking     │              │   │
│  │   │ ...         │   │ ...         │   │ ...         │              │   │
│  │   └──────┬──────┘   └──────┬──────┘   └──────┬──────┘              │   │
│  │          │                 │                 │                      │   │
│  │          └─────────────────┴─────────────────┘                      │   │
│  │                            │                                        │   │
│  │                            ▼                                        │   │
│  │   ┌─────────────────────────────────────────────────────────────┐   │   │
│  │   │                         Router                              │   │   │
│  │   │                                                              │   │   │
│  │   │  ┌─────────────┐  ┌─────────────┐  ┌─────────────┐          │   │   │
│  │   │  │readwritesplit│  │readconnroute│  │schemarouter │  ...     │   │   │
│  │   │  └─────────────┘  └─────────────┘  └─────────────┘          │   │   │
│  │   └─────────────────────────────────────────────────────────────┘   │   │
│  └─────────────────────────────────────────────────────────────────────┘   │
│                                    │                                        │
│                                    ▼                                        │
│  ┌─────────────────────────────────────────────────────────────────────┐   │
│  │                      后端连接层 (Backend)                            │   │
│  │                                                                      │   │
│  │   ┌───────────┐   ┌───────────┐   ┌───────────┐                    │   │
│  │   │  Server1  │   │  Server2  │   │  Server3  │  ...               │   │
│  │   │ (Master)  │   │ (Slave)   │   │ (Slave)   │                    │   │
│  │   └───────────┘   └───────────┘   └───────────┘                    │   │
│  └─────────────────────────────────────────────────────────────────────┘   │
│                                                                             │
└─────────────────────────────────────────────────────────────────────────────┘
```

## 请求处理流程

```
┌─────────────────────────────────────────────────────────────────────────────┐
│                           SQL 请求处理流程                                   │
├─────────────────────────────────────────────────────────────────────────────┤
│                                                                             │
│  Client                                                                     │
│    │ 发送 COM_QUERY                                                          │
│    ▼                                                                        │
│  ┌─────────────────┐                                                        │
│  │ MariaDBProtocol │  解析 MySQL 协议                                        │
│  │  (Client)       │                                                        │
│  └────────┬────────┘                                                        │
│           │ routeQuery()                                                     │
│           ▼                                                                 │
│  ┌─────────────────────────────────────────────────────────────────────┐   │
│  │                      Filter Chain                                    │   │
│  │  ┌─────────┐    ┌─────────┐    ┌─────────┐                         │   │
│  │  │ QLA     │───▶│ Masking │───▶│ Cache   │───▶ ...                  │   │
│  │  │ (日志)  │    │ (脱敏)  │    │ (缓存)  │                         │   │
│  │  └─────────┘    └─────────┘    └─────────┘                         │   │
│  └─────────────────────────────────────────────────────────────────────┘   │
│           │                                                                 │
│           ▼                                                                 │
│  ┌─────────────────┐                                                        │
│  │ ReadWriteSplit  │  1. SQL 解析分类                                        │
│  │   (Router)      │  2. 确定路由目标 (Master/Slave)                          │
│  │                 │  3. 选择具体后端                                         │
│  │                 │  4. 发送查询                                            │
│  └────────┬────────┘                                                        │
│           │                                                                 │
│           ▼                                                                 │
│  ┌─────────────────┐                                                        │
│  │ MariaDBProtocol │  打包 MySQL 协议                                        │
│  │   (Backend)     │                                                        │
│  └────────┬────────┘                                                        │
│           │                                                                 │
│           ▼                                                                 │
│  ┌─────────────────┐                                                        │
│  │   MySQL Server  │                                                        │
│  └─────────────────┘                                                        │
│                                                                             │
│  响应沿原路返回                                                              │
│                                                                             │
└─────────────────────────────────────────────────────────────────────────────┘
```

## 关键代码路径

### 核心框架

| 组件 | 头文件 | 实现文件 |
|------|--------|---------|
| DCB | `include/maxscale/dcb.hh` | `server/core/dcb.cc` |
| Session | `include/maxscale/session.hh` | `server/core/session.cc` |
| Service | `include/maxscale/service.hh` | `server/core/service.cc` |
| Target | `include/maxscale/target.hh` | `server/core/target.cc` |
| Backend | `include/maxscale/backend.hh` | `server/core/backend.cc` |
| RoutingWorker | `include/maxscale/routingworker.hh` | `server/core/routingworker.cc` |

### 模块

| 模块类型 | 路径 |
|---------|------|
| Protocol | `server/modules/protocol/` |
| Router | `server/modules/routing/` |
| Filter | `server/modules/filter/` |
| Monitor | `server/modules/monitor/` |
| Authenticator | `server/modules/authenticator/` |

## 版本信息

- **分析日期**: 2026-03-05
- **MaxScale 版本**: 24.02.x (基于源码分析)
- **PostgreSQL 协议版本**: 17.9

## 参考文档

- [MariaDB MaxScale 官方文档](../Documentation/Documentation-Contents.md)
- [配置指南](../Documentation/Getting-Started/Configuration-Guide.md)
- [读写分离文档](../Documentation/Routers/ReadWriteSplit.md)

---

*这些分析文档基于 MaxScale 源码和官方文档编写，用于深入理解项目架构和实现原理。*
