# PostgreSQL 语法分支与 MaxScale Query Classifier 输出建议

## 1. 范围

输入来源：

- PostgreSQL current SQL Commands 索引：<https://www.postgresql.org/docs/current/sql-commands.html>
- PostgreSQL 17.9 语法文件：`/workspaces/postgresql-17.9/src/backend/parser/gram.y`
- PostgreSQL 17.9 parse node 定义：`/workspaces/postgresql-17.9/src/include/nodes/parsenodes.h`
- MaxScale classifier 接口：`include/maxscale/parser.hh`
- MaxScale operation 枚举：`include/maxscale/parser_opcode.hh`
- MaxScale PostgreSQL parser plugin 当前实现：`server/modules/parser_plugin/pp_pg_query/pp_pg_query.cc`

说明：

- PostgreSQL `current` 文档当前指向 PostgreSQL 18；本文用它补齐 SQL command 名称和语义，用本地 PostgreSQL 17.9 `gram.y` 作为实际语法分支来源。
- 本文描述的是在 PostgreSQL 读写分离场景下，基于 MaxScale query classifier 框架的推荐输出，不等同于当前 `pp_pg_query` 已实现的全部行为。
- 若子分支与父分支在 `op type` 和 `query type` 上完全一致，则只列父级或合并后的语法族。只有路由语义不同的情况才拆分，例如 `SELECT INTO`、`COPY FROM/TO`、`EXPLAIN ANALYZE`、事务模式、临时对象、prepared statement 和 cursor。

## 2. MaxScale 输出能力

### 2.1 Operation type

PostgreSQL classifier 应只输出 MaxScale 已有的 `mxs::sql::OpCode`。常用值如下：

| Op type | 用途 |
|---|---|
| `OP_SELECT` | 纯查询、可安全抽象成读取的语句 |
| `OP_INSERT` / `OP_UPDATE` / `OP_DELETE` / `OP_TRUNCATE` | DML |
| `OP_CREATE` / `OP_CREATE_TABLE` / `OP_CREATE_ROLE` / `OP_CREATE_USER` | DDL 创建 |
| `OP_ALTER` / `OP_ALTER_TABLE` | DDL 修改 |
| `OP_DROP` / `OP_DROP_TABLE` | DDL 删除 |
| `OP_GRANT` / `OP_REVOKE` | 权限变更 |
| `OP_SET` / `OP_SET_TRANSACTION` / `OP_SHOW` | GUC、会话变量和事务特征 |
| `OP_CALL` / `OP_EXECUTE` / `OP_EXPLAIN` / `OP_LOAD` | 过程调用、prepared statement、执行计划、LOAD/COPY FROM 类操作 |
| `OP_UNDEFINED` | MaxScale 没有对应 opcode 或必须依赖子语句/运行时状态判断 |

PostgreSQL 有一些重要命令在 MaxScale 现有 opcode 中没有专用值，例如 `MERGE`、`VACUUM`、`CHECKPOINT`、`LISTEN`、`NOTIFY`、`PREPARE`、`DEALLOCATE`、`DECLARE CURSOR`、`FETCH/MOVE`、`CLOSE`、`DISCARD`、`LOCK`。这些命令的路由应主要依赖 `query type`。

### 2.2 Query type

读写分离场景建议使用下列 `mxs::sql::Type` 位：

| Query type | 路由语义 |
|---|---|
| `TYPE_READ` | 只读查询；在未锁主、无临时对象、非读写事务时可路由到 replica |
| `TYPE_WRITE` | 修改用户数据、系统目录、物理存储、复制状态，或有服务端外部副作用；路由 master |
| `TYPE_SESSION_WRITE` | 修改会话、事务局部状态、prepared statement、cursor/portal、LISTEN 状态等；应复制到所有后端、固定到同一后端，或保守路由 master |
| `TYPE_BEGIN_TRX` | `BEGIN` / `START TRANSACTION`；事务状态跟踪用 |
| `TYPE_COMMIT` | `COMMIT` / `END`；事务状态跟踪用 |
| `TYPE_ROLLBACK` | `ROLLBACK` / `ABORT`；事务状态跟踪用 |
| `TYPE_READONLY` / `TYPE_READWRITE` | `SET TRANSACTION` 或 `SET SESSION CHARACTERISTICS` 中的事务访问模式 |
| `TYPE_NEXT_TRX` | 仅影响当前/下一事务的事务特征，不改变会话默认值 |
| `TYPE_PREPARE_NAMED_STMT` / `TYPE_EXEC_STMT` / `TYPE_DEALLOC_PREPARE` | SQL prepared statement 生命周期 |
| `TYPE_CREATE_TMP_TABLE` | 创建 PostgreSQL 临时 relation；后续会话必须考虑临时对象亲和性 |
| `TYPE_UNKNOWN` | 无法可靠分类；读写分离应默认 master |

