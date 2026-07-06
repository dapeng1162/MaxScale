# PostgreSQL 读写分离路由决策参考

> 为 MaxScale pgreadwritesplit 提供细粒度的路由决策规则
> 基于 PostgreSQL 17.9 实际系统目录查询结果

---

## 1. 路由决策流程图

```
                    ┌─────────────────────┐
                    │   SQL Query Input   │
                    └──────────┬──────────┘
                               │
                               ▼
                    ┌─────────────────────┐
                    │  Transaction Check  │
                    │  (BEGIN/COMMIT/...) │
                    └──────────┬──────────┘
                               │
              ┌────────────────┴────────────────┐
              │ In Transaction?                   │
              └────────────────┬────────────────┘
                               │
              ┌────────────────┴────────────────┐
              ▼                                 ▼
        ┌─────────────┐                 ┌─────────────┐
        │    YES      │                 │     NO      │
        └──────┬──────┘                 └──────┬──────┘
               │                               │
               ▼                               ▼
        ┌─────────────┐                 ┌─────────────────────┐
        │ Route to    │                 │  Parse SQL Type     │
        │ same node   │                 │  (SELECT/INSERT/...)│
        │ as BEGIN    │                 └──────────┬──────────┘
        └─────────────┘                            │
                                                   ▼
                                        ┌─────────────────────┐
                                        │  Check Command Type │
                                        └──────────┬──────────┘
                                                   │
                          ┌────────────────────────┼────────────────────────┐
                          ▼                        ▼                        ▼
                   ┌─────────────┐          ┌─────────────┐          ┌─────────────┐
                   │   SELECT    │          │  INSERT/    │          │    DDL      │
                   │             │          │ UPDATE/     │          │ (CREATE/    │
                   │             │          │ DELETE      │          │ ALTER/...)  │
                   └──────┬──────┘          └──────┬──────┘          └──────┬──────┘
                          │                        │                        │
                          ▼                        ▼                        ▼
                   ┌─────────────┐          ┌─────────────┐          ┌─────────────┐
                   │ Check for   │          │ Route to    │          │ Route to    │
                   │ write funcs │          │ Master      │          │ Master      │
                   └──────┬──────┘          └─────────────┘          └─────────────┘
                          │
              ┌─────────────────────────────┐
              ▼                             ▼
       ┌─────────────┐               ┌─────────────┐
       │ Has write   │               │  Read-only  │
       │ functions?  │               │             │
       └──────┬──────┘               └──────┬──────┘
              │                             │
       ┌──────┴──────┐               ┌──────┴──────┐
       ▼             ▼               ▼             ▼
  ┌─────────┐   ┌─────────┐    ┌─────────┐   ┌─────────┐
  │   YES   │   │   NO    │    │ Route   │   │ Route   │
  └────┬────┘   └────┬────┘    │ to      │   │ to      │
       │             │         │ Slave   │   │ Slave   │
       ▼             ▼         └─────────┘   └─────────┘
  ┌─────────┐   ┌─────────┐
  │ Route   │   │ Route   │
  │ to      │   │ to      │
  │ Master  │   │ Slave   │
  └─────────┘   └─────────┘
```

---

## 2. 写操作函数黑名单

以下函数调用必须路由到主库：

### 2.1 复制管理函数

```sql
-- 复制槽管理
pg_create_physical_replication_slot(slot_name name [, immediately_reserve boolean, temporary boolean])
pg_create_logical_replication_slot(slot_name name, plugin name [, temporary boolean, twophase boolean, failover boolean])
pg_drop_replication_slot(slot_name name)
pg_copy_physical_replication_slot(src_slot_name name, dst_slot_name name [, temporary boolean])
pg_copy_logical_replication_slot(src_slot_name name, dst_slot_name name [, temporary boolean])
pg_copy_logical_replication_slot(src_slot_name name, dst_slot_name name [, temporary boolean, plugin name])

-- 复制源管理
pg_replication_origin_create(node_name text)
pg_replication_origin_drop(node_name text)
pg_replication_origin_advance(node_name text, lsn pg_lsn)

-- 逻辑解码消息
pg_logical_emit_message(transactional boolean, prefix text, content text)

-- 咨询锁（会话级）
pg_advisory_lock(key bigint)
pg_advisory_lock(key1 int, key2 int)
pg_advisory_lock_shared(key bigint)
pg_advisory_lock_shared(key1 int, key2 int)
pg_advisory_unlock(key bigint)
pg_advisory_unlock(key1 int, key2 int)
pg_advisory_unlock_shared(key bigint)
pg_advisory_unlock_shared(key1 int, key2 int)
pg_advisory_unlock_all()
pg_advisory_xact_lock(key bigint)
pg_advisory_xact_lock(key1 int, key2 int)
pg_advisory_xact_lock_shared(key bigint)
pg_advisory_xact_lock_shared(key1 int, key2 int)
```

