# pgreadwritesplit 系统表/函数路由实现指南

> 为 MaxScale pgreadwritesplit 模块提供实现系统表和函数路由分类的具体指导

---

## 1. 现有架构分析

### 1.1 当前查询分类流程

```
Client Query
    ↓
PgQueryClassifier::classify()
    ↓
pp_pg_query parser (C++ parser plugin)
    ↓
返回 Type Mask (READ/WRITE/BEGIN_TRX/etc.)
```

### 1.2 当前代码结构

```cpp
// pgqueryclassifier.hh
class PgQueryClassifier {
public:
    enum QueryType : uint32_t {
        TYPE_UNKNOWN       = mxs::sql::TYPE_UNKNOWN,
        TYPE_READ          = mxs::sql::TYPE_READ,
        TYPE_WRITE         = mxs::sql::TYPE_WRITE,
        TYPE_SESSION_WRITE = mxs::sql::TYPE_SESSION_WRITE,
        TYPE_BEGIN_TRX     = mxs::sql::TYPE_BEGIN_TRX,
        TYPE_COMMIT        = mxs::sql::TYPE_COMMIT,
        TYPE_ROLLBACK      = mxs::sql::TYPE_ROLLBACK,
        TYPE_CREATE_TMP_TABLE = mxs::sql::TYPE_CREATE_TMP_TABLE,
    };
    
    uint32_t classify(const GWBUF& buffer, mxs::Parser& parser) const;
};
```

---

## 2. 扩展需求

### 2.1 新增查询类型

```cpp
// pgqueryclassifier.hh
class PgQueryClassifier {
public:
    enum QueryType : uint32_t {
        // 现有类型...
        TYPE_UNKNOWN       = mxs::sql::TYPE_UNKNOWN,
        TYPE_READ          = mxs::sql::TYPE_READ,
        TYPE_WRITE         = mxs::sql::TYPE_WRITE,
        TYPE_SESSION_WRITE = mxs::sql::TYPE_SESSION_WRITE,
        TYPE_BEGIN_TRX     = mxs::sql::TYPE_BEGIN_TRX,
        TYPE_COMMIT        = mxs::sql::TYPE_COMMIT,
        TYPE_ROLLBACK      = mxs::sql::TYPE_ROLLBACK,
        TYPE_CREATE_TMP_TABLE = mxs::sql::TYPE_CREATE_TMP_TABLE,
        
        // 新增类型：系统函数调用
        TYPE_SYS_FUNC_READ    = 0x0100,  // 只读系统函数
        TYPE_SYS_FUNC_WRITE   = 0x0200,  // 写操作系统函数
        TYPE_SYS_VIEW_QUERY   = 0x0400,  // 系统视图查询
        TYPE_SYS_CATALOG_QUERY = 0x0800, // 系统目录查询
    };
};
```

### 2.2 函数分类表

```cpp
// pgsysfuncmap.hh - 新建文件
#pragma once

#include <string_view>
#include <unordered_set>

namespace pgrwsplit {

/**
 * PostgreSQL 系统函数分类
 */
class PgSysFuncClassifier {
public:
    enum class FuncType {
        UNKNOWN,    // 未知函数（保守处理，路由到主库）
        READ_ONLY,  // 只读函数（可路由到从库）
        WRITE,      // 写操作函数（必须路由到主库）
        SESSION,    // 会话修改函数（路由到主库）
    };
    
    /**
     * 获取函数类型
     */
    static FuncType get_func_type(std::string_view func_name);
    
    /**
     * 检查是否为写操作函数
     */
    static bool is_write_func(std::string_view func_name);
    
    /**
     * 检查是否为只读函数
     */
    static bool is_read_only_func(std::string_view func_name);
    
private:
    // 写操作函数黑名单
    static const std::unordered_set<std::string_view> WRITE_FUNCS;
    
    // 只读函数白名单
    static const std::unordered_set<std::string_view> READ_ONLY_FUNCS;
};

/**
 * PostgreSQL 系统视图分类
 */
class PgSysViewClassifier {
public:
    enum class ViewType {
        UNKNOWN,      // 未知视图
        READ_ONLY,    // 只读视图
        MASTER_ONLY,  // 仅在主库有效
    };
    
    static ViewType get_view_type(std::string_view view_name);
    static bool is_master_only(std::string_view view_name);
    
private:
    static const std::unordered_set<std::string_view> MASTER_ONLY_VIEWS;
};

} // namespace pgrwsplit
```