路由规则必须先处理 `TYPE_SESSION_WRITE`、事务命令和临时对象，再处理 `TYPE_READ`。例如 `DECLARE CURSOR FOR SELECT` 同时有读语义和会话状态写入语义，如果先按 `TYPE_READ` 放到任意 replica，会导致后续 `FETCH` 找不到 portal。

## 3. 分类原则

1. `query type` 决定读写分离安全性，`op type` 主要用于日志、过滤器、临时对象跟踪和补充判断。
2. DDL、权限、维护、复制、服务端文件/程序副作用全部按 `TYPE_WRITE` 保守处理。
3. 会话状态和事务局部状态不一定写数据库，但会影响后续语句，按 `TYPE_SESSION_WRITE` 处理。
4. 子语句可静态确定时继承或合并子语句类型；不可确定时按 master 安全路径输出 `TYPE_UNKNOWN` 或 `TYPE_WRITE`。
5. 临时表、临时视图、临时序列等 PostgreSQL session-local relation 应设置 `TYPE_CREATE_TMP_TABLE`。虽然名字是 table，MaxScale 这里更适合作为“临时 relation/会话对象已创建”的信号。
6. 多语句包应合并所有语句的类型。只要包含 `TYPE_WRITE` 或 `TYPE_SESSION_WRITE`，整体不能按纯读路由。

## 4. 顶层语法分支映射

### 4.1 纯读与读派生语句

| `gram.y` 分支 | SQL command | 推荐 op type | 推荐 query type | 说明 |
|---|---|---|---|---|
| `SelectStmt` 且无 `intoClause` | `SELECT`、`VALUES`、集合操作、CTE 查询 | `OP_SELECT` | `TYPE_READ` | 包括 `WITH`、`UNION/INTERSECT/EXCEPT`、`TABLE`、`VALUES`。如果表达式调用 volatile 函数，语法层通常无法可靠判断副作用，仍按 `TYPE_READ`，可由函数白名单/黑名单增强。 |
| `SelectStmt` 且有 `intoClause` | `SELECT INTO` | `OP_CREATE_TABLE` | `TYPE_WRITE`，临时目标再加 `TYPE_CREATE_TMP_TABLE` | PostgreSQL 的 `SELECT INTO` 创建新表，不是纯读。 |
| `VariableShowStmt` | `SHOW` | `OP_SHOW` | `TYPE_READ` | 读取当前 GUC。若会话状态未同步，应由会话亲和规则处理，而不是把 `SHOW` 本身分类成写。 |
| `ExplainStmt` 无 `ANALYZE` | `EXPLAIN` | `OP_EXPLAIN` | `TYPE_READ` | 不执行被解释语句，只做计划分析；可路由 replica。 |
| `ExplainStmt` 带 `ANALYZE` | `EXPLAIN ANALYZE` | `OP_EXPLAIN` | 继承被执行语句的 query type | `EXPLAIN ANALYZE INSERT/UPDATE/DELETE/MERGE/CREATE TABLE AS/REFRESH` 会执行并产生写入；无法解析子语句时保守 master。 |

### 4.2 DML 与数据搬运

| `gram.y` 分支 | SQL command | 推荐 op type | 推荐 query type | 说明 |
|---|---|---|---|---|
| `InsertStmt` | `INSERT` | `OP_INSERT` | `TYPE_WRITE` | 包括 `INSERT ... SELECT` 和 `ON CONFLICT`。 |
| `UpdateStmt` | `UPDATE` | `OP_UPDATE` | `TYPE_WRITE` | 包括 `UPDATE ... FROM`。 |
| `DeleteStmt` | `DELETE` | `OP_DELETE` | `TYPE_WRITE` | 包括 `DELETE ... USING`。 |
| `MergeStmt` | `MERGE` | `OP_UNDEFINED` | `TYPE_WRITE` | MaxScale 当前没有 `OP_MERGE`；不要伪装成单纯 `OP_UPDATE`，除非以后新增 opcode。 |
| `TruncateStmt` | `TRUNCATE` | `OP_TRUNCATE` | `TYPE_WRITE` | 修改表数据并可能影响序列。 |
| `CopyStmt`，`COPY table FROM ...` | `COPY FROM` | `OP_LOAD` | `TYPE_WRITE` | 向表写入数据。 |
| `CopyStmt`，`COPY table/query TO STDOUT` | `COPY TO STDOUT` | `OP_SELECT` | `TYPE_READ` | 只把结果返回客户端；可按普通读处理。 |
| `CopyStmt`，`COPY ... TO file/program` | `COPY TO file/program` | `OP_UNDEFINED` | `TYPE_WRITE` | 不写数据库，但有服务端文件或程序副作用，应路由 master。 |

