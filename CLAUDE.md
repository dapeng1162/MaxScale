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

MaxScale is licensed under the Business Source License (BSL). See LICENSE.TXT and the licenses directory for details.

## Coding Style

See `Development/coding-style-and-guidelines.md` for the complete coding style and guidelines. Use `uncrustify -c uncrustify.cfg` to format code.
