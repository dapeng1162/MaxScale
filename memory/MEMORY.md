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

**修改检查清单**:
- [ ] 代码修改完成
- [ ] 编译通过 (`make -j8 -C .build pgreadwritesplit`)
- [ ] 模块复制到测试目录
- [ ] MaxScale 启动成功
- [ ] **集成测试通过 (`pg_rwsplit_basic`)** ⚠️ 必须
  - Test 1-3, 5-6 通过（核心功能）
  - Test 4 可忽略（复制同步环境问题）