### 4.3 DDL：创建对象

| `gram.y` 分支 | SQL command | 推荐 op type | 推荐 query type | 说明 |
|---|---|---|---|---|
| `CreateStmt` | `CREATE TABLE` | `OP_CREATE_TABLE` | `TYPE_WRITE`，临时 relation 加 `TYPE_CREATE_TMP_TABLE` | 包括普通表、分区表、临时表、unlogged 表。 |
| `CreateAsStmt` | `CREATE TABLE AS` | `OP_CREATE_TABLE` | `TYPE_WRITE`，临时 relation 加 `TYPE_CREATE_TMP_TABLE` | 子查询读取不改变该命令的写分类。 |
| `CreateMatViewStmt` | `CREATE MATERIALIZED VIEW` | `OP_CREATE_TABLE` | `TYPE_WRITE` | 物化视图是持久 relation。 |
| `CreateForeignTableStmt` | `CREATE FOREIGN TABLE` | `OP_CREATE_TABLE` | `TYPE_WRITE` | 修改系统目录。 |
| `ViewStmt` | `CREATE VIEW` | `OP_CREATE` | `TYPE_WRITE`，临时 view 加 `TYPE_CREATE_TMP_TABLE` | 临时 view 是 session-local relation，应触发临时对象亲和。 |
| `IndexStmt` | `CREATE INDEX` | `OP_CREATE` | `TYPE_WRITE` | 包括 `CONCURRENTLY`，仍是写。 |
| `CreateRoleStmt`、`CreateGroupStmt` | `CREATE ROLE/GROUP` | `OP_CREATE_ROLE` | `TYPE_WRITE` | `GROUP` 是 role 兼容语法。 |
| `CreateUserStmt` | `CREATE USER` | `OP_CREATE_USER` | `TYPE_WRITE` | `USER` 是 role 兼容语法。 |
| 其他 `Create*` 分支 | `CREATE ACCESS METHOD/CAST/COLLATION/CONVERSION/DATABASE/DOMAIN/EVENT TRIGGER/EXTENSION/FDW/FUNCTION/LANGUAGE/OPERATOR/OPERATOR CLASS/OPERATOR FAMILY/POLICY/PROCEDURE/PUBLICATION/RULE/SCHEMA/SEQUENCE/SERVER/STATISTICS/SUBSCRIPTION/TABLESPACE/TEXT SEARCH/TRANSFORM/TRIGGER/TYPE/USER MAPPING` | `OP_CREATE` | `TYPE_WRITE` | 覆盖 `CreateAmStmt`、`CreateCastStmt`、`CreateConversionStmt`、`CreatedbStmt`、`CreateDomainStmt`、`CreateEventTrigStmt`、`CreateExtensionStmt`、`CreateFdwStmt`、`CreateForeignServerStmt`、`CreateFunctionStmt`、`CreateOpClassStmt`、`CreateOpFamilyStmt`、`CreatePLangStmt`、`CreatePolicyStmt`、`CreatePublicationStmt`、`CreateSchemaStmt`、`CreateSeqStmt`、`CreateStatsStmt`、`CreateSubscriptionStmt`、`CreateTableSpaceStmt`、`CreateTransformStmt`、`CreateTrigStmt`、`CreateUserMappingStmt`、`DefineStmt`、`RuleStmt`、`CreateAssertionStmt`。 |

`CreateSchemaStmt` 可内嵌 `CreateStmt`、`IndexStmt`、`CreateSeqStmt`、`CreateTrigStmt`、`GrantStmt`、`ViewStmt`，但父语句整体仍是 `OP_CREATE | TYPE_WRITE`，不需要按内嵌子命令细分路由。

### 4.4 DDL：修改对象