```cpp
// pgsysfuncmap.cc - 新建文件
#include "pgsysfuncmap.hh"

namespace pgrwsplit {

// 写操作函数黑名单
const std::unordered_set<std::string_view> PgSysFuncClassifier::WRITE_FUNCS = {
    // 复制管理
    "pg_create_physical_replication_slot",
    "pg_create_logical_replication_slot",
    "pg_drop_replication_slot",
    "pg_copy_physical_replication_slot",
    "pg_copy_logical_replication_slot",
    "pg_replication_slot_advance",
    "pg_replication_origin_create",
    "pg_replication_origin_drop",
    "pg_replication_origin_session_setup",
    "pg_replication_origin_session_reset",
    "pg_replication_origin_xact_setup",
    "pg_replication_origin_xact_reset",
    "pg_replication_origin_advance",
    "pg_logical_emit_message",
    "pg_sync_replication_slots",
    
    // 统计管理
    "pg_stat_reset",
    "pg_stat_reset_shared",
    "pg_stat_reset_single_table_counters",
    "pg_stat_reset_single_function_counters",
    "pg_stat_reset_replication_slot",
    "pg_stat_reset_slru",
    "pg_stat_reset_subscription_stats",
    
    // 文件操作（写）
    "pg_file_write",
    "pg_file_rename",
    "pg_file_unlink",
    
    // 备份/恢复
    "pg_backup_start",
    "pg_backup_stop",
    "pg_create_restore_point",
    "pg_promote",
    "pg_wal_replay_pause",
    "pg_wal_replay_resume",
    
    // 配置管理
    "set_config",  // 会话级配置修改
    "pg_reload_conf",
    "pg_rotate_logfile",
    
    // 序列操作
    "nextval",
    "setval",
    
    // 会话状态
    "setseed",
};

// 只读函数白名单（常见函数）
const std::unordered_set<std::string_view> PgSysFuncClassifier::READ_ONLY_FUNCS = {
    // 数学函数
    "abs", "cbrt", "ceil", "ceiling", "degrees", "div", "erf", "erfc",
    "exp", "factorial", "floor", "gcd", "lcm", "lgamma", "ln", "log",
    "log10", "min_scale", "mod", "pi", "power", "radians", "random",
    "round", "scale", "sign", "sqrt", "trim_scale", "trunc", "width_bucket",
    
    // 字符串函数
    "ascii", "btrim", "casefold", "chr", "concat", "concat_ws", "format",
    "initcap", "left", "length", "lower", "lpad", "ltrim", "md5",
    "parse_ident", "pg_client_encoding", "position", "quote_ident",
    "quote_literal", "quote_nullable", "regexp_count", "regexp_instr",
    "regexp_like", "regexp_match", "regexp_matches", "regexp_replace",
    "regexp_split_to_array", "regexp_split_to_table", "regexp_substr",
    "repeat", "replace", "reverse", "right", "rpad", "rtrim", "split_part",
    "starts_with", "string_to_array", "string_to_table", "strpos", "substr",
    "substring", "to_ascii", "to_bin", "to_hex", "to_oct", "translate",
    "unistr", "upper",
    
    // 日期/时间函数
    "age", "clock_timestamp", "current_date", "current_time",
    "current_timestamp", "date_add", "date_bin", "date_part", "date_subtract",
    "date_trunc", "extract", "isfinite", "justify_days", "justify_hours",
    "justify_interval", "localtime", "localtimestamp", "make_date",
    "make_interval", "make_time", "make_timestamp", "make_timestamptz",
    "now", "statement_timestamp", "timeofday", "transaction_timestamp",
    "to_timestamp",
    
    // 系统信息函数
    "current_catalog", "current_database", "current_query", "current_role",
    "current_schema", "current_schemas", "current_user", "inet_client_addr",
    "inet_client_port", "inet_server_addr", "inet_server_port", "pg_backend_pid",
    "pg_blocking_pids", "pg_conf_load_time", "pg_current_logfile",
    "pg_current_snapshot", "pg_current_xact_id", "pg_current_xact_id_if_assigned",
    "pg_is_in_recovery", "pg_is_other_temp_schema", "pg_is_wal_replay_paused",
    "pg_jit_available", "pg_last_committed_xact", "pg_last_wal_receive_lsn",
    "pg_last_wal_replay_lsn", "pg_last_xact_replay_timestamp",
    "pg_listening_channels", "pg_my_temp_schema", "pg_notification_queue_usage",
    "pg_postmaster_start_time", "pg_safe_snapshot_blocking_pids",
    "pg_trigger_depth", "session_user", "user", "version",
    
    // 文件操作（只读）
    "pg_read_file", "pg_read_binary_file", "pg_stat_file",
    "pg_ls_dir", "pg_ls_logdir", "pg_ls_waldir", "pg_ls_archive_statusdir",
    "pg_ls_tmpdir", "pg_ls_snapdir", "pg_ls_replslotdir",
    
    // 序列（只读）
    "currval", "lastval",
};

// 主库专用视图
const std::unordered_set<std::string_view> PgSysViewClassifier::MASTER_ONLY_VIEWS = {
    "pg_stat_replication",      // 只在主库有意义
    "pg_replication_origin_status",  // 复制源状态
    "pg_prepared_xacts",        // 预备事务
};

FuncType PgSysFuncClassifier::get_func_type(std::string_view func_name) {
    if (WRITE_FUNCS.count(func_name)) {
        return FuncType::WRITE;
    }
    if (READ_ONLY_FUNCS.count(func_name)) {
        return FuncType::READ_ONLY;
    }
    return FuncType::UNKNOWN;
}

bool PgSysFuncClassifier::is_write_func(std::string_view func_name) {
    return get_func_type(func_name) == FuncType::WRITE;
}

bool PgSysFuncClassifier::is_read_only_func(std::string_view func_name) {
    return get_func_type(func_name) == FuncType::READ_ONLY;
}

ViewType PgSysViewClassifier::get_view_type(std::string_view view_name) {
    if (MASTER_ONLY_VIEWS.count(view_name)) {
        return ViewType::MASTER_ONLY;
    }
    // 以 pg_ 开头的视图默认为只读
    if (view_name.starts_with("pg_")) {
        return ViewType::READ_ONLY;
    }
    return ViewType::UNKNOWN;
}

bool PgSysViewClassifier::is_master_only(std::string_view view_name) {
    return get_view_type(view_name) == ViewType::MASTER_ONLY;
}

} // namespace pgrwsplit
```