### 2.2 统计管理函数

```sql
pg_stat_reset()
pg_stat_reset_shared(target text)
pg_stat_reset_single_table_counters(oid)
pg_stat_reset_single_function_counters(oid)
pg_stat_reset_replication_slot(slot_name text)
pg_stat_reset_slru(text)
```

### 2.3 配置管理函数

```sql
set_config(setting_name text, new_value text, is_local boolean)
pg_reload_conf()
pg_rotate_logfile()
pg_log_backend_memory_contexts(pid integer)
```

### 2.4 备份/恢复函数

```sql
pg_backup_start(label text [, fast boolean])
pg_backup_stop([wait_for_archive boolean])
pg_create_restore_point(name text)
pg_promote(wait boolean [, wait_seconds integer])
pg_wal_replay_pause()
pg_wal_replay_resume()
```

### 2.5 序列操作函数

```sql
nextval(regclass)
setval(regclass, bigint [, boolean])
currval(regclass)  -- 虽然只读，但需要会话状态
lastval()          -- 虽然只读，但需要会话状态
```

### 2.6 会话状态修改函数

```sql
setseed(double precision)  -- 修改随机数种子状态
```

### 2.7 后端管理函数

```sql
pg_cancel_backend(pid int)  -- 取消后端进程
```

### 2.8 事务控制语句

```sql
BEGIN / START TRANSACTION
COMMIT / END
ROLLBACK / ABORT
SAVEPOINT name
RELEASE SAVEPOINT name
ROLLBACK TO SAVEPOINT name
PREPARE TRANSACTION name
COMMIT PREPARED name
ROLLBACK PREPARED name
```

---

## 3. 只读函数白名单

以下函数可以安全地路由到从库：

### 3.1 数学函数（全部）

```
abs, cbrt, ceil, ceiling, degrees, div, erf, erfc, exp, factorial,
floor, gcd, lcm, lgamma, ln, log, log10, min_scale, mod, pi, power,
radians, round, scale, sign, sqrt, trim_scale, trunc, width_bucket,
random
```

### 3.2 字符串函数（全部）

```
ascii, btrim, casefold, chr, concat, concat_ws, format, initcap,
left, length, lower, lpad, ltrim, md5, parse_ident, pg_client_encoding,
position, quote_ident, quote_literal, quote_nullable, regexp_count,
regexp_instr, regexp_like, regexp_match, regexp_matches, regexp_replace,
regexp_split_to_array, regexp_split_to_table, regexp_substr, repeat,
replace, reverse, right, rpad, rtrim, split_part, starts_with, string_to_array,
string_to_table, strpos, substr, substring, to_ascii, to_bin, to_hex,
to_oct, translate, unistr, upper
```

### 3.3 日期/时间函数（全部）

```
age, clock_timestamp, current_date, current_time, current_timestamp,
extract, isfinite, justify_days, justify_hours, justify_interval, localtime,
localtimestamp, make_date, make_interval, make_time, make_timestamp,
make_timestamptz, now, statement_timestamp, timeofday, transaction_timestamp,
to_timestamp, date_part, date_trunc, date_bin
```

### 3.4 系统信息函数（全部）

```
current_catalog, current_database, current_query, current_role,
current_schema, current_schemas, current_user, inet_client_addr,
inet_client_port, inet_server_addr, inet_server_port, pg_backend_pid,
pg_blocking_pids, pg_conf_load_time, pg_current_logfile, pg_current_snapshot,
pg_current_xact_id, pg_current_xact_id_if_assigned, pg_is_in_recovery,
pg_is_other_temp_schema, pg_is_wal_replay_paused, pg_jit_available,
pg_last_committed_xact, pg_last_wal_receive_lsn, pg_last_wal_replay_lsn,
pg_last_xact_replay_timestamp, pg_listening_channels, pg_my_temp_schema,
pg_postmaster_start_time, pg_trigger_depth, session_user, user, version,
pg_current_wal_flush_lsn, pg_current_wal_insert_lsn, pg_current_wal_lsn
```