| `gram.y` 分支 | SQL command | 推荐 op type | 推荐 query type | 说明 |
|---|---|---|---|---|
| `AlterTableStmt`、`AlterCompositeTypeStmt` | `ALTER TABLE`、typed table/composite table-like ALTER | `OP_ALTER_TABLE` | `TYPE_WRITE` | 包括分区、约束、列、继承、owner/schema 等表级修改。 |
| `RenameStmt`、`AlterObjectSchemaStmt`，目标为 table 或 table column/constraint | `ALTER TABLE ... RENAME/SET SCHEMA` 等 | `OP_ALTER_TABLE` | `TYPE_WRITE` | 需要检查 parse node 的 object type。 |
| 其他 `Alter*` 分支 | `ALTER AGGREGATE/COLLATION/CONVERSION/DATABASE/DEFAULT PRIVILEGES/DOMAIN/EVENT TRIGGER/EXTENSION/FDW/FOREIGN TABLE/FUNCTION/GROUP/INDEX/LANGUAGE/LARGE OBJECT/MATERIALIZED VIEW/OPERATOR/POLICY/PROCEDURE/PUBLICATION/ROLE/ROUTINE/RULE/SCHEMA/SEQUENCE/SERVER/STATISTICS/SUBSCRIPTION/SYSTEM/TABLESPACE/TEXT SEARCH/TRIGGER/TYPE/USER/USER MAPPING/VIEW` | `OP_ALTER` | `TYPE_WRITE` | 覆盖 `AlterEventTrigStmt`、`AlterCollationStmt`、`AlterDatabaseStmt`、`AlterDatabaseSetStmt`、`AlterDefaultPrivilegesStmt`、`AlterDomainStmt`、`AlterEnumStmt`、`AlterExtensionStmt`、`AlterExtensionContentsStmt`、`AlterFdwStmt`、`AlterForeignServerStmt`、`AlterFunctionStmt`、`AlterGroupStmt`、`AlterObjectDependsStmt`、`AlterOwnerStmt`、`AlterOperatorStmt`、`AlterTypeStmt`、`AlterPolicyStmt`、`AlterSeqStmt`、`AlterSystemStmt`、`AlterTblSpcStmt`、`AlterPublicationStmt`、`AlterRoleSetStmt`、`AlterRoleStmt`、`AlterSubscriptionStmt`、`AlterStatsStmt`、`AlterTSConfigurationStmt`、`AlterTSDictionaryStmt`、`AlterUserMappingStmt`、`AlterOpFamilyStmt`。 |

所有 `ALTER` 都修改系统目录或服务器配置。即使目标对象看似只影响 metadata，也应 `TYPE_WRITE`。

### 4.5 DDL：删除对象

| `gram.y` 分支 | SQL command | 推荐 op type | 推荐 query type | 说明 |
|---|---|---|---|---|
| `DropStmt` 且 `removeType == OBJECT_TABLE` | `DROP TABLE` | `OP_DROP_TABLE` | `TYPE_WRITE` | 删除普通/临时表都属于写；临时表删除还应更新会话临时对象状态。 |
| `DropStmt` 其他目标 | 大部分 `DROP object` | `OP_DROP` | `TYPE_WRITE` | 包括 schema、view、index、sequence、type、policy、publication 等。 |
| `DropRoleStmt`、`DropdbStmt`、`DropTableSpaceStmt`、`DropUserMappingStmt`、`DropSubscriptionStmt`、`DropOwnedStmt` | 专用 DROP 分支 | `OP_DROP` | `TYPE_WRITE` | 修改系统目录、ownership 或复制状态。 |
| `DropCastStmt`、`DropOpClassStmt`、`DropOpFamilyStmt`、`DropTransformStmt`、`RemoveAggrStmt`、`RemoveFuncStmt`、`RemoveOperStmt` | grammar 内部转成 `DropStmt` 的 DROP 分支 | `OP_DROP` | `TYPE_WRITE` | 输出不用再细分。 |

### 4.6 权限、ownership 和安全标签

| `gram.y` 分支 | SQL command | 推荐 op type | 推荐 query type | 说明 |
|---|---|---|---|---|
| `GrantStmt`、`GrantRoleStmt` | `GRANT` | `OP_GRANT` | `TYPE_WRITE` | 修改权限系统目录。 |
| `RevokeStmt`、`RevokeRoleStmt` | `REVOKE` | `OP_REVOKE` | `TYPE_WRITE` | 修改权限系统目录。 |
| `AlterDefaultPrivilegesStmt` | `ALTER DEFAULT PRIVILEGES` | `OP_ALTER` | `TYPE_WRITE` | 虽然语义接近权限命令，opcode 用 `OP_ALTER` 更贴近 SQL 入口。 |
| `ReassignOwnedStmt` | `REASSIGN OWNED` | `OP_ALTER` | `TYPE_WRITE` | 批量改 ownership。 |
| `CommentStmt` | `COMMENT` | `OP_ALTER` | `TYPE_WRITE` | 写系统目录。 |
| `SecLabelStmt` | `SECURITY LABEL` | `OP_ALTER` | `TYPE_WRITE` | 写安全标签 metadata。 |

