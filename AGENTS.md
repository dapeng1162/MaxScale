# MaxScale 项目指南

> 本文档为 AI 代理提供 MaxScale 项目的背景、架构、构建和开发指南。

## 1. 项目概述

**MariaDB MaxScale** 是一个高性能的数据库代理，位于应用程序和数据库服务器之间，提供负载均衡、高可用性、读写分离等功能。

### 1.1 核心特性

- **读写分离**: 自动将读请求路由到从库，写请求路由到主库
- **负载均衡**: 支持多种负载均衡策略
- **高可用性**: 自动故障检测和故障转移
- **协议支持**: MariaDB/MySQL、PostgreSQL、NoSQL 等
- **模块化架构**: 支持自定义协议、路由器、过滤器、监控器

### 1.2 技术栈

| 组件 | 技术 |
|------|------|
| 编程语言 | C++ (C++17) |
| 构建系统 | CMake |
| 网络 I/O | epoll (Linux) |
| 线程模型 | 固定线程池 + 事件驱动 |
| SQL 解析 | SQLite 解析器插件 |

## 2. 项目结构

```
maxscale/
├── server/
│   ├── core/                    # 核心框架
│   │   ├── gateway.cc           # 程序入口
│   │   ├── routingworker.cc     # 路由工作线程
│   │   ├── mainworker.cc        # 主工作线程
│   │   ├── session.cc           # 会话管理
│   │   ├── service.cc           # 服务管理
│   │   ├── dcb.cc               # 连接描述符
│   │   ├── backend.cc           # 后端连接
│   │   ├── target.cc            # 路由目标
│   │   ├── filter.cc            # 过滤器框架
│   │   ├── router.cc            # 路由器框架
│   │   └── monitor.cc           # 监控器框架
│   │
│   └── modules/                 # 插件模块
│       ├── protocol/            # 协议模块
│       │   └── MariaDB/         # MySQL/MariaDB 协议
│       ├── routing/             # 路由模块
│       │   ├── readwritesplit/  # 读写分离
│       │   ├── readconnroute/   # 连接路由
│       │   └── schemarouter/    # 分片路由
│       ├── filter/              # 过滤器模块
│       │   ├── cache/           # 查询缓存
│       │   ├── masking/         # 数据脱敏
│       │   └── ...
│       ├── monitor/             # 监控器模块
│       │   ├── mariadbmon/      # MariaDB 监控
│       │   └── galeramon/       # Galera 监控
│       └── authenticator/       # 认证模块
│
├── include/maxscale/            # 公共头文件
│   ├── routing.hh               # 路由接口
│   ├── filter.hh                # 过滤器接口
│   ├── router.hh                # 路由器接口
│   ├── protocol2.hh             # 协议接口
│   ├── session.hh               # 会话接口
│   ├── target.hh                # 目标接口
│   ├── backend.hh               # 后端接口
│   ├── server.hh                # 服务器接口
│   └── dcb.hh                   # DCB 接口
│
├── maxctrl/                     # 命令行管理工具 (Node.js)
├── maxgui/                      # Web 管理界面 (Vue.js)
├── Documentation/               # 项目文档
├── system-test/                 # 系统测试
├── cmake/                       # CMake 模块
└── .build/                      # 构建目录
```

## 3. 核心架构

### 3.1 责任链模式

MaxScale 使用 **Chain of Responsibility** 模式处理请求：

```
Client ──▶ Protocol ──▶ Filter1 ──▶ Filter2 ──▶ ... ──▶ Router ──▶ Backend
              ▲                                                    │
              └────────────────────────────────────────────────────┘
                              (响应返回路径)
```

### 3.2 核心抽象

| 类/接口 | 职责 | 关键方法 |
|---------|------|---------|
| `DCB` | 连接描述符 | `read()`, `write()`, `ready_for_reading()` |
| `MXS_SESSION` | 客户端会话 | 管理生命周期、后端连接列表 |
| `Service` | 服务配置 | 路由器实例、服务器列表、过滤器链 |
| `Target` | 路由目标 | 服务器状态、端点接口 |
| `Backend` | 后端连接封装 | `connect()`, `write()`, `close()` |
| `RoutingWorker` | 工作线程 | epoll 事件循环、DCB 管理 |
| `Routable` | 可路由对象 | `routeQuery()`, `clientReply()` |

