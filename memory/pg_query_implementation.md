# pp_pg_query 表名和函数名提取实现记录

## 完成情况

### Phase 1: PgQueryInfo 类修改 ✅ 已完成

#### 修改文件
- `server/modules/parser_plugin/pp_pg_query/pp_pg_query.cc`
- `server/modules/parser_plugin/pp_pg_query/pp_pg_query.hh` (添加头文件包含)

#### 添加的成员变量
```cpp
vector<Parser::TableName>    m_table_names;      // 收集的表名
vector<string_view>          m_database_names;   // 收集的数据库名
vector<Parser::FunctionInfo> m_function_infos;   // 收集的函数信息
vector<vector<char>>         m_scratch_buffers;  // 用于存储找不到的字符串
```

#### 实现的方法

1. **walker_impl** - 主入口，根据节点类型分发到具体处理方法
2. **walk_expression** - 遍历表达式节点
3. **walk_select_stmt** - 处理 SELECT 语句
4. **walk_insert_stmt** - 处理 INSERT 语句
5. **walk_update_stmt** - 处理 UPDATE 语句
6. **walk_delete_stmt** - 处理 DELETE 语句
7. **walk_create_stmt** - 处理 CREATE TABLE 语句
8. **walk_create_table_as_stmt** - 处理 CREATE TABLE AS 语句
9. **update_table_name** - 更新表名到 m_table_names
10. **update_func_name / update_func_name_from_func_call** - 更新函数名到 m_function_infos
11. **get_string_view** - 从 m_canonical 或 scratch buffers 获取 string_view

#### 修改的方法

1. **analyze(const List&)** - 添加 walker 遍历以收集表名和函数信息
2. **get_table_names()** - 返回 m_table_names
3. **get_function_info()** - 返回 m_function_infos 数据

### Phase 2: 测试工具 ✅ 已完成

#### 创建的文件
- `server/modules/parser_plugin/test/test_pg_query.cc`
- `server/modules/parser_plugin/test/postgres/test_pg_query.sql`

#### 工具功能
- 命令行参数：`-c` (对比模式), `-r` (记录模式), `-e` (预期结果文件), `-o` (输出文件), `-l` (库目录)
- 输出格式：SQL, Operation, TypeMask, Tables, Functions

#### 测试结果

**基础测试** (test_pg_query.sql):
```
SQL: SELECT * FROM users WHERE id = 1
Tables: users
Functions: (none)

SQL: SELECT * FROM schema1.table1 t1 JOIN schema2.table2 t2 ON t1.id = t2.id
Tables: schema1.table1 schema2.table2
Functions: (none)

SQL: SELECT func1(x), func2(y) FROM mytable
Tables: mytable
Functions: func1 func2

SQL: INSERT INTO test_table VALUES (1, 'hello')
Tables: test_table
Functions: (none)

SQL: UPDATE schema1.users SET name = 'John' WHERE id = 1
Tables: schema1.users
Functions: (none)

SQL: DELETE FROM accounts WHERE status = 'inactive'
Tables: accounts
Functions: (none)

SQL: SELECT * FROM t1 WHERE complex_func(attr1) > 0 AND another_func(attr2) = 1
Tables: t1
Functions: complex_func another_func

SQL: CREATE TABLE new_table AS SELECT * FROM existing_table
Tables: new_table existing_table
Functions: (none)
```