### 4.7 维护、管理和复制相关命令

| `gram.y` 分支 | SQL command | 推荐 op type | 推荐 query type | 说明 |
|---|---|---|---|---|
| `VacuumStmt` | `VACUUM` | `OP_UNDEFINED` | `TYPE_WRITE` | 修改存储、visibility map/free space map 等；即使不改用户行也不能发 replica。 |
| `AnalyzeStmt` | `ANALYZE` | `OP_UNDEFINED` | `TYPE_WRITE` | 更新统计信息目录。 |
| `ClusterStmt` | `CLUSTER` | `OP_ALTER_TABLE` | `TYPE_WRITE` | 重写表或更新表的 cluster 设置。 |
| `ReindexStmt` | `REINDEX` | `OP_ALTER` | `TYPE_WRITE` | 重建索引。 |
| `RefreshMatViewStmt` | `REFRESH MATERIALIZED VIEW` | `OP_ALTER_TABLE` | `TYPE_WRITE` | 替换物化视图内容。 |
| `CheckPointStmt` | `CHECKPOINT` | `OP_UNDEFINED` | `TYPE_WRITE` | 强制 WAL checkpoint，属于 server-wide side effect。 |
| `LoadStmt` | `LOAD` | `OP_LOAD` | `TYPE_WRITE` | 加载共享库，有服务端进程副作用。 |
| `LockStmt` | `LOCK` | `OP_UNDEFINED` | `TYPE_WRITE` | 虽然不改数据，但影响事务锁状态；保守发 master。 |
| `ImportForeignSchemaStmt` | `IMPORT FOREIGN SCHEMA` | `OP_CREATE` | `TYPE_WRITE` | 创建 foreign table metadata。 |

### 4.8 会话、事务局部状态和异步通知

| `gram.y` 分支 | SQL command | 推荐 op type | 推荐 query type | 说明 |
|---|---|---|---|---|
| `VariableSetStmt`，普通 `SET` / `SET LOCAL` / `SET SESSION` | `SET`、`SET ROLE`、`SET SESSION AUTHORIZATION` 等 | `OP_SET` | `TYPE_SESSION_WRITE` | 必须同步到所有后端或固定会话后端。 |
| `VariableResetStmt` | `RESET` | `OP_SET` | `TYPE_SESSION_WRITE` | `RESET ALL` 也属于会话状态变更。 |
| `VariableSetStmt`，`SET TRANSACTION ...` | `SET TRANSACTION` | `OP_SET_TRANSACTION` | `TYPE_NEXT_TRX` 加 `TYPE_READONLY` 或 `TYPE_READWRITE` | 只影响当前/下一事务访问模式；不应当改变会话默认事务模式。 |
| `VariableSetStmt`，`SET SESSION CHARACTERISTICS AS TRANSACTION ...` | `SET SESSION CHARACTERISTICS` | `OP_SET_TRANSACTION` | `TYPE_SESSION_WRITE` 加 `TYPE_READONLY` 或 `TYPE_READWRITE` | 改变后续事务默认特征。 |
| `ConstraintsSetStmt` | `SET CONSTRAINTS` | `OP_SET` | `TYPE_SESSION_WRITE` | 事务局部约束检查状态。 |
| `DiscardStmt` | `DISCARD` | `OP_SET` | `TYPE_SESSION_WRITE` | 重置 session state、prepared statement、temporary objects 等。`DISCARD ALL` 后应清理 MaxScale 侧 session state。 |
| `ListenStmt` | `LISTEN` | `OP_UNDEFINED` | `TYPE_SESSION_WRITE` | 建立当前连接的 notification 监听状态，应固定到同一后端，通常 master。 |
| `UnlistenStmt` | `UNLISTEN` | `OP_UNDEFINED` | `TYPE_SESSION_WRITE` | 清理 notification 监听状态。 |
| `NotifyStmt` | `NOTIFY` | `OP_UNDEFINED` | `TYPE_WRITE` | 对其他会话产生异步副作用；保守 master。 |

### 4.9 事务命令