### 3.3 请求处理流程

```
1. 连接建立
   Listener ──▶ accept() ──▶ 选择 RoutingWorker ──▶ 创建 ClientDCB
   ──▶ MySQL 握手 ──▶ 认证 ──▶ 创建 MXS_SESSION ──▶ 创建 RouterSession

2. 查询处理
   ClientDCB::read() ──▶ Protocol 解析 ──▶ routeQuery() ──▶ Filter Chain
   ──▶ Router::routeQuery() ──▶ SQL 分类 ──▶ 选择后端 ──▶ Backend::write()

3. 响应处理
   BackendDCB::read() ──▶ clientReply() ──▶ Filter Chain (逆向)
   ──▶ Router::clientReply() ──▶ Protocol 打包 ──▶ ClientDCB::write()
```

## 4. 构建指南

### 4.1 构建步骤
cmake .build/ \
    -DCMAKE_INSTALL_PREFIX=/workspaces/run/mxs/,
        -DCMAKE_INSTALL_SYSCONFDIR=/workspaces/run/mxs/,
        -DBUILD_BINLOG=0,
        -DBUILD_CDC=0,
        -DBUILDGSSAPI=0,
        -DBUILD_KAFKACDC=0,
        -DBUILD_KAFKAIMPORTER=0,
        -DBUILD_MAXCTRL=1,
        -DBUILD_KMIP_KEY_MANAGER=0,
        -DBUILD_LDI=0,
        -DBUILD_MIRROR=0,
        -DBUILD_NOSQL=0,
        -DBUILD_POSTGRES=1,
        -DBUILD_STORAGE_MEMCACHED=0,
        -DBUILD_STORAGE_REDIS=0,
        -DBUILD_SYSTEM_TESTS=1,
        -DDEFAULT_CACHEDIR=/workspaces/run/mxs/cache,
        -DMAXSCALE_CONFDIR=/workspaces/run/mxs/conf,
        -DDEFAULT_MODULE_CONFIGDIR=/workspaces/run/mxs/conf,
        -DDEFAULT_LOGDIR=/workspaces/run/mxs/log,
        -DMAXSCALE_LIBDIR=/workspaces/run/mxs/lib,
        -DDEFAULT_DATADIR=/workspaces/run/mxs/lib,
        -DDEFAULT_LANGDIR=/workspaces/run/mxs/lib,
        -DMAXSCALE_VARDIR=/workspaces/run/mxs/var,
        -DDEFAULT_CONFIGDIR=/workspaces/run/mxs/conf,
        -DDEFAULT_SYSTEMD_CONFIGDIR=/workspaces/run/mxs/etc/systemd/system/maxscale.service.d,
        -DBUILD_VAULT_KEY_MANAGER=0,
        -DCMAKE_INSTALL_RPATH=/workspaces/run/mxs/lib,
        -DCMAKE_BUILD_WITH_INSTALL_RPATH=ON,
        -DCMAKE_EXPORT_COMPILE_COMMANDS=ON,
        -DBUILD_TESTS=Y,
        -DWITH_SYSTEM_NODEJS=1

# Build 
# 注意 build的日志比较长，要看完整确定是否编译通过
make -j8 -C .build

# 每次编译之后，在集成测试环境启动一下
bin/maxscale -f conf/pg.conf  --nodaemon

# 注意这个启动是在前台的，要新启动一个Bash进程来执行，或者去掉--nodaemon，如果选择去掉--nodaemon，需要先kill之前已经存在的maxscale 进程

# Install  .build // install到集成测试目录/w
make install 


### 4.2 常用 CMake 选项

| 选项 | 说明 | 默认值 |
|------|------|--------|
| `CMAKE_BUILD_TYPE` | 构建类型 (Debug/Release) | Release |
| `BUILD_TESTS` | 构建测试 | OFF |
| `BUILD_MYSQL|BUILD_POSTGRESQL` | 构建特定协议支持 | ON |
| `WITH_ASAN` | 启用 AddressSanitizer | OFF |
| `WITH_TSAN` | 启用 ThreadSanitizer | OFF |

## 5. AI 代理工作原则

### 5.1 任务执行规范

**重要规则**：对于所有用户提出的任务，AI 代理必须遵循以下流程：

