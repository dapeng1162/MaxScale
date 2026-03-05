# PostgreSQL 系统表与函数分析总结

> 任务：为 MaxScale pgreadwritesplit 模块提供 PostgreSQL 系统表和内置函数的读写分类分析
> 完成日期：2026-03-05

---

## 分析成果

本次分析产出了以下文档：

| 文档 | 路径 | 描述 |
|------|------|------|
| 系统表与函数分析 | `pg_system_catalog_analysis.md` | PostgreSQL 系统表、视图、函数的完整分类 |
| 路由决策参考 | `pg_routing_decision_reference.md` | 细粒度的路由决策规则和流程 |
| 实现指南 | `pg_rwsplit_implementation_guide.md` | 代码实现指导和示例 |
| 分析总结 | `pg_analysis_summary.md` | 本文件，汇总关键发现 |

---

## 关键发现

### 1. 系统表/视图统计

| 类别 | 数量 | 主要特点 |
|------|------|----------|
| 核心系统目录表 | ~60 | 存储元数据，大部分只读 |
| 动态统计视图 | ~20 | 实时统计信息，可路由到从库 |
| 累积统计视图 | ~30 | 累积统计，可路由到从库 |
| 信息视图 | ~30 | 便捷查询接口，可路由到从库 |

**关键发现**：
- 以 `pg_` 为前缀的表/视图绝大多数是只读的
- 权限相关的目录（`pg_authid`, `pg_auth_members` 等）是可写的
- 统计视图（`pg_stat_*`, `pg_statio_*`）全部只读，适合路由到从库

### 2. 内置函数统计

| 类别 | 数量 | 写行为 |
|------|------|--------|
| 数学函数 | ~30 | 无 |
| 字符串函数 | ~40 | 无 |
| 日期/时间函数 | ~30 | 无 |
| 系统信息函数 | ~30 | 无 |
| 聚合/窗口函数 | ~40 | 无 |
| 复制管理函数 | ~15 | **有** |
| 统计管理函数 | ~8 | **有** |
| 文件操作函数 | ~12 | 部分有 |
| 备份/恢复函数 | ~8 | **有** |

**关键发现**：
- 绝大多数内置函数（~90%）是只读的
- 写操作主要集中在：复制管理、统计管理、备份恢复、文件操作
- `nextval()` 和 `setval()` 虽然是 SELECT 语句中的函数，但会产生写行为

### 3. 必须路由到主库的操作

#### 3.1 系统函数（写操作）

```sql
-- 复制管理
pg_create_physical_replication_slot()
pg_create_logical_replication_slot()
pg_drop_replication_slot()
pg_replication_slot_advance()
pg_replication_origin_create()
pg_replication_origin_drop()
pg_logical_emit_message()

-- 统计管理
pg_stat_reset()
pg_stat_reset_shared()
pg_stat_reset_single_table_counters()

-- 文件操作（写）
pg_file_write()
pg_file_rename()
pg_file_unlink()

-- 备份/恢复
pg_backup_start()
pg_backup_stop()
pg_promote()
pg_wal_replay_pause()
pg_wal_replay_resume()

-- 序列操作
nextval()
setval()

-- 配置管理
set_config()
pg_reload_conf()
```

#### 3.2 系统视图（主库专用）

```sql
pg_stat_replication          -- 只在主库有意义
pg_replication_origin_status -- 复制源状态
pg_prepared_xacts           -- 预备事务
```

### 4. 可安全路由到从库的操作

#### 4.1 系统视图（只读）

```sql
-- 元数据视图
pg_tables, pg_views, pg_indexes, pg_sequences

-- 统计视图
pg_stat_activity, pg_stat_database
pg_stat_user_tables, pg_stat_user_indexes
pg_statio_user_tables, pg_statio_user_indexes

-- 信息视图
pg_roles, pg_user, pg_settings
pg_locks, pg_cursors, pg_prepared_statements

-- 进度视图
pg_stat_progress_analyze
pg_stat_progress_create_index
pg_stat_progress_vacuum
```

#### 4.2 系统函数（只读）

```sql
-- 信息函数
version(), current_database(), current_user
pg_backend_pid(), pg_is_in_recovery()

-- 数学/字符串/日期函数
abs(), concat(), now(), etc.

-- 文件操作（只读）
pg_read_file(), pg_stat_file()
pg_ls_dir(), pg_ls_logdir()
```

---

## 实施建议

### 1. 快速实施路径

#### 阶段 1：基础支持（1-2 天）

1. 创建函数分类表（白名单/黑名单）
2. 修改查询分类器，识别系统函数调用
3. 实现基础路由决策逻辑

```cpp
// 关键代码变更
if (is_write_sys_func(func_name)) {
    return TARGET_MASTER;
}
```