| `TransactionStmt.kind` | SQL command | 推荐 op type | 推荐 query type | 说明 |
|---|---|---|---|---|
| `TRANS_STMT_BEGIN`、`TRANS_STMT_START`，无访问模式 | `BEGIN`、`START TRANSACTION` | `OP_UNDEFINED` | `TYPE_BEGIN_TRX` | 事务边界用 query type 表达，现有 opcode 没有 `OP_BEGIN`。 |
| `TRANS_STMT_BEGIN`、`TRANS_STMT_START`，`READ ONLY` | `BEGIN READ ONLY`、`START TRANSACTION READ ONLY` | `OP_UNDEFINED` | `TYPE_BEGIN_TRX | TYPE_READ` | `TYPE_READ` 在这里表示事务访问模式，不表示该命令本身可发 replica；路由规则必须先识别事务命令。 |
| `TRANS_STMT_BEGIN`、`TRANS_STMT_START`，`READ WRITE` | `BEGIN READ WRITE`、`START TRANSACTION READ WRITE` | `OP_UNDEFINED` | `TYPE_BEGIN_TRX | TYPE_WRITE` | 用于把事务 tracker 标成读写事务。 |
| `TRANS_STMT_COMMIT` | `COMMIT`、`END` | `OP_UNDEFINED` | `TYPE_COMMIT` | `COMMIT AND CHAIN` 还应附加 `TYPE_BEGIN_TRX`，因为提交后立即开启下一事务。 |
| `TRANS_STMT_ROLLBACK` | `ROLLBACK`、`ABORT` | `OP_UNDEFINED` | `TYPE_ROLLBACK` | `ROLLBACK AND CHAIN` 还应附加 `TYPE_BEGIN_TRX`。 |
| `TRANS_STMT_SAVEPOINT`、`TRANS_STMT_RELEASE`、`TRANS_STMT_ROLLBACK_TO` | `SAVEPOINT`、`RELEASE SAVEPOINT`、`ROLLBACK TO SAVEPOINT` | `OP_UNDEFINED` | `TYPE_SESSION_WRITE` | 不要把 `ROLLBACK TO` 标成 `TYPE_ROLLBACK`，否则事务 tracker 会误以为整个事务结束。 |
| `TRANS_STMT_PREPARE`、`TRANS_STMT_COMMIT_PREPARED`、`TRANS_STMT_ROLLBACK_PREPARED` | `PREPARE TRANSACTION`、`COMMIT PREPARED`、`ROLLBACK PREPARED` | `OP_UNDEFINED` | `TYPE_WRITE` | 两阶段提交修改持久事务状态；不等同于当前连接普通 `COMMIT/ROLLBACK`。 |

### 4.10 Prepared statement 和 cursor/portal

| `gram.y` 分支 | SQL command | 推荐 op type | 推荐 query type | 说明 |
|---|---|---|---|---|
| `PrepareStmt` | `PREPARE` | `OP_UNDEFINED` | `TYPE_SESSION_WRITE | TYPE_PREPARE_NAMED_STMT` | 还应缓存被 prepare 的 `PreparableStmt` 分类，供 `EXECUTE` 使用。 |
| `ExecuteStmt`，普通 `EXECUTE name(...)` | `EXECUTE` | `OP_EXECUTE` | `TYPE_EXEC_STMT` 加被缓存语句的 query type；未知则 `TYPE_UNKNOWN` | 如果无法找到 prepared statement，默认 master。 |
| `ExecuteStmt`，`CREATE TABLE AS EXECUTE` | `CREATE TABLE AS EXECUTE` | `OP_CREATE_TABLE` | `TYPE_WRITE`，临时目标加 `TYPE_CREATE_TMP_TABLE` | grammar 中该分支构造 `CreateTableAsStmt`。 |
| `DeallocateStmt` | `DEALLOCATE` | `OP_UNDEFINED` | `TYPE_SESSION_WRITE | TYPE_DEALLOC_PREPARE` | 删除 session prepared statement。 |
| `DeclareCursorStmt` | `DECLARE CURSOR` | `OP_SELECT` | `TYPE_SESSION_WRITE | TYPE_READ` | 创建 portal 并绑定到一个后端；后续 `FETCH/MOVE/CLOSE` 必须路由到同一后端。 |
| `FetchStmt`，`FETCH` | `FETCH` | `OP_SELECT` | `TYPE_SESSION_WRITE | TYPE_READ` | 读取并推进 cursor 位置。 |
| `FetchStmt`，`MOVE` | `MOVE` | `OP_UNDEFINED` | `TYPE_SESSION_WRITE` | 只移动 cursor 位置，不返回行，但仍修改 portal 状态。 |
| `ClosePortalStmt` | `CLOSE` | `OP_UNDEFINED` | `TYPE_SESSION_WRITE` | 删除 portal。 |