---

## 3. 查询分类器扩展

### 3.1 修改 pgqueryclassifier

```cpp
// pgqueryclassifier.hh
#pragma once

#include <maxscale/ccdefs.hh>
#include <maxscale/buffer.hh>
#include <maxscale/parser.hh>
#include <cstdint>
#include <string>
#include <map>
#include <set>
#include <vector>
#include <string_view>

namespace pgrwsplit
{

class PgQueryClassifier
{
public:
    enum QueryType : uint32_t
    {
        // 基础类型（来自 mxs::sql::Type）
        TYPE_UNKNOWN       = mxs::sql::TYPE_UNKNOWN,
        TYPE_READ          = mxs::sql::TYPE_READ,
        TYPE_WRITE         = mxs::sql::TYPE_WRITE,
        TYPE_SESSION_WRITE = mxs::sql::TYPE_SESSION_WRITE,
        TYPE_BEGIN_TRX     = mxs::sql::TYPE_BEGIN_TRX,
        TYPE_COMMIT        = mxs::sql::TYPE_COMMIT,
        TYPE_ROLLBACK      = mxs::sql::TYPE_ROLLBACK,
        TYPE_CREATE_TMP_TABLE = mxs::sql::TYPE_CREATE_TMP_TABLE,
        
        // 扩展类型：系统对象查询
        TYPE_SYS_FUNC_READ    = 0x0100,  // 调用只读系统函数
        TYPE_SYS_FUNC_WRITE   = 0x0200,  // 调用写操作系统函数
        TYPE_SYS_VIEW_READ    = 0x0400,  // 查询系统视图（只读）
        TYPE_SYS_CATALOG_READ = 0x0800,  // 查询系统目录（只读）
    };

    PgQueryClassifier() = default;
    ~PgQueryClassifier() = default;

    /**
     * Classify a query buffer using the parser
     */
    uint32_t classify(const GWBUF& buffer, mxs::Parser& parser) const;

    /**
     * 检查查询类型是否为读查询
     */
    static bool is_read_query(uint32_t type);

    /**
     * 检查查询类型是否为写查询
     */
    static bool is_write_query(uint32_t type);

    /**
     * 检查是否为事务命令
     */
    static bool is_transaction_command(uint32_t type);

    /**
     * 检查是否创建临时表
     */
    static bool creates_temporary_table(uint32_t type);

    /**
     * 检查是否调用系统函数
     */
    static bool uses_sys_func(uint32_t type);

    /**
     * 检查是否调用写操作系统函数
     */
    static bool uses_write_sys_func(uint32_t type);

    /**
     * 检查是否查询系统视图
     */
    static bool queries_sys_view(uint32_t type);

    /**
     * Get table names from query
     */
    mxs::Parser::TableNames get_table_names(const GWBUF& buffer, mxs::Parser& parser) const;

    /**
     * Get the operation code for a query
     */
    static mxs::sql::OpCode get_operation(const GWBUF& buffer, mxs::Parser& parser);

private:
    /**
     * 从解析结果中提取函数调用列表
     */
    std::vector<std::string_view> extract_function_calls(mxs::Parser& parser, const GWBUF& buffer) const;
    
    /**
     * 检查查询中引用的表是否为系统视图
     */
    bool queries_system_view(const mxs::Parser::TableNames& tables) const;
    
    /**
     * 检查查询中引用的表是否为系统目录
     */
    bool queries_system_catalog(const mxs::Parser::TableNames& tables) const;
};

const char* query_type_to_string(uint32_t type);
const char* target_to_string(uint8_t target);
uint32_t classify_sql(std::string_view sql);

} // namespace pgrwsplit
```

