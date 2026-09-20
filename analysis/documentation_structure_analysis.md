# MaxScale 项目文档结构分析

## 1. 文档概述

MaxScale 的文档位于 `Documentation/` 目录，采用 Markdown 格式编写，结构清晰，涵盖了从入门到高级的各个方面。

## 2. 文档目录结构

```
Documentation/
├── About/                          # 关于 MaxScale
│   ├── About-MaxScale.md           # 项目介绍
│   ├── Limitations.md              # 限制说明
│   └── Support-for-10.2.md         # 版本支持
│
├── Getting-Started/                # 入门指南
│   ├── MariaDB-MaxScale-Installation-Guide.md  # 安装指南
│   ├── Building-MaxScale-from-Source-Code.md   # 源码构建
│   ├── Configuration-Guide.md                    # 配置指南 (核心文档)
│   └── MaxGUI.md                                 # Web 界面
│
├── Tutorials/                      # 教程
│   ├── MaxScale-Tutorial.md                      # 主教程
│   ├── Read-Write-Splitting-Tutorial.md          # 读写分离教程
│   ├── Connection-Routing-Tutorial.md            # 连接路由教程
│   ├── Filter-Tutorial.md                        # 过滤器教程
│   ├── REST-API-Tutorial.md                      # REST API 教程
│   └── ...
│
├── Routers/                        # 路由器模块文档
│   ├── ReadWriteSplit.md                         # 读写分离 (核心)
│   ├── ReadConnRoute.md                          # 连接路由
│   ├── SchemaRouter.md                           # 分片路由
│   ├── Binlogrouter.md                           # Binlog 路由
│   ├── Avrorouter.md                             # Avro 路由
│   └── ...
│
├── Filters/                        # 过滤器模块文档
│   ├── Cache.md                                  # 查询缓存
│   ├── Masking.md                                # 数据脱敏
│   ├── Regex-Filter.md                           # 正则过滤
│   ├── RewriteFilter.md                          # 重写过滤
│   └── ...
│
├── Monitors/                       # 监控器模块文档
│   ├── Monitor-Common.md                         # 通用配置
│   ├── MariaDB-Monitor.md                        # MariaDB 监控
│   └── Galera-Monitor.md                         # Galera 监控
│
├── Protocols/                      # 协议模块文档
│   ├── MariaDB.md                                # MariaDB 协议
│   ├── CDC.md                                    # CDC 协议
│   └── NoSQL.md                                  # NoSQL 协议
│
├── Authenticators/                 # 认证模块文档
│   ├── Authentication-Modules.md                 # 认证概述
│   ├── MySQL-Authenticator.md                    # MySQL 认证
│   ├── GSSAPI-Authenticator.md                   # GSSAPI 认证
│   └── ...
│
├── REST-API/                       # REST API 文档
│   ├── API.md                                    # API 总览
│   ├── Resources-*.md                            # 各资源接口
│   └── templates/                                # 文档模板
│
├── Reference/                      # 参考文档
│   ├── MaxCtrl.md                                # 命令行工具
│   ├── Hint-Syntax.md                            # 路由提示语法
│   ├── Module-Commands.md                        # 模块命令
│   └── Hardening.md                              # 安全加固
│
├── Release-Notes/                  # 发布说明
│   └── MaxScale-24.02.*-Release-Notes.md
│
└── Upgrading/                      # 升级指南
    └── Upgrading-MaxScale.md
```

## 3. 核心文档详解

### 3.1 配置指南 (Configuration-Guide.md)

这是最重要的文档之一，定义了 MaxScale 的配置体系：

#### 核心概念

| 概念 | 说明 |
|------|------|
| Server | 代表一个后端数据库服务器 |
| Monitor | 监控集群状态的模块 |
| Service | 将多个后端抽象为一个虚拟数据库 |
| Router | 路由请求的模块 |
| Filter | 请求处理链中的过滤器 |
| Listener | 监听端口，接收客户端连接 |

#### 配置示例结构

```ini
[maxscale]
threads=auto

[server1]
type=server
address=192.168.1.1
port=3306

[server2]
type=server
address=192.168.1.2
port=3306

[MariaDB-Monitor]
type=monitor
module=mariadbmon
servers=server1,server2

[Read-Write-Service]
type=service
router=readwritesplit
servers=server1,server2

[Read-Write-Listener]
type=listener
service=Read-Write-Service
protocol=mariadbprotocol
port=3306
```

### 3.2 读写分离文档 (ReadWriteSplit.md)

详细介绍了最核心的路由器模块：

#### 关键参数