1. **制定详细执行计划**：在正式实施前，先向用户提交详细的执行计划，包括但不限于：
   - 任务目标与范围
   - 实施步骤与顺序
   - 涉及的文件和模块
   - 预期结果与验证方式
   - 风险评估（如适用）

2. **等待用户确认**：执行计划必须等待用户确认后方可实施。

3. **执行过程反馈**：在实施过程中，如遇到计划外的情况，应及时向用户汇报并寻求指导。

> ⚠️ **此规则适用于所有后续任务，除非用户明确免除**。

## 6. 开发指南

### 6.1 代码规范

完整代码规范参见 [Development/coding-style-and-guidelines.md](Development/coding-style-and-guidelines.md)。

**简要说明**:
- **语言标准**: C++17
- **代码格式化**: 使用 `uncrustify -c uncrustify.cfg`

### 6.2 添加新模块

**创建新过滤器示例:**

```cpp
// include/maxscale/myfilter.hh
#pragma once
#include <maxscale/filter.hh>

namespace maxscale {

class MyFilter : public Filter {
public:
    static std::unique_ptr<Filter> create(const std::string& name);
    std::shared_ptr<FilterSession> newSession(MXS_SESSION* session, SERVICE* service) override;
    // ...
};

class MyFilterSession : public FilterSession {
public:
    bool routeQuery(GWBUF&& packet) override;
    bool clientReply(GWBUF&& packet, const mxs::ReplyRoute& down, const mxs::Reply& reply) override;
};

}
```

### 6.3 调试技巧

**日志级别:**
```cpp
MXS_ERROR("Error message");    // 错误
MXS_WARNING("Warning");        // 警告
MXS_NOTICE("Notice");          // 通知
MXS_INFO("Info message");      // 信息 (开发调试)
MXS_DEBUG("Debug message");    // 调试 (仅 Debug 构建)
```

**配置日志:**
```ini
[maxscale]
log_info=true
log_debug=true
ms_timestamp=true
```

## 7. 配置示例

### 7.1 基本读写分离配置

```ini
[maxscale]
threads=auto
log_info=true

[server1]
type=server
address=192.168.1.1
port=3306

[server2]
type=server
address=192.168.1.2
port=3306

[server3]
type=server
address=192.168.1.3
port=3306

[MariaDB-Monitor]
type=monitor
module=mariadbmon
servers=server1,server2,server3
user=monitor
password=monitor_pass
monitor_interval=2000ms
auto_failover=true

[Read-Write-Service]
type=service
router=readwritesplit
servers=server1,server2,server3
user=app_user
password=app_pass
slave_selection_criteria=least_current_operations
max_replication_lag=10s

[Read-Write-Listener]
type=listener
service=Read-Write-Service
protocol=mariadbprotocol
port=3306
```

## 8. 测试

### 8.1 单元测试

```bash
cd .build
ninja unittest
c test/unit_tests
```

### 8.2 集成测试

集成测试位于 `system-test/` 目录，需要已配置好的 PostgreSQL 测试环境。

#### PostgreSQL 集成测试环境

**MaxScale 环境**:

| 组件 | 配置 |
|------|------|
| 运行目录 | `/workspaces/run/mxs` |
| 配置文件 | `/workspaces/run/mxs/conf/pg.conf` |
| 二进制文件 | `/workspaces/run/mxs/bin/maxscale` |
| 日志| `/workspaces/run/mxs/log/maxscale.log` |
| 代理端口（pg协议） | `4008` |
| 代理API端口 | `8989` |

**PostgreSQL 环境**:

| 组件 | 配置 |
|------|------|
| 基础目录 | `/workspaces/run/pg` |
| 二进制/脚本目录 | `/workspaces/run/pg/bin` (含启停脚本) |
| 主库数据目录 | `/workspaces/run/pg/data` (端口 5432) |
| 从库数据目录 | `/workspaces/run/pg/data_slave` (端口 5433) |
| 主库连接 | `127.0.0.1:5432` |
| 从库连接 | `127.0.0.1:5433` |
| 测试账号/密码 | `test/test` |
| 测试数据库 | `test` |

#### pg_rwsplit_basic 集成测试步骤

