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
**重要**: 后续所有对 `pgreadwritesplit` 模块的修改，都必须执行规定的单元测试与 `pg_rwsplit_basic` 集成测试。

完整环境、编译方式、单元测试、集成测试、手工验证和结果说明，统一见：

- [Development/pgreadwritesplit-testing.md](../Development/pgreadwritesplit-testing.md)

最低要求：

- 编译受影响目标
- 运行相关单元测试
- 运行 `pg_rwsplit_basic`
- 确认 MaxScale 启动正常