### 4.11 其他执行入口

| `gram.y` 分支 | SQL command | 推荐 op type | 推荐 query type | 说明 |
|---|---|---|---|---|
| `CallStmt` | `CALL` | `OP_CALL` | `TYPE_WRITE` | PostgreSQL procedure 可执行任意 SQL 和事务控制，语法层无法保证只读。 |
| `DoStmt` | `DO` | `OP_CALL` | `TYPE_WRITE` | anonymous code block 可执行任意 SQL，保守 master。 |
| 空语句 | 空 `stmt` | `OP_UNDEFINED` | `TYPE_UNKNOWN` | 不应触发读写判断；协议层可直接忽略或使用默认路径。 |

## 5. 当前 `pp_pg_query` 实现差距

当前 `server/modules/parser_plugin/pp_pg_query/pp_pg_query.cc` 已经覆盖部分 parse node：

- `SelectStmt` -> `OP_SELECT | TYPE_READ`
- `InsertStmt` / `UpdateStmt` / `DeleteStmt` -> 对应 DML opcode 与 `TYPE_WRITE`
- 大量 `Alter*` / `Create*` / `Drop*` -> `TYPE_WRITE`，部分 table/role/user 有专用 opcode
- `GrantStmt` / `GrantRoleStmt` -> `OP_GRANT` 或 `OP_REVOKE`
- `TransactionStmt` 中 `BEGIN/START/COMMIT/ROLLBACK` 的基本事务位
- `CreateStmt` 临时表 -> `TYPE_CREATE_TMP_TABLE`

需要补齐或修正的重点：

| 缺口 | 风险 | 建议 |
|---|---|---|
| `SelectStmt` 未检查 `intoClause` | `SELECT INTO` 可能被误路由为只读 | `intoClause != nullptr` 时输出 `OP_CREATE_TABLE | TYPE_WRITE`，临时目标加 `TYPE_CREATE_TMP_TABLE`。 |
| `CreateTableAsStmt` 未检查临时目标 | `CREATE TEMP TABLE AS` 后续查询可能没有临时对象亲和 | 检查 `into->rel->relpersistence == RELPERSISTENCE_TEMP`。 |
| `VariableSetStmt` / `VariableShowStmt` / `DiscardStmt` / `ConstraintsSetStmt` 未分类 | 会话状态可能丢失或被错误发到 replica | 按第 4.8 节输出。 |
| `CopyStmt` 未按方向分类 | `COPY FROM` 写入可能被当未知；`COPY TO STDOUT` 不能利用 replica | 按第 4.2 节拆分。 |
| `MergeStmt` / `TruncateStmt` 未分类 | 写语句可能落入 `TYPE_UNKNOWN` | 分别输出 `TYPE_WRITE`，`TRUNCATE` 使用 `OP_TRUNCATE`。 |
| `ExplainStmt` 未分类 | `EXPLAIN ANALYZE` 写语句需要 master | 无 `ANALYZE` 输出 `TYPE_READ`；有 `ANALYZE` 继承子语句。 |
| prepared statement 未缓存子语句类型 | `EXECUTE` 无法读写分离 | `PREPARE` 存分类，`EXECUTE` 合并 `TYPE_EXEC_STMT` 和缓存类型。 |
| cursor/portal 未跟踪 | `DECLARE/FETCH/MOVE/CLOSE` 可能跨后端失败 | 输出 `TYPE_SESSION_WRITE`，并在路由层建立 portal affinity；未实现时保守 master。 |
| `TransactionStmt` 未处理 savepoint、2PC、`AND CHAIN` | 事务 tracker 可能误判 | 按第 4.9 节补齐。 |
| `CallStmt` / `DoStmt` 未分类 | 存储过程副作用不可知 | 保守 `OP_CALL | TYPE_WRITE`。 |
| `ListenStmt` / `UnlistenStmt` / `NotifyStmt` 未分类 | notification 状态或副作用可能丢失 | `LISTEN/UNLISTEN` 为 `TYPE_SESSION_WRITE`，`NOTIFY` 为 `TYPE_WRITE`。 |

## 6. 实现顺序建议