### 3.2 实现修改

```cpp
// pgqueryclassifier.cc
#include "pgreadwritesplit.hh"
#include "pgqueryclassifier.hh"
#include "pgsysfuncmap.hh"  // 新增

#include <maxscale/log.hh>
#include <maxscale/parser.hh>

#pragma push_macro("MXB_MODULE_NAME")
#undef MXB_MODULE_NAME
#include "postgresprotocol.hh"
#pragma pop_macro("MXB_MODULE_NAME")

using namespace pgrwsplit;

uint32_t PgQueryClassifier::classify(const GWBUF& buffer, mxs::Parser& parser) const
{
    uint32_t type_mask = TYPE_UNKNOWN;

    if (buffer.empty()) {
        return type_mask;
    }

    uint8_t cmd = buffer[0];

    if (cmd == pg::QUERY) {
        // 使用解析器获取基础类型
        type_mask = parser.get_type_mask(buffer);
        
        // 获取操作类型
        auto opcode = parser.get_operation(buffer);
        
        // 如果是 SELECT，进一步分析是否涉及系统函数/视图
        if (opcode == mxs::sql::OpCode::SELECT) {
            // 提取函数调用
            auto funcs = extract_function_calls(parser, buffer);
            
            bool has_write_func = false;
            bool has_read_func = false;
            
            for (const auto& func : funcs) {
                auto func_type = PgSysFuncClassifier::get_func_type(func);
                if (func_type == PgSysFuncClassifier::FuncType::WRITE) {
                    has_write_func = true;
                    break;  // 发现写函数，无需继续检查
                } else if (func_type == PgSysFuncClassifier::FuncType::READ_ONLY) {
                    has_read_func = true;
                }
            }
            
            if (has_write_func) {
                type_mask |= TYPE_SYS_FUNC_WRITE;
                // 写函数强制标记为写操作
                type_mask |= TYPE_WRITE;
            } else if (has_read_func) {
                type_mask |= TYPE_SYS_FUNC_READ;
            }
            
            // 检查查询的表
            auto tables = get_table_names(buffer, parser);
            
            if (queries_system_view(tables)) {
                type_mask |= TYPE_SYS_VIEW_READ;
            }
            
            if (queries_system_catalog(tables)) {
                type_mask |= TYPE_SYS_CATALOG_READ;
            }
        }
    }

    return type_mask;
}

std::vector<std::string_view> 
PgQueryClassifier::extract_function_calls(mxs::Parser& parser, const GWBUF& buffer) const
{
    std::vector<std::string_view> funcs;
    
    // 通过解析器获取函数调用列表
    // 这需要解析器支持函数提取功能
    // 目前为占位实现
    
    return funcs;
}

bool PgQueryClassifier::queries_system_view(const mxs::Parser::TableNames& tables) const
{
    for (const auto& table : tables) {
        std::string_view name(table.name);
        if (name.starts_with("pg_") || name.starts_with("information_schema.")) {
            return true;
        }
    }
    return false;
}

bool PgQueryClassifier::queries_system_catalog(const mxs::Parser::TableNames& tables) const
{
    for (const auto& table : tables) {
        std::string_view name(table.name);
        // 检查是否直接查询 pg_catalog 模式下的表
        if (name.starts_with("pg_catalog.")) {
            return true;
        }
    }
    return false;
}

bool PgQueryClassifier::uses_sys_func(uint32_t type)
{
    return (type & (TYPE_SYS_FUNC_READ | TYPE_SYS_FUNC_WRITE)) != 0;
}

bool PgQueryClassifier::uses_write_sys_func(uint32_t type)
{
    return (type & TYPE_SYS_FUNC_WRITE) != 0;
}

bool PgQueryClassifier::queries_sys_view(uint32_t type)
{
    return (type & TYPE_SYS_VIEW_READ) != 0;
}

bool PgQueryClassifier::is_read_query(uint32_t type)
{
    return type & TYPE_READ;
}

bool PgQueryClassifier::is_write_query(uint32_t type)
{
    return (type & TYPE_WRITE) != 0 
        || (type & TYPE_SYS_FUNC_WRITE) != 0;
}

bool PgQueryClassifier::is_transaction_command(uint32_t type)
{
    return (type & (TYPE_BEGIN_TRX | TYPE_COMMIT | TYPE_ROLLBACK)) != 0;
}

bool PgQueryClassifier::creates_temporary_table(uint32_t type)
{
    return type & TYPE_CREATE_TMP_TABLE;
}

mxs::Parser::TableNames PgQueryClassifier::get_table_names(const GWBUF& buffer, mxs::Parser& parser) const
{
    return parser.get_table_names(buffer);
}

mxs::sql::OpCode PgQueryClassifier::get_operation(const GWBUF& buffer, mxs::Parser& parser)
{
    return parser.get_operation(buffer);
}

// ... 其余实现保持不变
```