| 参数 | 说明 | 默认值 |
|------|------|--------|
| `max_slave_connections` | 最大从库连接数 | 255 |
| `slave_connections` | 初始从库连接数 | 255 |
| `max_replication_lag` | 最大复制延迟 | 0s (禁用) |
| `slave_selection_criteria` | 从库选择策略 | least_current_operations |
| `master_accept_reads` | 主库是否接受读请求 | false |
| `master_failure_mode` | 主库故障处理模式 | fail_on_write |
| `transaction_replay` | 事务重放 | false |
| `causal_reads` | 因果读 | none |

#### 从库选择策略

- `least_current_operations`: 最少当前操作数 (默认)
- `adaptive_routing`: 自适应路由（基于响应时间）
- `least_behind_master`: 最小复制延迟
- `least_global_connections`: 最少全局连接数
- `least_router_connections`: 最少路由层连接数

### 3.3 MariaDB 协议文档 (MariaDB.md)

介绍了协议模块的配置：

- `allow_replication`: 是否允许复制协议 (默认 true)

## 4. 文档间关系图

```
┌─────────────────────────────────────────────────────────────────────┐
│                         文档依赖关系                                  │
├─────────────────────────────────────────────────────────────────────┤
│                                                                     │
│  Getting-Started/Configuration-Guide.md                             │
│      │                                                              │
│      ├── 引用 ──▶ Routers/ReadWriteSplit.md                         │
│      ├── 引用 ──▶ Routers/ReadConnRoute.md                          │
│      ├── 引用 ──▶ Monitors/MariaDB-Monitor.md                       │
│      ├── 引用 ──▶ Filters/*.md                                      │
│      └── 引用 ──▶ Protocols/MariaDB.md                              │
│                                                                     │
│  Tutorials/Read-Write-Splitting-Tutorial.md                         │
│      │                                                              │
│      ├── 依赖 ──▶ Routers/ReadWriteSplit.md                         │
│      └── 依赖 ──▶ Getting-Started/Configuration-Guide.md            │
│                                                                     │
│  Routers/ReadWriteSplit.md                                          │
│      │                                                              │
│      ├── 引用 ──▶ Filters/CCRFilter.md (causal_reads)               │
│      └── 引用 ──▶ Monitors/Monitor-Common.md                        │
│                                                                     │
└─────────────────────────────────────────────────────────────────────┘
```

## 5. 关键学习路径

### 5.1 初学者路径

1. `About/About-MaxScale.md` - 了解 MaxScale 是什么
2. `Getting-Started/MariaDB-MaxScale-Installation-Guide.md` - 安装
3. `Getting-Started/Configuration-Guide.md` - 基础配置
4. `Tutorials/MaxScale-Tutorial.md` - 基础教程

### 5.2 读写分离专题路径

1. `Routers/ReadWriteSplit.md` - 读写分离详解
2. `Tutorials/Read-Write-Splitting-Tutorial.md` - 实战教程
3. `Filters/CCRFilter.md` - 一致性读取
4. `Reference/Hint-Syntax.md` - 路由提示

### 5.3 开发者路径

1. `Getting-Started/Building-MaxScale-from-Source-Code.md` - 源码构建
2. `Documentation-Contents.md` - 文档索引
3. `Reference/Module-Commands.md` - 模块命令
4. `REST-API/API.md` - REST API

## 6. 文档特点分析

### 6.1 优点

1. **结构清晰**: 按功能模块组织，易于查找
2. **示例丰富**: 包含大量配置示例和代码片段
3. **版本标注**: 参数变更会标注版本信息
4. **交叉引用**: 文档间有良好的链接关系

### 6.2 待改进点

1. **中文文档缺失**: 目前只有英文文档
2. **架构图较少**: 缺少更多可视化架构图
3. **故障排查**: 缺少专门的故障排查指南

## 7. 与代码的对应关系

| 文档路径 | 对应代码路径 |
|---------|-------------|
| `Routers/ReadWriteSplit.md` | `server/modules/routing/readwritesplit/` |
| `Filters/Cache.md` | `server/modules/filter/cache/` |
| `Monitors/MariaDB-Monitor.md` | `server/modules/monitor/mariadbmon/` |
| `Protocols/MariaDB.md` | `server/modules/protocol/MariaDB/` |
| `Authenticators/*.md` | `server/modules/authenticator/` |

## 8. 总结

MaxScale 的文档体系完整，从入门到高级使用都有覆盖。核心文档包括：

1. **Configuration-Guide.md** - 配置体系的权威参考
2. **ReadWriteSplit.md** - 最常用功能的详细说明
3. **Tutorials/** - 实践指南

理解这些文档有助于快速掌握 MaxScale 的配置和使用。