1. 先补齐会导致写语句误判为读的分支：`SELECT INTO`、`COPY FROM`、`MERGE`、`TRUNCATE`、`EXPLAIN ANALYZE`。
2. 再补齐会话状态分支：`SET/RESET/SHOW`、`DISCARD`、`PREPARE/EXECUTE/DEALLOCATE`、cursor、`LISTEN/UNLISTEN`。
3. 补齐事务细节：`SAVEPOINT`、`ROLLBACK TO`、2PC、`AND CHAIN`、`SET TRANSACTION` 与 `SET SESSION CHARACTERISTICS`。
4. 最后补齐维护/管理类命令，以 `TYPE_WRITE` 保守处理即可，不需要过细 opcode。

## 7. 分支覆盖清单

上述映射覆盖 `gram.y` 顶层 `stmt` alternatives：

- `AlterEventTrigStmt`、`AlterCollationStmt`、`AlterDatabaseStmt`、`AlterDatabaseSetStmt`、`AlterDefaultPrivilegesStmt`、`AlterDomainStmt`、`AlterEnumStmt`、`AlterExtensionStmt`、`AlterExtensionContentsStmt`、`AlterFdwStmt`、`AlterForeignServerStmt`、`AlterFunctionStmt`、`AlterGroupStmt`、`AlterObjectDependsStmt`、`AlterObjectSchemaStmt`、`AlterOwnerStmt`、`AlterOperatorStmt`、`AlterTypeStmt`、`AlterPolicyStmt`、`AlterSeqStmt`、`AlterSystemStmt`、`AlterTableStmt`、`AlterTblSpcStmt`、`AlterCompositeTypeStmt`、`AlterPublicationStmt`、`AlterRoleSetStmt`、`AlterRoleStmt`、`AlterSubscriptionStmt`、`AlterStatsStmt`、`AlterTSConfigurationStmt`、`AlterTSDictionaryStmt`、`AlterUserMappingStmt`、`AlterOpFamilyStmt`
- `AnalyzeStmt`、`CallStmt`、`CheckPointStmt`、`ClosePortalStmt`、`ClusterStmt`、`CommentStmt`、`ConstraintsSetStmt`、`CopyStmt`
- `CreateAmStmt`、`CreateAsStmt`、`CreateAssertionStmt`、`CreateCastStmt`、`CreateConversionStmt`、`CreateDomainStmt`、`CreateExtensionStmt`、`CreateFdwStmt`、`CreateForeignServerStmt`、`CreateForeignTableStmt`、`CreateFunctionStmt`、`CreateGroupStmt`、`CreateMatViewStmt`、`CreateOpClassStmt`、`CreateOpFamilyStmt`、`CreatePublicationStmt`、`CreatePolicyStmt`、`CreatePLangStmt`、`CreateSchemaStmt`、`CreateSeqStmt`、`CreateStmt`、`CreateSubscriptionStmt`、`CreateStatsStmt`、`CreateTableSpaceStmt`、`CreateTransformStmt`、`CreateTrigStmt`、`CreateEventTrigStmt`、`CreateRoleStmt`、`CreateUserStmt`、`CreateUserMappingStmt`、`CreatedbStmt`
- `DeallocateStmt`、`DeclareCursorStmt`、`DefineStmt`、`DeleteStmt`、`DiscardStmt`、`DoStmt`
- `DropCastStmt`、`DropOpClassStmt`、`DropOpFamilyStmt`、`DropOwnedStmt`、`DropStmt`、`DropSubscriptionStmt`、`DropTableSpaceStmt`、`DropTransformStmt`、`DropRoleStmt`、`DropUserMappingStmt`、`DropdbStmt`
- `ExecuteStmt`、`ExplainStmt`、`FetchStmt`、`GrantStmt`、`GrantRoleStmt`、`ImportForeignSchemaStmt`、`IndexStmt`、`InsertStmt`
- `ListenStmt`、`RefreshMatViewStmt`、`LoadStmt`、`LockStmt`、`MergeStmt`、`NotifyStmt`、`PrepareStmt`
- `ReassignOwnedStmt`、`ReindexStmt`、`RemoveAggrStmt`、`RemoveFuncStmt`、`RemoveOperStmt`、`RenameStmt`、`RevokeStmt`、`RevokeRoleStmt`、`RuleStmt`、`SecLabelStmt`
- `SelectStmt`、`TransactionStmt`、`TruncateStmt`、`UnlistenStmt`、`UpdateStmt`、`VacuumStmt`、`VariableResetStmt`、`VariableSetStmt`、`VariableShowStmt`、`ViewStmt`
- 空语句分支