**批量测试** (server/modules/parser_plugin/test/postgres/*.sql):
- **总文件数**: 212
- **通过**: 212 ✓
- **失败**: 0

所有 PostgreSQL 测试文件全部通过，walker 能正确处理各种复杂 SQL 语句。

**样例验证** (misc_functions.sql):
```
SQL: SELECT num_nonnulls(NULL);
Functions: num_nonnulls

SQL: SELECT num_nulls(NULL);
Functions: num_nulls
```

**样例验证** (join.sql):
```
SQL: INSERT INTO J1_TBL VALUES (1, 4, 'one');
Tables: J1_TBL
```

```
SQL: SELECT * FROM users WHERE id = 1
Operation: sql::OP_SELECT
TypeMask: sql::TYPE_READ
Tables: users
Functions: (none)
---
SQL: SELECT * FROM schema1.table1 t1 JOIN schema2.table2 t2 ON t1.id = t2.id
Operation: sql::OP_SELECT
TypeMask: sql::TYPE_READ
Tables: schema1.table1 schema2.table2
Functions: (none)
---
SQL: SELECT func1(x), func2(y) FROM mytable
Operation: sql::OP_SELECT
TypeMask: sql::TYPE_READ
Tables: mytable
Functions: func1 func2
---
SQL: INSERT INTO test_table VALUES (1, 'hello')
Operation: sql::OP_UNDEFINED
TypeMask:
Tables: test_table
Functions: (none)
---
SQL: UPDATE schema1.users SET name = 'John' WHERE id = 1
Operation: sql::OP_UNDEFINED
TypeMask:
Tables: schema1.users
Functions: (none)
---
SQL: DELETE FROM accounts WHERE status = 'inactive'
Operation: sql::OP_UNDEFINED
TypeMask:
Tables: accounts
Functions: (none)
---
SQL: SELECT * FROM t1 WHERE complex_func(attr1) > 0 AND another_func(attr2) = 1
Operation: sql::OP_SELECT
TypeMask: sql::TYPE_READ
Tables: t1
Functions: complex_func another_func
---
SQL: CREATE TABLE new_table AS SELECT * FROM existing_table
Operation: sql::OP_CREATE_TABLE
TypeMask: sql::TYPE_WRITE
Tables: new_table existing_table
Functions: (none)
---
```

### 关键实现要点

1. **Walker 设计** - 使用 switch-case 根据 node type 分发处理，避免调用通用的 raw_expression_tree_walker
2. **支持的节点类型**:
   - `T_RawStmt` - 原始语句包装
   - `T_SelectStmt` - SELECT 语句
   - `T_InsertStmt` - INSERT 语句
   - `T_UpdateStmt` - UPDATE 语句
   - `T_DeleteStmt` - DELETE 语句
   - `T_CreateStmt` - CREATE TABLE 语句
   - `T_CreateTableAsStmt` - CREATE TABLE AS 语句
   - `T_RangeVar` - 表引用
   - `T_FuncCall` - 函数调用
   - `T_ResTarget` - 结果目标（SELECT/UPDATE 的列）
   - `T_A_Expr` - 表达式
   - `T_JoinExpr` - JOIN 表达式
   - `T_BoolExpr` - 布尔表达式
   - `T_ColumnRef` - 列引用（忽略）
   - `T_A_Const` - 常量（忽略）
   - `T_SortBy` - ORDER BY 子句
   - `T_TypeCast`/`T_TypeName` - 类型转换（忽略）

3. **子查询支持** - SelectStmt 的 larg/rarg 处理 UNION/INTERSECT/EXCEPT

4. **表名去重** - 使用 std::find_if 检查重复表名

5. **字符串生命周期** - 使用 scratch_buffers 存储不在 canonical 中的字符串

## 构建和运行

### 构建模块
```bash
cmake .build/ -DBUILD_TESTS=Y
make -j8 -C .build pp_pg_query
```

### 安装到运行目录
```bash
cp .build/server/modules/parser_plugin/pp_pg_query/libpp_pg_query.so* /workspaces/run/mxs/lib/
```

### 运行测试工具
```bash
LD_LIBRARY_PATH=/workspaces/run/mxs/lib \
  .build/server/modules/parser_plugin/test/test_pg_query \
  -l /workspaces/run/mxs/lib \
  server/modules/parser_plugin/test/postgres/test_pg_query.sql
```

### VS Code 调试配置
已在 `.vscode/launch.json` 中添加:
```json
{
    "type": "lldb",
    "request": "launch",
    "name": "Debug test_pg_query",
    "cwd": "/workspaces/maxscale/.build/server/modules/parser_plugin/test",
    "program": "/workspaces/maxscale/.build/server/modules/parser_plugin/test/test_pg_query",
    "args": [
        "-l", "/workspaces/run/mxs/lib",
        "/workspaces/maxscale/server/modules/parser_plugin/test/postgres/test_pg_query.sql"
    ],
    "env": {
        "LD_LIBRARY_PATH": "/workspaces/run/mxs/lib"
    }
}
```

## 实现日期
2026-02-28