---

## 4. 路由决策逻辑

### 4.1 修改路由决策

```cpp
// pgrwsplitsession.cc 中的路由决策

uint8_t PgRWSplitSession::get_route_target(uint32_t type_mask, const GWBUF& buffer)
{
    uint8_t target = TARGET_MASTER;
    
    // 1. 事务控制命令
    if (PgQueryClassifier::is_transaction_command(type_mask)) {
        MXB_INFO("Transaction command detected, routing to master");
        return TARGET_MASTER;
    }
    
    // 2. 在事务中 - 保持路由一致性
    if (m_in_transaction) {
        MXB_INFO("In transaction, routing to %s",
                 m_current_target == TARGET_MASTER ? "master" : "slave");
        return m_current_target;
    }
    
    // 3. 写操作（包括系统函数写操作）
    if (PgQueryClassifier::is_write_query(type_mask)) {
        MXB_INFO("Write query detected, routing to master");
        return TARGET_MASTER;
    }
    
    // 4. 创建临时表
    if (PgQueryClassifier::creates_temporary_table(type_mask)) {
        MXB_INFO("Temporary table creation, routing to master");
        return TARGET_MASTER;
    }
    
    // 5. 会话写操作
    if (type_mask & PgQueryClassifier::TYPE_SESSION_WRITE) {
        MXB_INFO("Session write detected, routing to master");
        return TARGET_MASTER;
    }
    
    // 6. 调用写操作系统函数
    if (PgQueryClassifier::uses_write_sys_func(type_mask)) {
        MXB_INFO("Write system function call detected, routing to master");
        return TARGET_MASTER;
    }
    
    // 7. 系统视图/目录查询（只读）
    if (PgQueryClassifier::queries_sys_view(type_mask) ||
        (type_mask & PgQueryClassifier::TYPE_SYS_CATALOG_READ)) {
        // 检查是否在事务中，以及是否有可用从库
        if (can_route_to_slave()) {
            MXB_INFO("System view/catalog query, routing to slave");
            return TARGET_SLAVE;
        }
    }
    
    // 8. 普通读查询
    if (PgQueryClassifier::is_read_query(type_mask)) {
        if (can_route_to_slave()) {
            MXB_INFO("Read query, routing to slave");
            return TARGET_SLAVE;
        }
    }
    
    // 9. 默认主库
    MXB_INFO("Default routing to master");
    return TARGET_MASTER;
}

bool PgRWSplitSession::can_route_to_slave()
{
    // 检查是否有可用的从库
    // 检查主从延迟是否在可接受范围内
    // 检查会话状态是否允许路由到从库
    return m_slave_backend != nullptr && !m_slave_backend->is_closed();
}
```