**特别说明**：`pg_is_in_recovery()` 函数返回 't' 表示当前是从库，返回 'f' 表示是主库。这在读写分离中特别有用。

### 3.5 文件操作函数（只读）

```
pg_read_file(filename text [, offset bigint, length bigint [, missing_ok boolean]])
pg_read_binary_file(filename text [, offset bigint, length bigint [, missing_ok boolean]])
pg_stat_file(filename text [, missing_ok boolean])
pg_ls_dir(dirname text [, missing_ok boolean, include_dot_dirs boolean])
pg_ls_logdir()  -- 需要 pg_monitor 角色
pg_ls_waldir()  -- 需要 pg_monitor 角色
pg_ls_archive_statusdir()  -- 需要 pg_monitor 角色
pg_ls_tmpdir()  -- 需要 pg_monitor 角色
pg_ls_logicalmapdir()  -- 需要 pg_monitor 角色
pg_ls_logicalsnapdir()  -- 需要 pg_monitor 角色
pg_ls_replslotdir()  -- 需要 pg_monitor 角色
```

### 3.6 延迟函数（阻塞但不写）

```
pg_sleep(seconds double precision)
pg_sleep_for(interval)
pg_sleep_until(timestamp with time zone)
```

**注意**：虽然这些函数不产生写行为，但会长时间阻塞连接，可能影响性能。

---

## 4. 系统视图路由规则

### 4.1 可路由到从库的视图 (70+)

```sql
-- 元数据视图
pg_tables, pg_views, pg_matviews, pg_indexes, pg_sequences,
pg_rules, pg_triggers, pg_publication_tables, pg_publication_namespace,
pg_subscription_rel

-- 统计视图（除特别标注外）
pg_stat_activity, pg_stat_database, pg_stat_database_conflicts,
pg_stat_user_tables, pg_stat_user_indexes, pg_stat_user_functions,
pg_statio_user_tables, pg_statio_user_indexes, pg_statio_user_sequences,
pg_stat_all_tables, pg_stat_all_indexes,
pg_statio_all_tables, pg_statio_all_indexes, pg_statio_all_sequences,
pg_stat_sys_tables, pg_stat_sys_indexes, pg_statio_sys_tables,
pg_statio_sys_indexes, pg_statio_sys_sequences,
pg_stat_xact_all_tables, pg_stat_xact_sys_tables, pg_stat_xact_user_tables,
pg_stat_xact_user_functions,
pg_stat_archiver, pg_stat_bgwriter, pg_stat_checkpointer,
pg_stat_io, pg_stat_slru, pg_stat_wal, pg_stat_wal_receiver,
pg_stat_replication_slots

-- 信息视图
pg_roles, pg_group, pg_user, pg_policies, pg_stats, pg_stats_ext,
pg_stats_ext_exprs, pg_available_extensions, pg_available_extension_versions,
pg_prepared_statements, pg_cursors, pg_locks, pg_seclabels, pg_settings,
pg_timezone_abbrevs, pg_timezone_names, pg_shmem_allocations,
pg_backend_memory_contexts, pg_file_settings, pg_hba_file_rules,
pg_ident_file_mappings, pg_config

-- 进度视图
pg_stat_progress_analyze, pg_stat_progress_create_index,
pg_stat_progress_vacuum, pg_stat_progress_cluster,
pg_stat_progress_basebackup, pg_stat_progress_copy

-- 恢复视图
pg_stat_recovery_prefetch

-- 等待事件
pg_wait_events
```

### 4.2 需要路由到主库的视图/函数

```sql
-- 复制相关（主库特有）
pg_stat_replication  -- 只在主库有意义，显示连接到主库的从库信息
pg_replication_origin_status  -- 复制源状态

-- 预备事务（需要在主库执行）
pg_prepared_xacts

-- 密码信息（安全考虑）
pg_shadow  -- 包含加密后的密码

-- 订阅统计（逻辑复制相关）
pg_stat_subscription  -- 显示订阅状态
pg_stat_subscription_stats  -- 订阅统计汇总
```

---

## 5. 复杂查询分析

### 5.1 包含函数调用的 SELECT

