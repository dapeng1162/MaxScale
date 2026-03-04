# MaxScale Memory

本项目文档记录开发过程中的重要实现细节和决策。

## 项目记录

### pp_pg_query 表名和函数名提取
- **记录文件**: [pg_query_implementation.md](./pg_query_implementation.md)
- **状态**: ✅ 已完成 (Phase 1 + Phase 2)
- **主要内容**: 为 PostgreSQL 解析器插件添加了表名和函数名提取能力
- **实现日期**: 2026-02-28

### pgreadwritesplit 测试计划
- **记录文件**: [pg_rwsplit_test_plans.md](./pg_rwsplit_test_plans.md)
- **状态**: 📝 计划中
- **主要内容**: PostgreSQL 读写分离路由器的测试计划
  - Integration Tests (env_config.json 方式)
  - Protocol Tests (Extended Query Protocol P/B/E/S)
  - Load Tests (并发、故障转移、连接池)
  - Failover Tests (主从切换、拓扑变更)
- **创建日期**: 2026-03-02

## 开发规范

### pgreadwritesplit 修改流程
**重要**: 后续所有对 `pgreadwritesplit` 模块的修改，都必须运行集成测试 `pg_rwsplit_basic` 进行验证。

**完整测试流程** (详见 CLAUDE.md):
```bash
# 方式1: 全量编译安装（推荐，确保所有依赖更新）
make -j8 -C .build
make install -C .build

# 方式2: 如果全量编译失败，仅编译 pgreadwritesplit 及其依赖
make -j8 -C .build pgreadwritesplit postgresprotocol maxscale-common
# 手动复制更新的模块（根据需要调整）
cp /workspaces/maxscale/.build/server/modules/routing/pgreadwritesplit/libpgreadwritesplit.so.1.0.0 /workspaces/run/mxs/lib/
ln -sf libpgreadwritesplit.so.1.0.0 /workspaces/run/mxs/lib/libpgreadwritesplit.so

# 启动 MaxScale
pkill maxscale 2>/dev/null
cd /workspaces/run/mxs && ./bin/maxscale -f conf/pg.conf --nodaemon > /tmp/maxscale.log 2>&1 &
sleep 3

# 运行集成测试
cd /workspaces/maxscale/.build && ctest -R pg_rwsplit_basic -V
```

**单元测试 (必做)**:
每次修改 `server/modules/routing/pgreadwritesplit` 下的代码后，都必须运行单元测试:
```bash
# 编译并运行单元测试
cd /workspaces/maxscale/.build
make -j8 test_pgrwsplit_rules test_pgqueryclassifier test_pgtrxtracker test_backend_selection test_tokenparser
ctest -R "pgreadwritesplit_rules|pgqueryclassifier|pgtrxtracker|backend_selection|tokenparser" -V
```

可用以下命令运行全部相关单元测试:
```bash
ctest -R pg -V  # 运行所有 pg 相关的测试（包括单元测试和集成测试）
```

单元测试列表:
- `pgreadwritesplit_rules` - 路由规则测试 ([test_pgrwsplit_rules.cc](../server/modules/routing/pgreadwritesplit/test/test_pgrwsplit_rules.cc))
- `pgqueryclassifier` - 查询分类器测试 ([test_pgqueryclassifier.cc](../server/modules/routing/pgreadwritesplit/test/test_pgqueryclassifier.cc))
- `pgtrxtracker` - 事务追踪器测试 ([test_pgtrxtracker.cc](../server/modules/routing/pgreadwritesplit/test/test_pgtrxtracker.cc))
- `backend_selection` - 后端选择测试 ([test_backend_selection.cc](../server/modules/routing/pgreadwritesplit/test/test_backend_selection.cc))
- `tokenparser` - Token 解析器测试 ([test_tokenparser.cc](../server/modules/routing/pgreadwritesplit/test/test_tokenparser.cc))

**集成测试 (必做)**:
```bash
# 方式1: 全量编译安装（推荐，确保所有依赖更新）
make -j8 -C .build
make install -C .build

# 方式2: 如果全量编译失败，仅编译 pgreadwritesplit 及其依赖
make -j8 -C .build pgreadwritesplit postgresprotocol maxscale-common
# 手动复制更新的模块（根据需要调整）
cp /workspaces/maxscale/.build/server/modules/routing/pgreadwritesplit/libpgreadwritesplit.so.1.0.0 /workspaces/run/mxs/lib/
ln -sf libpgreadwritesplit.so.1.0.0 /workspaces/run/mxs/lib/libpgreadwritesplit.so

# 启动 MaxScale
pkill maxscale 2>/dev/null
cd /workspaces/run/mxs && ./bin/maxscale -f conf/pg.conf --nodaemon > /tmp/maxscale.log 2>&1 &
sleep 3

# 运行集成测试
cd /workspaces/maxscale/.build && ctest -R pg_rwsplit_basic -V
```

**修改检查清单**:
- [ ] 代码修改完成
- [ ] **单元测试通过** (`ctest -R pg`) ⚠️ 必须
  - pgreadwritesplit_rules
  - pgqueryclassifier
  - pgtrxtracker
  - backend_selection
  - tokenparser
- [ ] 编译通过 (`make -j8 -C .build pgreadwritesplit`)
- [ ] 模块复制到测试目录
- [ ] MaxScale 启动成功
- [ ] **集成测试通过 (`pg_rwsplit_basic`)** ⚠️ 必须
  - Test 1-3, 5-6 通过（核心功能）
  - Test 4 可忽略（复制同步环境问题）
