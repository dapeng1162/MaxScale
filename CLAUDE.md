# CLAUDE.md

This file provides guidance to Claude Code (claude.ai/code) when working with code in this repository.

## Project Overview

MaxScale is an intelligent database proxy by MariaDB Corporation that forwards database statements to backend servers using complex routing rules. It provides load balancing, high availability, and a plugin-based architecture supporting different protocols and routing decisions.

## Build Commands

```bash
# Configure with CMake (in .build directory)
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
        -DMAXSCALE_LIBDIR:q=/workspaces/run/mxs/lib,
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

# 每次编译之后，在集成测试环境启动一下，看看是否能启动成功，检查方式为查看日志，环境信息参考后面的， **System tests** 环境信息，启动方式如下：
bin/maxscale -f conf/pg.conf  --nodaemon

# Install  .build // install到集成测试目录/w
make install 

# Run all tests
ctest --timeout 120 --output-on-failure -j8 -C .build

# Run a single test
ctest -R test_name -V -C .build

# Build without tests
cmake .build/ -DBUILD_TESTS=N
make -j8 -C .build
```

The build requires dependencies like OpenSSL, GSSAPI, PAM, ODBC, libcurl, libuuid, GNUTLS, ZSTD, and others. The BUILD directory contains scripts like `install_build_deps.sh` for installing dependencies on common Linux distributions.

## Architecture

MaxScale has a modular, plugin-based architecture:

- **Core Server** (`server/core/`): Contains the main proxy logic, session management, configuration, DCB (descriptor control block), routing workers, listeners, and monitoring infrastructure.
- **Protocol Modules** (`server/modules/protocol/`): Implements database protocols (MariaDB, CDC).
- **Router Modules** (`server/modules/routing/`): Implements routing strategies:
  - `readwritesplit` - Splits read/write queries to appropriate servers
  - `readconnroute` - Simple read/write connection routing
  - `schemarouter` - Routes based on database schema
  - `smartrouter` - Advanced routing with causal reads
  - `avrorouter`, `kafkacdc` - CDC/binary log routing
  - `replicator`, `pinloki` - Binary log replication
- **Filter Modules** (`server/modules/filter/`): Query/result processing (cache, masking, rewrite, hint, tee, etc.)
- **Monitor Modules** (`server/modules/monitor/`): Backend server monitoring (galeramon, mariadbmon, pgmon)
- **Authenticator Modules** (`server/modules/authenticator/`): Authentication methods (MariaDB, PAM, GSSAPI, Ed25519)
- **Parser Plugins** (`server/modules/parser_plugin/`): SQL parsing (embedded, pg_query, sqlite)

## Key Concepts

- **Services**: Define a listener port and which router to use
- **Listeners**: Network endpoints that accept client connections
- **Servers**: Backend database servers
- **Routing**: Queries are classified (read/write/transaction) and routed based on router configuration
- **Sessions**: Each client connection has a session that maintains state
- **DCB (Descriptor Control Block)**: Represents network connections
- **Workers**: Multiple routing workers process queries in parallel

## Testing
- **Unit tests** (`server/core/test/`): Built via CMake when `BUILD_TESTS=Y`. Run with `ctest`.
- **System tests** (`system-test/`): Integration tests using Docker/mdbci that test full MaxScale functionality with real database backends.
- Tests use the CTest framework. Individual tests can be run with `ctest -R test_name`.
- **System tests** 环境信息
  maxscale运行目录: /workspaces/run/mxs
  配置文件: /workspaces/run/mxs/pg.conf
  二进制: /workspaces/run/mxs/bin
  其他信息(如日志），参考 /workspaces/run/mxs/pg.conf
  pg的运行base目录：/workspaces/run/pg
  pg的二进制： /workspaces/run/pg/bin
  pg的测试账号：test，密码：test  测试库：test，
  pg连接地址：主库127.0.0.1:5432， 从库主库127.0.0.1:5433

### pgreadwritesplit 集成测试流程 (重要)

**要求**: 每次修改 `pgreadwritesplit` 模块代码后，**必须**运行集成测试 `pg_rwsplit_basic` 进行验证。

#### 集成测试步骤 (pg_rwsplit_basic)

```bash
# Step 1: 编译并安装（如果遇到 system-test 编译错误，见下方备选方案）
make -j8 -C .build
make install -C .build

# 备选方案：如果 make 全量编译失败（如 bulk_insert.cc 错误），仅编译安装关键模块
make -j8 -C .build pgreadwritesplit postgresprotocol maxscale-common
# 然后手动复制更新的模块到测试目录
cp /workspaces/maxscale/.build/server/modules/routing/pgreadwritesplit/libpgreadwritesplit.so.1.0.0 /workspaces/run/mxs/lib/
ln -sf libpgreadwritesplit.so.1.0.0 /workspaces/run/mxs/lib/libpgreadwritesplit.so
cp /workspaces/maxscale/.build/server/modules/protocol/postgres/libpostgresprotocol.so.1.0.0 /workspaces/run/mxs/lib/
ln -sf libpostgresprotocol.so.1.0.0 /workspaces/run/mxs/lib/libpostgresprotocol.so

# Step 2: 确保 PostgreSQL 后端运行正常
pg_isready -h 127.0.0.1 -p 5432  # 主库
pg_isready -h 127.0.0.1 -p 5433  # 从库

# Step 3: 停止已运行的 MaxScale
pkill maxscale

# Step 4: 启动 MaxScale (在后台运行)
cd /workspaces/run/mxs
./bin/maxscale -f conf/pg.conf --nodaemon > /tmp/maxscale.log 2>&1 &
sleep 3  # 等待启动完成

# Step 5: 验证 MaxScale 是否启动
ps aux | grep maxscale | grep -v grep

# Step 6: 运行集成测试
cd /workspaces/maxscale/.build
ctest -R pg_rwsplit_basic -V
```

#### 测试结果说明

- **Test 1 (MaxScale alive)**: 验证 MaxScale 启动正常
- **Test 2 (Read routing)**: 验证读请求路由到从库 (`pg_is_in_recovery() = 't'`)
- **Test 3 (Write routing)**: 验证写请求路由到主库
- **Test 4 (Replication sync)**: 验证主从复制同步 (**可能因环境问题失败，非代码问题**)
- **Test 5 (Read rows)**: 验证多行数据读取
- **Test 6 (Transaction)**: 验证事务处理
- **Test 7 (Cleanup)**: 清理测试表

**注意**: Test 4 失败通常是由于 PostgreSQL 复制同步环境问题，而非代码问题。如果 Test 1-3 和 Test 5-6 通过，说明代码功能正常。


## Configuration
Configuration is in `maxscale.cnf` format. The `server/core/config.cc` and `server/core/config2.cc` handle parsing with support for:
- Service, listener, server, monitor, filter, and router definitions
- Runtime configuration updates
- Environment variable substitution

## Key Files

- `CMakeLists.txt` - Main build configuration
- `server/core/` - Core proxy logic (gateway, service, session, dcb, routingworker)
- `include/maxscale/` - Public headers
- `server/modules/` - All plugin modules

## License
新生成的代码不要带上License信息

## Coding Style

See `Development/coding-style-and-guidelines.md` for the complete coding style and guidelines. Use `uncrustify -c uncrustify.cfg` to format code.

## Important
在没有询问同意之前不要git commit以及git pushs