---

## 5. 配置选项

### 5.1 新增配置参数

```cpp
// pgreadwritesplit.hh

class PgRWSplit : public Router
{
public:
    struct Config {
        // 现有配置...
        
        // 系统函数路由策略
        enum class SysFuncRouting {
            CONSERVATIVE,  // 未知函数路由到主库（默认）
            AGGRESSIVE,    // 未知函数尝试路由到从库
        };
        
        SysFuncRouting sys_func_routing = SysFuncRouting::CONSERVATIVE;
        
        // 是否允许系统视图查询路由到从库
        bool route_sys_view_to_slave = true;
        
        // 系统视图路由黑名单（始终路由到主库）
        std::vector<std::string> sys_view_blacklist = {
            "pg_stat_replication",
            "pg_replication_origin_status",
            "pg_prepared_xacts",
        };
    };
};
```

### 5.2 配置解析

```cpp
// pgreadwritesplit.cc

// 配置参数定义
const MXS_ENUM_VALUE sys_func_routing_values[] = {
    {"conservative", static_cast<int>(PgRWSplit::Config::SysFuncRouting::CONSERVATIVE)},
    {"aggressive", static_cast<int>(PgRWSplit::Config::SysFuncRouting::AGGRESSIVE)},
    {nullptr}
};

// 模块配置
MXS_BEGIN_PARAMETER_MAP(pg_rwsplit_params)
    // 现有参数...
    MXS_ENUM_PARAM("sys_func_routing", sys_func_routing_values, 
                   MXS_ATTR_NONE,
                   "System function routing strategy",
                   
                   "conservative")
    MXS_BOOL_PARAM("route_sys_view_to_slave",
                   MXS_ATTR_NONE,
                   "Route system view queries to slave",
                   "true")
MXS_END_PARAMETER_MAP()
```

---

## 6. 测试建议

### 6.1 单元测试