```bash
# Step 1: 编译关键模块
make -j8 -C .build pgreadwritesplit postgresprotocol maxscale-common

# Step 2: 安装/复制模块到测试目录
make install -C .build
# 或手动复制（如果 make install 失败）:
# cp .build/server/modules/routing/pgreadwritesplit/libpgreadwritesplit.so.1.0.0 /workspaces/run/mxs/lib/
# ln -sf libpgreadwritesplit.so.1.0.0 /workspaces/run/mxs/lib/libpgreadwritesplit.so
# cp .build/server/modules/protocol/postgres/libpostgresprotocol.so.1.0.0 /workspaces/run/mxs/lib/
# ln -sf libpostgresprotocol.so.1.0.0 /workspaces/run/mxs/lib/libpostgresprotocol.so

# Step 3: 检查 PostgreSQL 后端状态
pg_isready -h 127.0.0.1 -p 5432  # 主库
pg_isready -h 127.0.0.1 -p 5433  # 从库

# Step 4: 停止已运行的 MaxScale
pkill maxscale

# Step 5: 启动 MaxScale (后台运行)
cd /workspaces/run/mxs
nohup ./bin/maxscale -f conf/pg.conf --nodaemon > /tmp/maxscale.log 2>&1 &
sleep 3

# Step 6: 验证 MaxScale 启动
ps aux | grep maxscale | grep -v grep
ss -tlnp | grep maxscale  # 应看到 4008 端口监听

# Step 7: 运行集成测试
cd /workspaces/maxscale/.build/system-test
./pg_rwsplit_basic
```

#### 测试结果说明
> **注意**: 每次修改 `pgreadwritesplit` 模块代码后，**必须**运行 `pg_rwsplit_basic` 集成测试进行验证。

#### 其他 PostgreSQL 集成测试

```bash
cd /workspaces/maxscale/.build/system-test

# 运行所有 PostgreSQL 测试
./pgreadwritesplit_rules  # 读写分离规则测试
./pgqueryclassifier       # 查询分类器测试
./pgtrxtracker            # 事务追踪测试
./pg_alter_table          # ALTER TABLE 测试
./pg_create_table         # CREATE TABLE 测试
./pg_drop_table           # DROP TABLE 测试
```

### 8.3 手动测试

```bash
# 直接连接 MaxScale PostgreSQL 端口进行测试
psql -h 127.0.0.1 -p 4008 -U test -d test

# 验证读写分离
SELECT pg_is_in_recovery();  -- 应返回 't' (从库)
CREATE TABLE test_tbl(id int);  -- 写操作应路由到主库
INSERT INTO test_tbl VALUES (1);
SELECT * FROM test_tbl;
DROP TABLE test_tbl;

# 使用 maxctrl 查看状态
maxctrl list servers
maxctrl list services
maxctrl list sessions
maxctrl show service pg-service
```

## 9. 分析文档索引

项目分析文档位于 `analysis/` 目录：

| 文档 | 内容 |
|------|------|
| `mxs_core_framework.md` | 核心框架架构分析 |
| `mysql_rwsplit_analysis.md` | MySQL 读写分离实现分析 |
| `pg_protocol_analysis.md` | PostgreSQL 协议分析 |
| `documentation_structure_analysis.md` | 文档结构分析 |
| `filters_analysis.md` | 过滤器模块分析 |
| `monitors_analysis.md` | 监控器模块分析 |

## 10. 常见问题

### Q: 如何添加对新数据库协议的支持？

A: 需要实现 `ProtocolModule` 接口，参考 `server/modules/protocol/MariaDB/` 的实现。

### Q: 如何调试路由问题？

A: 启用 `log_info=true`，查看 SQL 分类和路由决策日志。使用 `maxctrl show service` 查看服务状态。

### Q: 如何添加新的过滤器？

A: 继承 `Filter` 和 `FilterSession` 类，实现必要的方法，参考 `server/modules/filter/cache/`。

### Q: 构建失败怎么办？

A: 检查依赖是否完整，查看 `.build/CMakeFiles/CMakeError.log` 获取详细错误信息。

## 11. 参考资料

- **文档**: [Documentation/Documentation-Contents.md](Documentation/Documentation-Contents.md)
- **配置指南**: [Documentation/Getting-Started/Configuration-Guide.md](Documentation/Getting-Started/Configuration-Guide.md)
- **API 文档**: [Documentation/REST-API/API.md](Documentation/REST-API/API.md)
- **源码**: https://github.com/mariadb-corporation/MaxScale

---

*本文档基于 MaxScale 24.02 版本编写*