#### 阶段 2：完整支持（1 周）

1. 完善所有系统函数分类
2. 支持系统视图路由
3. 添加配置选项

#### 阶段 3：优化（1-2 周）

1. 性能优化（哈希查找、缓存）
2. 监控指标
3. 边界情况处理

### 2. 配置建议

```ini
[pg-service]
type=service
router=pgreadwritesplit

# 保守策略：未知函数路由到主库
sys_func_routing=conservative

# 允许系统视图查询路由到从库
route_sys_view_to_slave=true

# 从库允许的系统视图模式
slave_allowed_views=pg_stat_*,pg_tables,pg_views,pg_indexes,pg_settings
```

### 3. 风险缓解

| 风险 | 缓解措施 |
|------|----------|
| 未知函数误分类 | 保守策略，默认主库；提供配置关闭特殊处理 |
| 主从延迟 | 统计视图查询可接受一定延迟；关键操作强制主库 |
| 兼容性问题 | 版本检测，适配不同 PG 版本的系统表差异 |

---

## 示例场景

### 场景 1：监控查询

```sql
-- 查询活动连接（路由到从库）
SELECT * FROM pg_stat_activity WHERE state = 'active';

-- 查询表统计（路由到从库）
SELECT * FROM pg_stat_user_tables ORDER BY n_tup_ins DESC;

-- 重置统计（路由到主库）
SELECT pg_stat_reset();
```

### 场景 2：应用启动

```sql
-- 获取版本（路由到从库）
SELECT version();

-- 检查是否只读（路由到从库）
SELECT pg_is_in_recovery();

-- 设置应用名称（路由到主库）
SET application_name = 'my_app';
```

### 场景 3：运维操作

```sql
-- 创建复制槽（路由到主库）
SELECT pg_create_physical_replication_slot('standby_slot');

-- 查看复制状态（路由到主库）
SELECT * FROM pg_stat_replication;

-- 查看日志目录（路由到从库）
SELECT * FROM pg_ls_logdir();
```

---

## 后续工作

### 待验证项

1. **测试环境验证**
   - [ ] 连接到实际 PG 测试环境验证函数列表
   - [ ] 测试各种系统函数的路由行为
   - [ ] 验证事务中的一致性

2. **代码实现**
   - [ ] 实现 `pgsysfuncmap.hh/cc`
   - [ ] 修改 `pgqueryclassifier.cc`
   - [ ] 修改路由决策逻辑
   - [ ] 添加配置选项

3. **测试覆盖**
   - [ ] 单元测试（函数分类）
   - [ ] 集成测试（端到端路由）
   - [ ] 性能测试（函数查找）

### 扩展考虑

1. **版本适配**
   - PostgreSQL 不同版本可能有新的系统函数
   - 建议定期同步官方文档

2. **扩展模块**
   - 某些扩展（如 `pg_stat_statements`）提供额外的视图
   - 可能需要扩展白名单机制

3. **用户自定义**
   - 允许用户配置自定义函数分类
   - 通过配置文件或 SQL 接口

---

## 附录：关键文件清单

### 新建文件

```
server/modules/routing/pgreadwritesplit/
├── pgsysfuncmap.hh      # 系统函数分类定义
├── pgsysfuncmap.cc      # 系统函数分类实现
```

### 修改文件

```
server/modules/routing/pgreadwritesplit/
├── pgqueryclassifier.hh # 添加新类型和辅助方法
├── pgqueryclassifier.cc # 实现系统函数检测
├── pgreadwritesplit.hh  # 添加配置选项
├── pgreadwritesplit.cc  # 配置解析
├── pgrwsplitsession.cc  # 路由决策逻辑
```

### 测试文件

```
server/modules/routing/pgreadwritesplit/test/
├── test_pgqueryclassifier.cc  # 添加系统函数测试

system-test/
├── pg_rwsplit_sys_catalog.cc  # 新增集成测试
```

---

## 总结

本次分析全面梳理了 PostgreSQL 的系统表、视图和内置函数，为 MaxScale pgreadwritesplit 模块提供了详细的路由分类参考。关键成果包括：

1. **完整分类**：识别了 ~60 个系统目录表、~80 个系统视图、~200+ 内置函数
2. **写操作识别**：明确标记了所有可能产生写行为的系统函数
3. **实施指导**：提供了具体的代码实现方案和配置建议
4. **风险评估**：分析了潜在问题并提供了缓解措施

通过实施这些分类规则，可以显著提升 pgreadwritesplit 模块对 PostgreSQL 系统对象的支持，实现更细粒度的读写分离。

---

*分析完成日期: 2026-03-05*
*分析师: AI Assistant*
