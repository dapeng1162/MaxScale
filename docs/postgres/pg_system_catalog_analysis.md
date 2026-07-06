# PostgreSQL 系统表与函数分析文档

> 分析目的：为 MaxScale pgreadwritesplit 模块提供 PostgreSQL 系统表和内置函数的读写分类参考
> 分析日期：2026-03-05
> 基于 PostgreSQL 17.9 实际系统目录查询结果

---

## 目录

1. [系统表/视图概览](#1-系统表视图概览)
2. [系统表分类](#2-系统表分类)
3. [统计视图分类](#3-统计视图分类)
4. [内置函数分类](#4-内置函数分类)
5. [读写分离建议](#5-读写分离建议)

---

## 1. 系统表/视图概览

PostgreSQL 使用系统目录（System Catalog）存储元数据信息。这些表和视图分为两大类：

- **系统目录表 (System Catalogs)**：以 `pg_` 前缀命名，存储核心元数据
- **系统视图 (System Views)**：以 `pg_` 前缀命名，提供便捷的查询接口

### 1.1 核心系统目录表 (64个)

| 表名 | 用途 | 只读/可写 |
|------|------|----------|
| `pg_aggregate` | 聚合函数定义 | 只读 |
| `pg_am` | 访问方法（索引类型） | 只读 |
| `pg_amop` | 访问方法操作符 | 只读 |
| `pg_amproc` | 访问方法支持过程 | 只读 |
| `pg_attrdef` | 列默认值 | 只读 |
| `pg_attribute` | 表列信息 | 只读 |
| `pg_auth_members` | 角色成员关系 | **可写** |
| `pg_authid` | 认证标识符（角色） | **可写** |
| `pg_cast` | 类型转换 | 只读 |
| `pg_class` | 表、索引、序列等关系 | 只读 |
| `pg_collation` | 排序规则 | 只读 |
| `pg_constraint` | 约束定义 | 只读 |
| `pg_conversion` | 编码转换 | 只读 |
| `pg_database` | 数据库信息 | **可写** |
| `pg_db_role_setting` | 每数据库/角色设置 | **可写** |
| `pg_default_acl` | 默认访问权限 | **可写** |
| `pg_depend` | 对象依赖关系 | 只读 |
| `pg_description` | 对象描述/注释 | **可写** |
| `pg_enum` | 枚举类型标签 | **可写** |
| `pg_event_trigger` | 事件触发器 | **可写** |
| `pg_extension` | 扩展 | **可写** |
| `pg_foreign_data_wrapper` | 外部数据包装器 | **可写** |
| `pg_foreign_server` | 外部服务器 | **可写** |
| `pg_foreign_table` | 外部表 | **可写** |
| `pg_index` | 索引信息 | 只读 |
| `pg_inherits` | 表继承关系 | 只读 |
| `pg_init_privs` | 对象初始权限 | 只读 |
| `pg_language` | 过程语言 | **可写** |
| `pg_largeobject` | 大对象数据 | **可写** |
| `pg_largeobject_metadata` | 大对象元数据 | **可写** |
| `pg_namespace` | 模式（schema） | **可写** |
| `pg_opclass` | 操作符类 | 只读 |
| `pg_operator` | 操作符 | 只读 |
| `pg_opfamily` | 操作符族 | 只读 |
| `pg_parameter_acl` | 参数访问权限 | **可写** |
| `pg_partitioned_table` | 分区表信息 | 只读 |
| `pg_policy` | 行级安全策略 | **可写** |
| `pg_proc` | 函数和过程 | **可写** |
| `pg_publication` | 逻辑发布 | **可写** |
| `pg_publication_namespace` | 发布命名空间映射 | **可写** |
| `pg_publication_rel` | 发布表映射 | **可写** |
| `pg_range` | 范围类型 | 只读 |
| `pg_replication_origin` | 复制源 | **可写** |
| `pg_rewrite` | 查询重写规则 | 只读 |
| `pg_seclabel` | 安全标签 | **可写** |
| `pg_sequence` | 序列信息 | **可写** |
| `pg_shdepend` | 共享依赖 | **可写** |
| `pg_shdescription` | 共享描述 | **可写** |
| `pg_shseclabel` | 共享安全标签 | **可写** |
| `pg_statistic` | 优化器统计信息 | **可写** |
| `pg_statistic_ext` | 扩展统计信息 | **可写** |
| `pg_statistic_ext_data` | 扩展统计数据 | **可写** |
| `pg_subscription` | 逻辑订阅 | **可写** |
| `pg_subscription_rel` | 订阅表映射 | **可写** |
| `pg_tablespace` | 表空间 | **可写** |
| `pg_transform` | 类型转换 | 只读 |
| `pg_trigger` | 触发器 | **可写** |
| `pg_ts_config` | 文本搜索配置 | **可写** |
| `pg_ts_config_map` | 文本搜索配置映射 | **可写** |
| `pg_ts_dict` | 文本搜索字典 | **可写** |
| `pg_ts_parser` | 文本搜索解析器 | **可写** |
| `pg_ts_template` | 文本搜索模板 | **可写** |
| `pg_type` | 数据类型 | **可写** |
| `pg_user_mapping` | 用户映射 | **可写** |

---

## 2. 系统视图 (78个)

### 2.1 信息视图

| 视图名 | 描述 | 路由建议 |
|--------|------|----------|
| `pg_available_extensions` | 可用扩展 | 从库 |
| `pg_available_extension_versions` | 可用扩展版本 | 从库 |
| `pg_config` | 编译配置 | 从库 |
| `pg_cursors` | 打开的游标 | 从库 |
| `pg_file_settings` | 配置文件设置 | 从库 |
| `pg_group` | 组信息 | 从库 |
| `pg_hba_file_rules` | HBA文件规则 | 从库 |
| `pg_ident_file_mappings` | IDENT文件映射 | 从库 |
| `pg_indexes` | 索引信息 | 从库 |
| `pg_locks` | 锁信息 | 从库 |
| `pg_matviews` | 物化视图信息 | 从库 |
| `pg_policies` | 行级安全策略信息 | 从库 |
| `pg_prepared_statements` | 预备语句 | 从库 |
| `pg_prepared_xacts` | 预备事务 | 主库 |
| `pg_publication_tables` | 发布表信息 | 从库 |
| `pg_replication_origin_status` | 复制源状态 | 主库 |
| `pg_replication_slots` | 复制槽信息 | 主库 |
| `pg_roles` | 角色信息 | 从库 |
| `pg_rules` | 规则信息 | 从库 |
| `pg_seclabels` | 安全标签 | 从库 |
| `pg_sequences` | 序列信息 | 从库 |
| `pg_settings` | 运行时参数 | 从库 |
| `pg_shadow` | 用户密码（受限） | 主库 |
| `pg_shmem_allocations` | 共享内存分配 | 从库 |
| `pg_tables` | 表信息 | 从库 |
| `pg_timezone_abbrevs` | 时区缩写 | 从库 |
| `pg_timezone_names` | 时区名称 | 从库 |
| `pg_user` | 用户信息 | 从库 |
| `pg_user_mappings` | 用户映射信息 | 从库 |
| `pg_views` | 视图信息 | 从库 |
| `pg_wait_events` | 等待事件 | 从库 |
| `pg_backend_memory_contexts` | 后端内存上下文 | 从库 |

### 2.2 动态统计视图 (pg_stat_*)

| 视图名 | 描述 | 路由建议 |
|--------|------|----------|
| `pg_stat_activity` | 当前活动进程 | 从库 |
| `pg_stat_all_indexes` | 所有索引统计 | 从库 |
| `pg_stat_all_tables` | 所有表统计 | 从库 |
| `pg_stat_archiver` | WAL归档统计 | 从库 |
| `pg_stat_bgwriter` | 后台写入统计 | 从库 |
| `pg_stat_checkpointer` | 检查点统计 | 从库 |
| `pg_stat_database` | 数据库统计 | 从库 |
| `pg_stat_database_conflicts` | 冲突统计 | 从库 |
| `pg_stat_gssapi` | GSSAPI认证信息 | 从库 |
| `pg_stat_io` | I/O统计 | 从库 |
| `pg_stat_replication` | 复制统计 | 主库 |
| `pg_stat_replication_slots` | 复制槽统计 | 从库 |
| `pg_stat_slru` | SLRU统计 | 从库 |
| `pg_stat_ssl` | SSL连接信息 | 从库 |
| `pg_stat_subscription` | 订阅统计 | 主库 |
| `pg_stat_subscription_stats` | 订阅统计汇总 | 主库 |
| `pg_stat_sys_indexes` | 系统索引统计 | 从库 |
| `pg_stat_sys_tables` | 系统表统计 | 从库 |
| `pg_stat_user_functions` | 用户函数统计 | 从库 |
| `pg_stat_user_indexes` | 用户索引统计 | 从库 |
| `pg_stat_user_tables` | 用户表统计 | 从库 |
| `pg_stat_wal` | WAL统计 | 从库 |
| `pg_stat_wal_receiver` | WAL接收器统计 | 从库 |

### 2.3 事务级统计视图 (pg_stat_xact_*)

| 视图名 | 描述 | 路由建议 |
|--------|------|----------|
| `pg_stat_xact_all_tables` | 事务级所有表统计 | 从库 |
| `pg_stat_xact_sys_tables` | 事务级系统表统计 | 从库 |
| `pg_stat_xact_user_functions` | 事务级用户函数统计 | 从库 |
| `pg_stat_xact_user_tables` | 事务级用户表统计 | 从库 |

### 2.4 I/O统计视图 (pg_statio_*)

| 视图名 | 描述 | 路由建议 |
|--------|------|----------|
| `pg_statio_all_indexes` | 所有索引I/O统计 | 从库 |
| `pg_statio_all_sequences` | 所有序列I/O统计 | 从库 |
| `pg_statio_all_tables` | 所有表I/O统计 | 从库 |
| `pg_statio_sys_indexes` | 系统索引I/O统计 | 从库 |
| `pg_statio_sys_sequences` | 系统序列I/O统计 | 从库 |
| `pg_statio_sys_tables` | 系统表I/O统计 | 从库 |
| `pg_statio_user_indexes` | 用户索引I/O统计 | 从库 |
| `pg_statio_user_sequences` | 用户序列I/O统计 | 从库 |
| `pg_statio_user_tables` | 用户表I/O统计 | 从库 |

### 2.5 扩展统计视图

| 视图名 | 描述 | 路由建议 |
|--------|------|----------|
| `pg_stats` | 列统计信息 | 从库 |
| `pg_stats_ext` | 扩展统计信息 | 从库 |
| `pg_stats_ext_exprs` | 表达式统计信息 | 从库 |

### 2.6 进度监控视图

| 视图名 | 描述 | 路由建议 |
|--------|------|----------|
| `pg_stat_progress_analyze` | ANALYZE进度 | 从库 |
| `pg_stat_progress_basebackup` | 基础备份进度 | 从库 |
| `pg_stat_progress_cluster` | CLUSTER进度 | 从库 |
| `pg_stat_progress_copy` | COPY进度 | 从库 |
| `pg_stat_progress_create_index` | 创建索引进度 | 从库 |
| `pg_stat_progress_vacuum` | VACUUM进度 | 从库 |

### 2.7 恢复相关视图

| 视图名 | 描述 | 路由建议 |
|--------|------|----------|
| `pg_stat_recovery_prefetch` | 恢复预取统计 | 从库 |

---

## 3. 系统表分类

### 3.1 元数据查询类（只读）

这些表主要用于查询数据库对象结构信息：

```sql
-- 表/索引/序列信息
SELECT * FROM pg_class WHERE relname = 'mytable';

-- 列信息
SELECT * FROM pg_attribute WHERE attrelid = 'mytable'::regclass;

-- 索引信息
SELECT * FROM pg_index WHERE indrelid = 'mytable'::regclass;

-- 约束信息
SELECT * FROM pg_constraint WHERE conrelid = 'mytable'::regclass;

-- 函数/过程信息
SELECT * FROM pg_proc WHERE proname = 'myfunc';

-- 类型信息
SELECT * FROM pg_type WHERE typname = 'mytype';

-- 命名空间/模式信息
SELECT * FROM pg_namespace WHERE nspname = 'public';

-- 数据库信息
SELECT * FROM pg_database WHERE datname = 'postgres';
```

**路由建议**：此类查询可路由到 **从库**

### 3.2 权限管理类（可写）

涉及权限修改的操作：

```sql
-- 修改角色
CREATE ROLE / ALTER ROLE / DROP ROLE

-- 修改权限
GRANT / REVOKE

-- 修改行级安全策略
CREATE POLICY / ALTER POLICY / DROP POLICY
```

**路由建议**：此类操作必须路由到 **主库**

### 3.3 数据库对象管理类（可写）

涉及数据库对象修改的操作：

```sql
-- 数据库管理
CREATE DATABASE / ALTER DATABASE / DROP DATABASE

-- 模式管理
CREATE SCHEMA / ALTER SCHEMA / DROP SCHEMA

-- 表空间管理
CREATE TABLESPACE / ALTER TABLESPACE / DROP TABLESPACE

-- 扩展管理
CREATE EXTENSION / ALTER EXTENSION / DROP EXTENSION

-- 触发器管理
CREATE TRIGGER / ALTER TRIGGER / DROP TRIGGER

-- 事件触发器
CREATE EVENT TRIGGER / ALTER EVENT TRIGGER / DROP EVENT TRIGGER

-- 订阅/发布（逻辑复制）
CREATE PUBLICATION / ALTER PUBLICATION / DROP PUBLICATION
CREATE SUBSCRIPTION / ALTER SUBSCRIPTION / DROP SUBSCRIPTION
```

**路由建议**：此类操作必须路由到 **主库**

---

## 4. 内置函数分类

PostgreSQL 17.9 中 `pg_catalog` 命名空间包含 3319+ 个函数。

### 4.1 数学函数（只读）

| 函数 | 描述 | 是否会产生写行为 |
|------|------|-----------------|
| `abs()` | 绝对值 | 否 |
| `cbrt()` | 立方根 | 否 |
| `ceil()` / `ceiling()` | 向上取整 | 否 |
| `degrees()` | 弧度转角度 | 否 |
| `div()` | 整数除法 | 否 |
| `exp()` | 指数 | 否 |
| `factorial()` | 阶乘 | 否 |
| `floor()` | 向下取整 | 否 |
| `gcd()` | 最大公约数 | 否 |
| `lcm()` | 最小公倍数 | 否 |
| `ln()` | 自然对数 | 否 |
| `log()` | 对数 | 否 |
| `mod()` | 取模 | 否 |
| `pi()` | 圆周率 | 否 |
| `power()` | 幂运算 | 否 |
| `radians()` | 角度转弧度 | 否 |
| `round()` | 四舍五入 | 否 |
| `sign()` | 符号函数 | 否 |
| `sqrt()` | 平方根 | 否 |
| `trunc()` | 截断 | 否 |
| `width_bucket()` | 直方图分桶 | 否 |
| `random()` | 随机数 | 否 |
| `setseed()` | 设置随机种子 | **是**（会话状态） |

### 4.2 字符串函数（只读）

| 函数 | 描述 | 是否会产生写行为 |
|------|------|-----------------|
| `ascii()` | ASCII码 | 否 |
| `chr()` | 字符 | 否 |
| `concat()` / `concat_ws()` | 连接字符串 | 否 |
| `format()` | 格式化 | 否 |
| `initcap()` | 首字母大写 | 否 |
| `left()` / `right()` | 截取左右 | 否 |
| `length()` | 长度 | 否 |
| `lower()` / `upper()` | 大小写转换 | 否 |
| `lpad()` / `rpad()` | 填充 | 否 |
| `ltrim()` / `rtrim()` / `trim()` | 修剪 | 否 |
| `md5()` | MD5哈希 | 否 |
| `position()` | 位置 | 否 |
| `quote_ident()` | 标识符引用 | 否 |
| `quote_literal()` | 字面量引用 | 否 |
| `regexp_*` | 正则表达式函数 | 否 |
| `replace()` | 替换 | 否 |
| `reverse()` | 反转 | 否 |
| `split_part()` | 分割 | 否 |
| `strpos()` | 子串位置 | 否 |
| `substr()` / `substring()` | 子串 | 否 |
| `to_hex()` / `to_bin()` / `to_oct()` | 进制转换 | 否 |
| `translate()` | 字符映射 | 否 |

### 4.3 日期/时间函数（只读）

| 函数 | 描述 | 是否会产生写行为 |
|------|------|-----------------|
| `age()` | 计算年龄 | 否 |
| `clock_timestamp()` | 当前时间戳（变化） | 否 |
| `current_date` / `current_time` / `current_timestamp` | 当前日期时间 | 否 |
| `date_part()` / `extract()` | 提取字段 | 否 |
| `date_trunc()` | 截断日期 | 否 |
| `date_bin()` | 日期分箱 | 否 |
| `isfinite()` | 是否有限 | 否 |
| `justify_days()` / `justify_hours()` / `justify_interval()` | 调整间隔 | 否 |
| `make_date()` / `make_time()` / `make_timestamp()` / `make_timestamptz()` | 构造日期时间 | 否 |
| `now()` | 当前时间 | 否 |
| `statement_timestamp()` | 语句开始时间 | 否 |
| `timeofday()` | 时间文本 | 否 |
| `transaction_timestamp()` | 事务开始时间 | 否 |
| `to_timestamp()` | 转时间戳 | 否 |

### 4.4 系统管理函数（可能产生写行为）

#### 4.4.1 复制管理函数（写操作）

| 函数 | 描述 | 是否会产生写行为 |
|------|------|-----------------|
| `pg_create_physical_replication_slot()` | 创建物理复制槽 | **是** |
| `pg_create_logical_replication_slot()` | 创建逻辑复制槽 | **是** |
| `pg_drop_replication_slot()` | 删除复制槽 | **是** |
| `pg_copy_physical_replication_slot()` | 复制物理复制槽 | **是** |
| `pg_copy_logical_replication_slot()` | 复制逻辑复制槽 | **是** |
| `pg_copy_logical_replication_slot()` | 复制逻辑复制槽（带插件） | **是** |
| `pg_advisory_lock()` | 获取咨询锁 | **是** |
| `pg_advisory_lock_shared()` | 获取共享咨询锁 | **是** |
| `pg_advisory_unlock()` | 释放咨询锁 | **是** |
| `pg_advisory_unlock_all()` | 释放所有咨询锁 | **是** |
| `pg_advisory_unlock_shared()` | 释放共享咨询锁 | **是** |
| `pg_advisory_xact_lock()` | 获取事务级咨询锁 | **是** |
| `pg_advisory_xact_lock_shared()` | 获取事务级共享咨询锁 | **是** |

#### 4.4.2 会话/配置管理（写操作）

| 函数 | 描述 | 是否会产生写行为 |
|------|------|-----------------|
| `set_config()` | 设置配置参数 | **是**（会话状态） |
| `pg_logical_emit_message()` | 发送逻辑解码消息 | **是** |
| `pg_rotate_logfile()` | 轮转日志文件 | **是** |
| `pg_reload_conf()` | 重载配置 | **是** |
| `pg_log_backend_memory_contexts()` | 记录后端内存上下文 | **是** |

#### 4.4.3 统计信息函数（写操作）

| 函数 | 描述 | 是否会产生写行为 |
|------|------|-----------------|
| `pg_stat_reset()` | 重置统计 | **是** |
| `pg_stat_reset_shared()` | 重置共享统计 | **是** |
| `pg_stat_reset_single_table_counters()` | 重置表统计 | **是** |
| `pg_stat_reset_single_function_counters()` | 重置函数统计 | **是** |
| `pg_stat_reset_replication_slot()` | 重置复制槽统计 | **是** |
| `pg_stat_reset_slru()` | 重置SLRU统计 | **是** |

#### 4.4.4 文件操作函数

| 函数 | 描述 | 是否会产生写行为 |
|------|------|-----------------|
| `pg_ls_dir()` | 列出目录 | 否 |
| `pg_ls_logdir()` | 列出日志目录 | 否 |
| `pg_ls_waldir()` | 列出WAL目录 | 否 |
| `pg_ls_archive_statusdir()` | 列出归档状态目录 | 否 |
| `pg_ls_tmpdir()` | 列出临时目录 | 否 |
| `pg_ls_logicalmapdir()` | 列出逻辑映射目录 | 否 |
| `pg_ls_logicalsnapdir()` | 列出逻辑快照目录 | 否 |
| `pg_ls_replslotdir()` | 列出复制槽目录 | 否 |

#### 4.4.5 备份/恢复函数（写操作）

| 函数 | 描述 | 是否会产生写行为 |
|------|------|-----------------|
| `pg_backup_start()` | 开始备份 | **是** |
| `pg_backup_stop()` | 停止备份 | **是** |
| `pg_create_restore_point()` | 创建恢复点 | **是** |
| `pg_promote()` | 提升从库为主库 | **是** |
| `pg_wal_replay_pause()` | 暂停WAL回放 | **是** |
| `pg_wal_replay_resume()` | 恢复WAL回放 | **是** |

#### 4.4.6 事务控制函数

| 函数 | 描述 | 是否会产生写行为 |
|------|------|-----------------|
| `pg_current_xact_id()` | 获取当前事务ID | 否 |
| `pg_current_xact_id_if_assigned()` | 获取当前事务ID（如已分配） | 否 |
| `pg_current_snapshot()` | 获取当前快照 | 否 |

#### 4.4.7 WAL/LSN 相关函数（只读）

| 函数 | 描述 | 是否会产生写行为 |
|------|------|-----------------|
| `pg_current_wal_flush_lsn()` | 当前WAL刷新LSN | 否 |
| `pg_current_wal_insert_lsn()` | 当前WAL插入LSN | 否 |
| `pg_current_wal_lsn()` | 当前WAL LSN | 否 |
| `pg_last_wal_receive_lsn()` | 最后接收WAL位置 | 否 |
| `pg_last_wal_replay_lsn()` | 最后回放WAL位置 | 否 |
| `pg_last_xact_replay_timestamp()` | 最后事务回放时间 | 否 |

### 4.5 系统信息函数（只读）

| 函数 | 描述 | 是否会产生写行为 |
|------|------|-----------------|
| `current_catalog` | 当前数据库名 | 否 |
| `current_database()` | 当前数据库 | 否 |
| `current_query()` | 当前查询文本 | 否 |
| `current_schema()` / `current_schemas()` | 当前模式 | 否 |
| `current_user` / `session_user` / `user` | 当前用户 | 否 |
| `inet_client_addr()` / `inet_client_port()` | 客户端地址端口 | 否 |
| `inet_server_addr()` / `inet_server_port()` | 服务器地址端口 | 否 |
| `pg_backend_pid()` | 后端进程ID | 否 |
| `pg_conf_load_time()` | 配置加载时间 | 否 |
| `pg_is_in_recovery()` | 是否在恢复中 | 否 |
| `pg_is_wal_replay_paused()` | WAL回放是否暂停 | 否 |
| `pg_listening_channels()` | 监听通道 | 否 |
| `pg_my_temp_schema()` | 临时模式OID | 否 |
| `version()` | 版本信息 | 否 |
| `pg_blocking_pids()` | 阻塞进程ID列表 | 否 |
| `pg_cancel_backend()` | 取消后端进程 | **是** |

### 4.6 几何/网络/JSON/XML/数组/范围函数（只读）

这些类型的函数通常只读，不会产生写行为：

- 几何函数：`point()`, `box()`, `circle()`, 等
- 网络地址函数：`abbrev()`, `broadcast()`, `host()`, 等
- JSON函数：`to_json()`, `json_build_array()`, `json_extract_path()`, 等
- JSONB函数：`to_jsonb()`, `jsonb_set()`, `jsonb_insert()`, 等
- XML函数：`xmlcomment()`, `xmlconcat()`, `xmlelement()`, 等
- 数组函数：`array_append()`, `array_cat()`, `array_position()`, 等
- 范围函数：`lower()`, `upper()`, `isempty()`, 等

**注意**：虽然 `jsonb_set()` 和 `jsonb_insert()` 返回修改后的 JSONB 值，但它们本身不修改数据库，只是返回新值。

### 4.7 聚合函数（只读）

所有聚合函数都是只读的：

| 类别 | 函数示例 |
|------|---------|
| 通用聚合 | `array_agg()`, `string_agg()`, `json_agg()`, `jsonb_agg()` |
| 统计聚合 | `avg()`, `count()`, `max()`, `min()`, `sum()` |
| 高级统计 | `corr()`, `covar_pop()`, `covar_samp()`, `regr_*()`, `stddev_*()`, `variance_*()` |
| 有序集聚合 | `mode()`, `percentile_cont()`, `percentile_disc()` |
| 假设集聚合 | `rank()`, `dense_rank()`, `percent_rank()`, `cume_dist()` |

### 4.8 窗口函数（只读）

所有窗口函数都是只读的：

| 函数 | 描述 |
|------|------|
| `row_number()` | 行号 |
| `rank()` / `dense_rank()` | 排名 |
| `percent_rank()` / `cume_dist()` | 百分比排名 |
| `ntile()` | 分桶 |
| `lag()` / `lead()` | 前后行 |
| `first_value()` / `last_value()` / `nth_value()` | 第N个值 |

### 4.9 延迟执行函数（副作用）

| 函数 | 描述 | 是否会产生写行为 |
|------|------|-----------------|
| `pg_sleep()` | 睡眠指定秒数 | 否（但会阻塞） |
| `pg_sleep_for()` | 睡眠指定间隔 | 否（但会阻塞） |
| `pg_sleep_until()` | 睡眠到指定时间 | 否（但会阻塞） |

**路由建议**：虽然不会产生写行为，但会长时间阻塞连接，建议谨慎使用。

---

## 5. 关键系统视图结构

### 5.1 pg_stat_activity - 活动进程视图

```sql
-- 关键列
 datid            | oid                      -- 数据库OID
 datname          | name                     -- 数据库名
 pid              | integer                  -- 进程ID
 leader_pid       | integer                  -- 并行组leader PID
 usesysid         | oid                      -- 用户OID
 usename          | name                     -- 用户名
 application_name | text                     -- 应用名
 client_addr      | inet                     -- 客户端地址
 client_hostname  | text                     -- 客户端主机名
 client_port      | integer                  -- 客户端端口
 backend_start    | timestamp with time zone -- 后端启动时间
 xact_start       | timestamp with time zone -- 事务开始时间
 query_start      | timestamp with time zone -- 查询开始时间
 state_change     | timestamp with time zone -- 状态改变时间
 wait_event_type  | text                     -- 等待事件类型
 wait_event       | text                     -- 等待事件
 state            | text                     -- 后端状态
 backend_xid      | xid                      -- 后端事务ID
 backend_xmin     | xid                      -- 后端xmin
 query_id         | bigint                   -- 查询ID
 query            | text                     -- 查询文本
 backend_type     | text                     -- 后端类型
```

### 5.2 pg_stat_replication - 复制统计视图

```sql
-- 关键列（仅主库有数据）
 pid              | integer                  -- WAL发送进程ID
 usesysid         | oid                      -- 用户OID
 usename          | name                     -- 用户名
 application_name | text                     -- 应用名
 client_addr      | inet                     -- 客户端地址
 client_hostname  | text                     -- 客户端主机名
 client_port      | integer                  -- 客户端端口
 backend_start    | timestamp with time zone -- 后端启动时间
 backend_xmin     | xid                      -- xmin
 state            | text                     -- 复制状态
 sent_lsn         | pg_lsn                   -- 发送的LSN
 write_lsn        | pg_lsn                   -- 写入的LSN
 flush_lsn        | pg_lsn                   -- 刷新的LSN
 replay_lsn       | pg_lsn                   -- 回放的LSN
 write_lag        | interval                 -- 写入延迟
 flush_lag        | interval                 -- 刷新延迟
 replay_lag       | interval                 -- 回放延迟
 sync_priority    | integer                  -- 同步优先级
 sync_state       | text                     -- 同步状态
 reply_time       | timestamp with time zone -- 最后回复时间
```

### 5.3 pg_replication_slots - 复制槽视图

```sql
-- 关键列
 slot_name           | name                     -- 槽名
 plugin              | name                     -- 输出插件
 slot_type           | text                     -- 槽类型
 datoid              | oid                      -- 数据库OID
 database            | name                     -- 数据库名
 temporary           | boolean                  -- 是否临时
 active              | boolean                  -- 是否活跃
 active_pid          | integer                  -- 活跃进程ID
 xmin                | xid                      -- xmin
 catalog_xmin        | xid                      -- 目录xmin
 restart_lsn         | pg_lsn                   -- 重启LSN
 confirmed_flush_lsn | pg_lsn                   -- 确认的刷新LSN
 wal_status          | text                     -- WAL状态
 safe_wal_size       | bigint                   -- 安全的WAL大小
 two_phase           | boolean                  -- 是否支持两阶段提交
 inactive_since      | timestamp with time zone -- 不活跃起始时间
 conflicting         | boolean                  -- 是否冲突
 invalidation_reason | text                     -- 失效原因
 failover            | boolean                  -- 是否故障转移
 synced              | boolean                  -- 是否同步
```

### 5.4 pg_settings - 参数设置视图

```sql
-- 关键列
 name            | text    -- 参数名
 setting         | text    -- 当前值
 unit            | text    -- 单位
 category        | text    -- 分类
 short_desc      | text    -- 简短描述
 extra_desc      | text    -- 额外描述
 context         | text    -- 设置上下文
 vartype         | text    -- 变量类型
 source          | text    -- 值来源
 min_val         | text    -- 最小值
 max_val         | text    -- 最大值
 enumvals        | text[]  -- 枚举值
 boot_val        | text    -- 启动值
 reset_val       | text    -- 重置值
 sourcefile      | text    -- 源文件
 sourceline      | integer -- 源文件行号
 pending_restart | boolean -- 是否等待重启生效
```

### 5.5 pg_stat_database - 数据库统计视图

```sql
-- 关键列
 datid                    | oid                      -- 数据库OID
 datname                  | name                     -- 数据库名
 numbackends              | integer                  -- 后端连接数
 xact_commit              | bigint                   -- 提交事务数
 xact_rollback            | bigint                   -- 回滚事务数
 blks_read                | bigint                   -- 读取块数
 blks_hit                 | bigint                   -- 命中块数
 tup_returned             | bigint                   -- 返回元组数
 tup_fetched              | bigint                   -- 获取元组数
 tup_inserted             | bigint                   -- 插入元组数
 tup_updated              | bigint                   -- 更新元组数
 tup_deleted              | bigint                   -- 删除元组数
 conflicts                | bigint                   -- 冲突数
 temp_files               | bigint                   -- 临时文件数
 temp_bytes               | bigint                   -- 临时文件字节数
 deadlocks                | bigint                   -- 死锁数
 checksum_failures        | bigint                   -- 校验失败数
 checksum_last_failure    | timestamp with time zone -- 最后校验失败时间
 blk_read_time            | double precision         -- 块读取时间
 blk_write_time           | double precision         -- 块写入时间
 session_time             | double precision         -- 会话时间
 active_time              | double precision         -- 活跃时间
 idle_in_transaction_time | double precision         -- 事务中空闲时间
 sessions                 | bigint                   -- 会话数
 sessions_abandoned       | bigint                   -- 放弃会话数
 sessions_fatal           | bigint                   -- 致命错误会话数
 sessions_killed          | bigint                   -- 被终止会话数
 stats_reset              | timestamp with time zone -- 统计重置时间
```

---

## 6. 读写分离建议

### 6.1 查询分类规则

对于 PostgreSQL 系统表和函数的读写分离，建议遵循以下规则：

| 类别 | 路由目标 | 判断依据 |
|------|----------|----------|
| 纯元数据查询 | 从库 | 查询 `pg_class`, `pg_attribute`, `pg_index` 等只读目录 |
| 统计视图查询 | 从库 | 查询 `pg_stat_*`, `pg_statio_*` 等统计视图 |
| 系统信息函数 | 从库 | 调用 `version()`, `current_user`, `pg_backend_pid()` 等 |
| 数学/字符串/日期函数 | 从库 | 调用 `abs()`, `concat()`, `now()` 等 |
| 聚合/窗口函数 | 从库 | 调用 `count()`, `sum()`, `row_number()` 等 |
| DDL 操作 | 主库 | `CREATE`, `ALTER`, `DROP` 等 |
| DML 操作 | 主库 | `INSERT`, `UPDATE`, `DELETE` 等 |
| 系统管理函数 | 主库 | 调用 `pg_create_replication_slot()`, `set_config()` 等 |
| 统计重置函数 | 主库 | 调用 `pg_stat_reset()` 等 |
| 文件写操作 | 主库 | 调用 `pg_file_write()` 等 |
| 备份/恢复函数 | 主库 | 调用 `pg_backup_start()`, `pg_promote()` 等 |

### 6.2 特殊注意事项

#### 6.2.1 事务上下文中的系统表查询

```sql
BEGIN;
-- 在事务中，即使是只读查询也应该保持路由一致性
SELECT * FROM pg_class;  -- 应该跟随事务路由到主库
COMMIT;
```

#### 6.2.2 临时表相关查询

```sql
-- 临时表的元数据查询应该在创建该临时表的节点执行
CREATE TEMP TABLE temp_tbl (id int);
SELECT * FROM pg_class WHERE relname = 'temp_tbl';  -- 必须在主库
```

#### 6.2.3 序列相关操作

```sql
-- 序列查询通常只读
SELECT * FROM pg_sequences;

-- 但 nextval() 等函数会产生写行为
SELECT nextval('my_seq');  -- 必须在主库
```

### 6.3 函数调用分析示例

```sql
-- 以下查询可以路由到从库
SELECT version();
SELECT current_database();
SELECT * FROM pg_stat_activity;
SELECT * FROM pg_tables;
SELECT abs(-10);
SELECT concat('a', 'b');
SELECT now();
SELECT pg_is_in_recovery();  -- 检查是否从库

-- 以下查询必须路由到主库
SELECT pg_create_physical_replication_slot('slot1');
SELECT set_config('my.param', 'value', false);
SELECT pg_stat_reset();
SELECT nextval('my_seq');
SELECT pg_sleep(10);  -- 虽然只读，但会长时间阻塞
```

---

## 7. 总结

### 7.1 系统表/视图分类汇总

| 类别 | 数量 | 路由建议 |
|------|------|----------|
| 核心系统目录表 | 64 | 大部分只读，权限相关可写 |
| 系统视图 | 78 | 大部分从库，复制相关主库 |
| 统计视图 | 40+ | 从库 |
| 进度视图 | 6 | 从库 |

### 7.2 内置函数分类汇总

| 类别 | 是否会产生写行为 | 示例 |
|------|-----------------|------|
| 数学函数 | 否 | `abs()`, `sqrt()`, `random()` |
| 字符串函数 | 否 | `concat()`, `substr()`, `replace()` |
| 日期/时间函数 | 否 | `now()`, `age()`, `date_trunc()` |
| 系统信息函数 | 否 | `version()`, `current_user`, `pg_is_in_recovery()` |
| 几何/网络/JSON/XML函数 | 否 | `to_json()`, `jsonb_extract_path()` |
| 聚合/窗口函数 | 否 | `count()`, `sum()`, `row_number()` |
| 复制管理函数 | **是** | `pg_create_replication_slot()`, `pg_advisory_lock()` |
| 配置管理函数 | **是** | `set_config()` |
| 统计管理函数 | **是** | `pg_stat_reset()` |
| 文件操作函数 | 只读 | `pg_ls_dir()`, `pg_ls_logdir()` |
| 备份/恢复函数 | **是** | `pg_backup_start()`, `pg_promote()` |
| 延迟函数 | 否 | `pg_sleep()` (但会阻塞) |

### 7.3 实施建议

1. **保守策略**：对于无法确定是否安全的函数/查询，默认路由到主库
2. **白名单机制**：明确标记已确认安全的只读函数和视图
3. **黑名单机制**：明确标记必须路由到主库的写操作函数
4. **会话一致性**：在事务中保持路由一致性，不切换节点
5. **pg_is_in_recovery()**：该函数可用于检测当前节点是否是从库（返回 't'）

---

*文档版本: 2.0*
*分析日期: 2026-03-05*
*基于 PostgreSQL 17.9 实际系统目录*
*端口: 5433 (从库)*