```cpp
// test_pgqueryclassifier.cc

TEST_F(PgQueryClassifierTest, SysFuncReadOnly)
{
    // 测试只读系统函数分类
    auto sql = "SELECT version(), current_database()";
    auto type = classify_sql(sql);
    
    EXPECT_TRUE(type & PgQueryClassifier::TYPE_READ);
    EXPECT_TRUE(type & PgQueryClassifier::TYPE_SYS_FUNC_READ);
    EXPECT_FALSE(type & PgQueryClassifier::TYPE_SYS_FUNC_WRITE);
}

TEST_F(PgQueryClassifierTest, SysFuncWrite)
{
    // 测试写操作系统函数分类
    auto sql = "SELECT pg_stat_reset()";
    auto type = classify_sql(sql);
    
    EXPECT_TRUE(type & PgQueryClassifier::TYPE_WRITE);
    EXPECT_TRUE(type & PgQueryClassifier::TYPE_SYS_FUNC_WRITE);
}

TEST_F(PgQueryClassifierTest, SysViewQuery)
{
    // 测试系统视图查询
    auto sql = "SELECT * FROM pg_stat_activity";
    auto type = classify_sql(sql);
    
    EXPECT_TRUE(type & PgQueryClassifier::TYPE_READ);
    EXPECT_TRUE(type & PgQueryClassifier::TYPE_SYS_VIEW_READ);
}

TEST_F(PgQueryClassifierTest, MixedSysFunc)
{
    // 测试混合函数调用
    auto sql = "SELECT version(), pg_stat_reset()";
    auto type = classify_sql(sql);
    
    // 包含写函数，应该标记为写操作
    EXPECT_TRUE(type & PgQueryClassifier::TYPE_WRITE);
    EXPECT_TRUE(type & PgQueryClassifier::TYPE_SYS_FUNC_WRITE);
}
```

### 6.2 集成测试

```cpp
// system-test/pg_rwsplit_sys_catalog.cc

/**
 * 测试系统表/函数读写分离
 */

TEST_F(PgRWSplitSysCatalogTest, SelectSysView)
{
    // 执行系统视图查询
    auto result = query("SELECT * FROM pg_stat_activity");
    
    // 验证路由到从库
    EXPECT_TRUE(was_routed_to_slave());
}

TEST_F(PgRWSplitSysCatalogTest, CallWriteSysFunc)
{
    // 执行写操作系统函数
    auto result = query("SELECT pg_stat_reset()");
    
    // 验证路由到主库
    EXPECT_TRUE(was_routed_to_master());
}

TEST_F(PgRWSplitSysCatalogTest, SysFuncInTransaction)
{
    // 在事务中执行系统函数查询
    query("BEGIN");
    query("SELECT * FROM pg_stat_activity");  // 应该跟随事务路由
    query("COMMIT");
    
    // 验证整个事务路由到同一节点
    EXPECT_TRUE(all_queries_same_target());
}
```

---

## 7. 性能考虑

### 7.1 优化建议

1. **函数查找优化**
   - 使用哈希表存储函数分类
   - 考虑使用完美哈希或 Trie 树
   - 缓存常见查询结果

2. **延迟解析**
   - 仅在需要时进行深度解析
   - 快速路径：关键字匹配

3. **内存优化**
   - 使用 string_view 避免拷贝
   - 预分配容器容量

### 7.2 监控指标

```cpp
// 建议添加的指标
- pg_sys_func_classified_total       // 分类的系统函数总数
- pg_sys_func_read_total             // 只读系统函数调用数
- pg_sys_func_write_total            // 写操作系统函数调用数
- pg_sys_func_unknown_total          // 未知系统函数调用数
- pg_sys_view_slave_routed_total     // 路由到从库的系统视图查询数
- pg_sys_view_master_routed_total    // 路由到主库的系统视图查询数
```

---

## 8. 风险评估

### 8.1 潜在问题

| 问题 | 风险等级 | 缓解措施 |
|------|----------|----------|
| 未知函数误分类 | 中 | 保守策略，默认主库 |
| 函数名大小写 | 低 | 统一转为小写比较 |
| 函数重载 | 低 | 按函数名分类，不区分重载 |
| schema 限定 | 中 | 提取函数名时去除 schema |
| 嵌套函数调用 | 中 | 递归分析所有函数调用 |

### 8.2 回滚策略

```cpp
// 提供配置开关，可禁用系统函数特殊处理
if (config.sys_func_routing == SysFuncRouting::DISABLED) {
    // 使用原有逻辑，所有未知函数路由到主库
    return TARGET_MASTER;
}
```

---

*文档版本: 1.0*
*更新日期: 2026-03-05*