```sql
-- 示例 1：纯只读函数
SELECT version(), current_database(), now();
-- 路由：从库 ✓

-- 示例 2：检测是否为从库（常用在测试中）
SELECT pg_is_in_recovery();
-- 路由：从库 ✓ (返回 't' 表示从库)

-- 示例 3：包含写操作函数
SELECT pg_stat_reset();
-- 路由：主库 ✓

-- 示例 4：混合查询
SELECT 
    version(),
    current_database(),
    (SELECT count(*) FROM pg_stat_activity);
-- 路由：从库 ✓（所有组件都是只读）

-- 示例 5：INSERT ... SELECT 混合
INSERT INTO log_table SELECT * FROM pg_stat_activity;
-- 路由：主库 ✓（包含 INSERT）

-- 示例 6：SELECT ... nextval()
SELECT nextval('my_seq');
-- 路由：主库 ✓（nextval 有副作用）

-- 示例 7：SELECT set_config()
SELECT set_config('search_path', 'public', false);
-- 路由：主库 ✓（修改会话状态）

-- 示例 8：使用咨询锁
SELECT pg_advisory_lock(123);
-- 路由：主库 ✓（获取锁）
```

### 5.2 CTE (Common Table Expressions)

```sql
-- 示例 1：只读 CTE
WITH stats AS (
    SELECT * FROM pg_stat_activity
)
SELECT * FROM stats;
-- 路由：从库 ✓

-- 示例 2：写入 CTE
WITH new_val AS (
    SELECT nextval('my_seq') as id
)
INSERT INTO my_table SELECT id FROM new_val;
-- 路由：主库 ✓（包含写入）

-- 示例 3：递归 CTE（只读）
WITH RECURSIVE t AS (
    SELECT 1 as n
    UNION ALL
    SELECT n + 1 FROM t WHERE n < 5
)
SELECT * FROM t;
-- 路由：从库 ✓
```

### 5.3 子查询

```sql
-- 示例 1：相关子查询
SELECT * FROM pg_class c
WHERE EXISTS (
    SELECT 1 FROM pg_attribute a 
    WHERE a.attrelid = c.oid
);
-- 路由：从库 ✓

-- 示例 2：包含写操作的子查询
SELECT * FROM pg_class
WHERE oid IN (SELECT pg_create_physical_replication_slot('test_slot'));
-- 路由：主库 ✓（包含写操作函数）

-- 示例 3：标量子查询
SELECT 
    datname,
    (SELECT count(*) FROM pg_stat_activity WHERE datid = d.oid) as conn_count
FROM pg_database d;
-- 路由：从库 ✓
```

### 5.4 窗口函数和聚合

```sql
-- 示例 1：窗口函数
SELECT 
    datname,
    numbackends,
    rank() OVER (ORDER BY numbackends DESC) as rank
FROM pg_stat_database;
-- 路由：从库 ✓

-- 示例 2：聚合函数
SELECT 
    schemaname,
    count(*) as table_count
FROM pg_tables
GROUP BY schemaname;
-- 路由：从库 ✓

-- 示例 3：混合窗口函数和系统函数
SELECT 
    pid,
    query,
    row_number() OVER (ORDER BY query_start) as row_num,
    pg_backend_pid() as current_pid  -- 系统函数
FROM pg_stat_activity;
-- 路由：从库 ✓
```

---

## 6. 事务边界处理

### 6.1 显式事务

```sql
BEGIN;
SELECT * FROM pg_stat_activity;  -- 必须路由到 BEGIN 的节点
SELECT * FROM pg_tables;          -- 同上
COMMIT;
```

### 6.2 隐式事务

```sql
-- 单条语句隐式事务
SELECT * FROM pg_stat_activity;  -- 可以路由到从库

-- 多条语句（分号分隔）
SELECT * FROM pg_stat_activity; SELECT * FROM pg_tables;  -- 在隐式事务中执行
```

### 6.3 只读事务优化

```sql
-- 明确标记只读事务
BEGIN READ ONLY;
SELECT * FROM pg_stat_activity;  -- 可以安全路由到从库
SELECT * FROM pg_tables;          -- 同上
COMMIT;

-- 读写事务
BEGIN READ WRITE;
SELECT pg_stat_reset();  -- 必须在主库
COMMIT;
```

---

## 7. 实现建议

### 7.1 解析器增强

1. **函数白名单/黑名单机制**
   - 维护只读函数列表
   - 维护写操作函数列表
   - 未知函数保守处理（路由到主库）

2. **CTE/子查询递归分析**
   - 递归检查所有子查询
   - 发现写操作即标记整个查询

3. **事务状态追踪**
   - 维护会话级事务状态
   - 事务中保持路由一致性

### 7.2 配置选项

```ini
[pg-service]
type=service
router=pgreadwritesplit

# 系统函数路由策略
sys_func_routing=conservative  # conservative|aggressive

# 保守模式：未知函数路由到主库
# 激进模式：未知函数路由到从库

# 允许从库路由的系统视图
slave_allowed_views=pg_stat_*,pg_tables,pg_views,pg_indexes

# 必须主库路由的系统函数
master_required_funcs=nextval,setval,pg_stat_reset,pg_create_*_slot,pg_advisory_*
```

### 7.3 监控指标

```
- pg_route_to_master_count (路由到主库的查询数)
- pg_route_to_slave_count (路由到从库的查询数)
- pg_sys_func_unknown_count (未知系统函数调用数)
- pg_sys_view_slave_hit_count (从库系统视图命中数)
```

---

## 8. 测试用例

### 8.1 基础测试

```sql
-- 测试 1：纯元数据查询
SELECT * FROM pg_tables WHERE schemaname = 'public';
-- 期望：路由到从库

-- 测试 2：统计视图查询
SELECT * FROM pg_stat_activity WHERE state = 'active';
-- 期望：路由到从库

-- 测试 3：系统管理函数
SELECT pg_create_physical_replication_slot('test_slot');
-- 期望：路由到主库

-- 测试 4：统计重置
SELECT pg_stat_reset();
-- 期望：路由到主库

-- 测试 5：检测从库
SELECT pg_is_in_recovery();
-- 期望：从库返回 't'，主库返回 'f'

-- 测试 6：咨询锁
SELECT pg_advisory_lock(12345);
-- 期望：路由到主库
```

### 8.2 边界测试

```sql
-- 测试 7：事务中的元数据查询
BEGIN;
SELECT * FROM pg_tables;
COMMIT;
-- 期望：全部路由到同一节点

-- 测试 8：混合函数调用
SELECT version(), pg_backend_pid();
-- 期望：路由到从库

-- 测试 9：包含写操作函数
SELECT version(), pg_backend_pid(), pg_stat_reset();
-- 期望：路由到主库（包含写操作）

-- 测试 10：CTE 中的写操作
WITH t AS (SELECT pg_stat_reset()) SELECT 1;
-- 期望：路由到主库

-- 测试 11：子查询中的写操作
SELECT * FROM pg_tables WHERE 1 IN (SELECT pg_stat_reset()::int);
-- 期望：路由到主库

-- 测试 12：延迟函数
SELECT pg_sleep(1);
-- 期望：路由到从库（但会阻塞1秒）
```

---

## 9. 实际环境验证

### 9.1 检查当前 PostgreSQL 版本

```sql
SELECT version();
-- PostgreSQL 17.9 on aarch64-unknown-linux-gnu
```

### 9.2 检查当前节点是否是从库

```sql
SELECT pg_is_in_recovery();
-- 从库返回: t
-- 主库返回: f
```

### 9.3 查看可用的系统视图

```sql
SELECT schemaname, viewname 
FROM pg_views 
WHERE schemaname = 'pg_catalog' 
ORDER BY viewname;
-- 共 78 个系统视图
```

### 9.4 查看系统函数数量

```sql
SELECT COUNT(*) FROM pg_proc WHERE pronamespace = 'pg_catalog'::regnamespace;
-- 共 3319+ 个系统函数
```

---

## 10. 总结

| 类别 | 路由建议 | 说明 |
|------|----------|------|
| SELECT + 纯只读函数 | 从库 | `version()`, `now()`, `pg_is_in_recovery()` 等 |
| SELECT + 系统视图 | 大部分从库 | `pg_stat_*`, `pg_tables`, `pg_views` 等 |
| SELECT + 写操作函数 | 主库 | `nextval()`, `pg_stat_reset()`, `pg_advisory_*` 等 |
| INSERT/UPDATE/DELETE | 主库 | 所有 DML 操作 |
| DDL (CREATE/ALTER/DROP) | 主库 | 所有结构变更 |
| 事务中的查询 | 主库 | 保持会话一致性 |
| 未知函数 | 保守策略：主库 | 避免数据不一致 |

---

*文档版本: 2.0*
*更新日期: 2026-03-05*
*基于 PostgreSQL 17.9 实际系统目录*
*测试环境: 127.0.0.1:5433 (从库)*
