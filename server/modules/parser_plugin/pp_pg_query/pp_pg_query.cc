/*
 * Copyright (c) 2023 MariaDB plc
 *
 * Use of this software is governed by the Business Source License included
 * in the LICENSE.TXT file and at www.mariadb.com/bsl11.
 *
 * Change Date: 2026-09-21
 *
 * On the date above, in accordance with the Business Source License, use
 * of this software will be governed by version 2 or later of the General
 * Public License.
 */

#include "pp_pg_query.hh"
#include <algorithm>
#include <maxsimd/canonical.hh>
#include <maxsimd/multistmt.hh>
#include <maxscale/buffer.hh>
#include <maxscale/modinfo.hh>
#include <maxscale/parser.hh>
#include "../../protocol/Postgres/pgparser.hh"
#include "pgutils.hh"
#include "pg_sys_catalog.hh"

using namespace std;
using mxs::Parser;
namespace sql = mxs::sql;

namespace
{

int32_t module_thread_init(void);
void module_thread_finish(void);

/*
 * this_thread
 */
thread_local struct
{
    uint32_t            options {0};
    uint64_t            server_version {0};
    Parser::SqlMode     sql_mode {Parser::SqlMode::DEFAULT}; // What sql_mode is used.
    uint64_t            version {0};
} this_thread;

/*
 * PgQueryInfo
 */
class PgQueryInfo : public GWBUF::ProtocolInfo
{
public:
    PgQueryInfo(string_view sql)
        : m_canonical(make_canonical(sql))
        , m_multi_stmt(maxsimd::is_multi_stmt(m_canonical))
    {
    }

    PgQueryInfo(const PgQueryInfo&) = delete;
    PgQueryInfo& operator=(const PgQueryInfo&) = delete;

    static PgQueryInfo* get(const Parser::Helper& helper,
                                     const GWBUF& query,
                                     uint32_t collect)
    {
        PgQueryInfo* pInfo = nullptr;

        if (!is_query_parsed(query, collect))
        {
            parse_query(helper, query, collect);
        }

        return static_cast<PgQueryInfo*>(query.get_protocol_info().get());
    }

    size_t size() const override
    {
        return sizeof(*this);
    }

    void analyze(string_view sql, uint32_t collect)
    {
        mxb_assert(m_canonical == make_canonical(sql));
        mxb_assert(m_collected == 0 || (~m_collected & collect) != 0);

        m_collect = collect;

        // See libpg_query/src/pg_query_parser.c:pg_query_parse

        MemoryContext context = pg_query_enter_memory_context();

        PgQueryInternalParsetreeAndError result = pg_query_raw_parse(string{sql}.c_str(), PG_QUERY_PARSE_DEFAULT);

        if (result.tree)
        {
            m_result = mxs::Parser::Result::PARSED;
            analyze(*result.tree);
        }
        else
        {
#if defined(MAXSCALE_DEVELOP)
            if (result.error)
            {
                MXB_WARNING("Parse error: '%s', SQL: %.*s",
                            result.error->message, (int)sql.length(), sql.data());

                pg_query_free_error(result.error);
            }
#endif
        }
        free(result.stderr_buffer);

        pg_query_exit_memory_context(context);

        m_collected |= collect;
    }

public:
    void analyze(const List& list)
    {
        for (Node* pNode : pgu::NodeList(&list))
        {
            analyze(*pNode);
        }

        // If needed, collect table names and function information using walker
        if ((m_collect & (Parser::COLLECT_TABLES | Parser::COLLECT_FUNCTIONS)) != 0)
        {
            for (Node* pNode : pgu::NodeList(&list))
            {
                walker_impl(pNode);
            }
        }
    }

    void analyze(const Node& x)
    {
        switch (x.type)
        {
            // Specific Information.
        case T_AlterObjectSchemaStmt:
            analyze(pgu::cast<const AlterObjectSchemaStmt&>(x));
            break;

        case T_AlterTableStmt:
            analyze(pgu::cast<const AlterTableStmt&>(x));
            break;

        case T_CreateRoleStmt:
            analyze(pgu::cast<const CreateRoleStmt&>(x));
            break;

        case T_CreateStmt:
            analyze(pgu::cast<const CreateStmt&>(x));
            break;

        case T_DropStmt:
            analyze(pgu::cast<const DropStmt&>(x));
            break;

        case T_RawStmt:
            analyze(pgu::cast<const RawStmt&>(x));
            break;

        case T_RenameStmt:
            analyze(pgu::cast<const RenameStmt&>(x));
            break;

        case T_SelectStmt:
            analyze(pgu::cast<const SelectStmt&>(x));
            break;

        case T_CreateTableAsStmt:
            analyze(pgu::cast<const CreateTableAsStmt&>(x));
            break;

            // Generic Information.
        case T_AlterCollationStmt:
        case T_AlterDatabaseRefreshCollStmt:
        case T_AlterDatabaseSetStmt:
        case T_AlterDatabaseStmt:
        case T_AlterDefaultPrivilegesStmt:
        case T_AlterDomainStmt:
        case T_AlterEnumStmt:
        case T_AlterEventTrigStmt:
        case T_AlterExtensionContentsStmt:
        case T_AlterExtensionStmt:
        case T_AlterFdwStmt:
        case T_AlterForeignServerStmt:
        case T_AlterFunctionStmt:
        case T_AlterObjectDependsStmt:
        case T_AlterOpFamilyStmt:
        case T_AlterOperatorStmt:
        case T_AlterOwnerStmt:
        case T_AlterPolicyStmt:
        case T_AlterPublicationStmt:
        case T_AlterRoleSetStmt:
        case T_AlterRoleStmt:
        case T_AlterSeqStmt:
        case T_AlterStatsStmt:
        case T_AlterSubscriptionStmt:
        case T_AlterSystemStmt:
        case T_AlterTSConfigurationStmt:
        case T_AlterTSDictionaryStmt:
        case T_AlterTableCmd:
        case T_AlterTableMoveAllStmt:
        case T_AlterTableSpaceOptionsStmt:
        case T_AlterTypeStmt:
        case T_AlterUserMappingStmt:
            m_type_mask |= sql::TYPE_WRITE;
            m_op = sql::OP_ALTER;
            break;

        case T_CompositeTypeStmt:
            m_type_mask |= sql::TYPE_WRITE;
            m_op = sql::OP_CREATE;
            break;

        case T_CreateAmStmt:
        case T_CreateCastStmt:
        case T_CreateConversionStmt:
        case T_CreateDomainStmt:
        case T_CreateEnumStmt:
        case T_CreateEventTrigStmt:
        case T_CreateExtensionStmt:
        case T_CreateFdwStmt:
        case T_CreateForeignServerStmt:
        case T_CreateForeignTableStmt:
        case T_CreateFunctionStmt:
        case T_CreateOpClassItem:
        case T_CreateOpClassStmt:
        case T_CreateOpFamilyStmt:
        case T_CreatePLangStmt:
        case T_CreatePolicyStmt:
        case T_CreatePublicationStmt:
        case T_CreateRangeStmt:
        case T_CreateReplicationSlotCmd:
        case T_CreateSchemaStmt:
        case T_CreateSeqStmt:
        case T_CreateStatsStmt:
        case T_CreateSubscriptionStmt:
        case T_CreateTableSpaceStmt:
        case T_CreateTransformStmt:
        case T_CreateTrigStmt:
        case T_CreateUserMappingStmt:
        case T_CreatedbStmt:
            m_type_mask |= sql::TYPE_WRITE;
            m_op = sql::OP_CREATE;
            break;

        case T_DefineStmt:
            m_type_mask |= sql::TYPE_WRITE;
            m_op = sql::OP_CREATE;
            break;

        case T_DropTableSpaceStmt:
        case T_DropUserMappingStmt:
        case T_DropRoleStmt:
        case T_DropdbStmt:
        case T_DropOwnedStmt:
        case T_DropSubscriptionStmt:
        case T_DropReplicationSlotCmd:
            m_type_mask |= sql::TYPE_WRITE;
            m_op = sql::OP_DROP;
            break;

        case T_IndexStmt:
            m_type_mask |= sql::TYPE_WRITE;
            m_op = sql::OP_CREATE;
            break;

        case T_RuleStmt:
            m_type_mask |= sql::TYPE_WRITE;
            m_op = sql::OP_CREATE;
            break;

        case T_ViewStmt:
            m_type_mask |= sql::TYPE_WRITE;
            m_op = sql::OP_CREATE;
            break;

        case T_GrantStmt:
            analyze(pgu::cast<const GrantStmt&>(x));
            break;

        case T_GrantRoleStmt:
            analyze(pgu::cast<const GrantRoleStmt&>(x));
            break;

        case T_InsertStmt:
            m_type_mask |= sql::TYPE_WRITE;
            m_op = sql::OP_INSERT;
            break;

        case T_UpdateStmt:
            m_type_mask |= sql::TYPE_WRITE;
            m_op = sql::OP_UPDATE;
            break;

        case T_DeleteStmt:
            m_type_mask |= sql::TYPE_WRITE;
            m_op = sql::OP_DELETE;
            break;

        case T_TransactionStmt:
            analyze(pgu::cast<const TransactionStmt&>(x));
            break;

        case T_MergeStmt:
            m_type_mask |= sql::TYPE_WRITE;
            m_op = sql::OP_UNDEFINED;
            break;

        case T_TruncateStmt:
            m_type_mask |= sql::TYPE_WRITE;
            m_op = sql::OP_TRUNCATE;
            break;

        case T_CallStmt:
            m_type_mask |= sql::TYPE_WRITE;
            m_op = sql::OP_CALL;
            break;

        case T_DoStmt:
            m_type_mask |= sql::TYPE_WRITE;
            m_op = sql::OP_CALL;
            break;

        case T_NotifyStmt:
            m_type_mask |= sql::TYPE_WRITE;
            m_op = sql::OP_UNDEFINED;
            break;

        case T_VacuumStmt:
            m_type_mask |= sql::TYPE_WRITE;
            m_op = sql::OP_UNDEFINED;
            break;

        case T_CheckPointStmt:
            m_type_mask |= sql::TYPE_WRITE;
            m_op = sql::OP_UNDEFINED;
            break;

        case T_ClusterStmt:
            m_type_mask |= sql::TYPE_WRITE;
            m_op = sql::OP_ALTER_TABLE;
            break;

        case T_ReindexStmt:
            m_type_mask |= sql::TYPE_WRITE;
            m_op = sql::OP_ALTER;
            break;

        case T_RefreshMatViewStmt:
            m_type_mask |= sql::TYPE_WRITE;
            m_op = sql::OP_ALTER_TABLE;
            break;

        case T_LoadStmt:
            m_type_mask |= sql::TYPE_WRITE;
            m_op = sql::OP_LOAD;
            break;

        case T_LockStmt:
            m_type_mask |= sql::TYPE_WRITE;
            m_op = sql::OP_UNDEFINED;
            break;

        case T_VariableSetStmt:
            analyze(pgu::cast<const VariableSetStmt&>(x));
            break;

        case T_ConstraintsSetStmt:
            m_type_mask |= sql::TYPE_SESSION_WRITE;
            m_op = sql::OP_SET;
            break;

        case T_DiscardStmt:
            m_type_mask |= sql::TYPE_SESSION_WRITE;
            m_op = sql::OP_SET;
            break;

        case T_ListenStmt:
            m_type_mask |= sql::TYPE_SESSION_WRITE;
            m_op = sql::OP_UNDEFINED;
            break;

        case T_UnlistenStmt:
            m_type_mask |= sql::TYPE_SESSION_WRITE;
            m_op = sql::OP_UNDEFINED;
            break;

        case T_PrepareStmt:
            m_type_mask |= (sql::TYPE_SESSION_WRITE | sql::TYPE_PREPARE_NAMED_STMT);
            m_op = sql::OP_UNDEFINED;
            break;

        case T_DeallocateStmt:
            m_type_mask |= (sql::TYPE_SESSION_WRITE | sql::TYPE_DEALLOC_PREPARE);
            m_op = sql::OP_UNDEFINED;
            break;

        case T_DeclareCursorStmt:
            m_type_mask |= (sql::TYPE_SESSION_WRITE | sql::TYPE_READ);
            m_op = sql::OP_SELECT;
            break;

        case T_FetchStmt:
            analyze(pgu::cast<const FetchStmt&>(x));
            break;

        case T_ClosePortalStmt:
            m_type_mask |= sql::TYPE_SESSION_WRITE;
            m_op = sql::OP_UNDEFINED;
            break;

        case T_VariableShowStmt:
            m_type_mask |= sql::TYPE_READ;
            m_op = sql::OP_SHOW;
            break;

        case T_ExplainStmt:
            analyze(pgu::cast<const ExplainStmt&>(x));
            break;

        case T_CopyStmt:
            analyze(pgu::cast<const CopyStmt&>(x));
            break;

        case T_CommentStmt:
        case T_SecLabelStmt:
        case T_ReassignOwnedStmt:
        case T_ImportForeignSchemaStmt:
            m_type_mask |= sql::TYPE_WRITE;
            m_op = sql::OP_ALTER;
            break;

        case T_ExecuteStmt:
            m_type_mask |= sql::TYPE_EXEC_STMT;
            m_op = sql::OP_EXECUTE;
            break;

        default:
            nhy_assert();
        }
    }

    void analyze(const AlterObjectSchemaStmt& x)
    {
        m_type_mask |= sql::TYPE_WRITE;

        if (x.objectType == OBJECT_TABLE)
        {
            m_op = sql::OP_ALTER_TABLE;
        }
        else
        {
            m_op = sql::OP_ALTER;
        }
    }

    void analyze(const AlterTableStmt& x)
    {
        m_type_mask |= sql::TYPE_WRITE;
        m_op = sql::OP_ALTER_TABLE;
    }

    void analyze(const CreateRoleStmt& x)
    {
        m_type_mask |= sql::TYPE_WRITE;

        switch (x.stmt_type)
        {
        case ROLESTMT_USER:
            m_op = sql::OP_CREATE_USER;
            break;

        case ROLESTMT_ROLE:
            m_op = sql::OP_CREATE_ROLE;
            break;

        default:
            mxb_assert(!true);
            [[fallthrough]];
        case ROLESTMT_GROUP:
            m_op = sql::OP_CREATE;
        }
    }

    void analyze(const CreateStmt& x)
    {
        m_type_mask |= sql::TYPE_WRITE;
        m_op = sql::OP_CREATE_TABLE;

        if (x.relation->relpersistence == RELPERSISTENCE_TEMP)
        {
            m_type_mask |= sql::TYPE_CREATE_TMP_TABLE;
        }
    }

    void analyze(const CreateTableAsStmt& x)
    {
        m_type_mask |= sql::TYPE_WRITE;
        m_op = sql::OP_CREATE_TABLE;

        if (x.into && x.into->rel && x.into->rel->relpersistence == RELPERSISTENCE_TEMP)
        {
            m_type_mask |= sql::TYPE_CREATE_TMP_TABLE;
        }
    }

    void analyze(const DropStmt& x)
    {
        m_type_mask |= sql::TYPE_WRITE;

        if (x.removeType == OBJECT_TABLE)
        {
            m_op = sql::OP_DROP_TABLE;
        }
        else
        {
            m_op = sql::OP_DROP;
        }
    }

    void analyze(const RawStmt& x)
    {
        analyze(*x.stmt);
    }

    void analyze(const RenameStmt& x)
    {
        m_type_mask |= sql::TYPE_WRITE;

        if (x.renameType == OBJECT_TABLE
            || x.renameType == OBJECT_TABCONSTRAINT
            || (x.renameType == OBJECT_COLUMN && x.relationType == OBJECT_TABLE))
        {
            m_op = sql::OP_ALTER_TABLE;
        }
        else
        {
            m_op = sql::OP_ALTER;
        }
    }

    void analyze(const SelectStmt& x)
    {
        // SELECT INTO creates a new table
        if (x.intoClause)
        {
            m_type_mask |= sql::TYPE_WRITE;
            m_op = sql::OP_CREATE_TABLE;

            if (x.intoClause->rel && x.intoClause->rel->relpersistence == RELPERSISTENCE_TEMP)
            {
                m_type_mask |= sql::TYPE_CREATE_TMP_TABLE;
            }
        }
        else
        {
            m_type_mask |= sql::TYPE_READ;
            m_op = sql::OP_SELECT;
        }

        // SELECT with FOR UPDATE/SHARE/NO KEY UPDATE/KEY SHARE is a write query
        if (x.lockingClause)
        {
            m_type_mask |= sql::TYPE_WRITE;
        }

        // Modifying CTEs (INSERT/UPDATE/DELETE in WITH clause) make it a write query
        if (x.withClause)
        {
            for (Node* pNode : pgu::NodeList(x.withClause->ctes))
            {
                if (const CommonTableExpr* pCte = pgu::cast<const CommonTableExpr*>(pNode))
                {
                    if (pCte->ctequery)
                    {
                        switch (pCte->ctequery->type)
                        {
                        case T_InsertStmt:
                        case T_UpdateStmt:
                        case T_DeleteStmt:
                            m_type_mask |= sql::TYPE_WRITE;
                            break;

                        default:
                            break;
                        }
                    }
                }
            }
        }
    }

    void analyze(const GrantStmt& x)
    {
        m_type_mask |= sql::TYPE_WRITE;
        m_op = x.is_grant ? sql::OP_GRANT : sql::OP_REVOKE;
    }

    void analyze(const GrantRoleStmt& x)
    {
        m_type_mask |= sql::TYPE_WRITE;
        m_op = x.is_grant ? sql::OP_GRANT : sql::OP_REVOKE;
    }

    uint32_t get_transaction_type(const TransactionStmt& x)
    {
        uint32_t type_mask = 0;

        if (x.options)
        {
            for (Node* pNode : pgu::NodeList(x.options))
            {
                if (const DefElem* pDef_elem = pgu::cast<const DefElem*>(pNode))
                {
                    if (pDef_elem->defname && strcmp(pDef_elem->defname, "transaction_read_only") == 0)
                    {
                        if (const A_Const* pA_const = pgu::cast<const A_Const*>(pDef_elem->arg))
                        {
                            if (pgu::is_truthy(*pA_const))
                            {
                                type_mask |= sql::TYPE_READ;
                            }
                            else
                            {
                                type_mask |= sql::TYPE_WRITE;
                            }
                        }
                    }
                }
            }
        }

        return type_mask;
    }

    void analyze(const TransactionStmt& x)
    {
        switch (x.kind)
        {
        case TRANS_STMT_BEGIN:
            m_type_mask |= (sql::TYPE_BEGIN_TRX | get_transaction_type(x));
            break;

        case TRANS_STMT_COMMIT:
            m_type_mask |= sql::TYPE_COMMIT;
            if (x.chain)
            {
                m_type_mask |= sql::TYPE_BEGIN_TRX;
            }
            break;

        case TRANS_STMT_ROLLBACK:
            m_type_mask |= sql::TYPE_ROLLBACK;
            if (x.chain)
            {
                m_type_mask |= sql::TYPE_BEGIN_TRX;
            }
            break;

        case TRANS_STMT_START:
            m_type_mask |= (sql::TYPE_BEGIN_TRX | get_transaction_type(x));
            break;

        case TRANS_STMT_SAVEPOINT:
        case TRANS_STMT_RELEASE:
        case TRANS_STMT_ROLLBACK_TO:
            m_type_mask |= sql::TYPE_SESSION_WRITE;
            break;

        case TRANS_STMT_PREPARE:
        case TRANS_STMT_COMMIT_PREPARED:
        case TRANS_STMT_ROLLBACK_PREPARED:
            m_type_mask |= sql::TYPE_WRITE;
            break;

        default:
            mxb_assert(!true);
            break;
        }
    }

    uint32_t get_transaction_type_from_setstmt(const VariableSetStmt& x)
    {
        uint32_t type_mask = 0;

        if (x.args)
        {
            for (Node* pNode : pgu::NodeList(x.args))
            {
                if (const DefElem* pDef_elem = pgu::cast<const DefElem*>(pNode))
                {
                    if (pDef_elem->defname && strcmp(pDef_elem->defname, "transaction_read_only") == 0)
                    {
                        if (const A_Const* pA_const = pgu::cast<const A_Const*>(pDef_elem->arg))
                        {
                            if (pgu::is_truthy(*pA_const))
                            {
                                type_mask |= sql::TYPE_READ;
                            }
                            else
                            {
                                type_mask |= sql::TYPE_WRITE;
                            }
                        }
                    }
                }
            }
        }

        return type_mask;
    }

    void analyze(const VariableSetStmt& x)
    {
        if (x.kind == VAR_SET_MULTI && x.name)
        {
            if (strcasecmp(x.name, "transaction") == 0)
            {
                m_type_mask |= (sql::TYPE_NEXT_TRX | get_transaction_type_from_setstmt(x));
                m_op = sql::OP_SET_TRANSACTION;
            }
            else if (strcasecmp(x.name, "session characteristics") == 0)
            {
                m_type_mask |= (sql::TYPE_SESSION_WRITE | get_transaction_type_from_setstmt(x));
                m_op = sql::OP_SET_TRANSACTION;
            }
            else
            {
                m_type_mask |= sql::TYPE_SESSION_WRITE;
                m_op = sql::OP_SET;
            }
        }
        else
        {
            m_type_mask |= sql::TYPE_SESSION_WRITE;
            m_op = sql::OP_SET;
        }
    }

    void analyze(const CopyStmt& x)
    {
        if (x.is_from)
        {
            m_type_mask |= sql::TYPE_WRITE;
            m_op = sql::OP_LOAD;
        }
        else
        {
            m_type_mask |= sql::TYPE_READ;
            m_op = sql::OP_SELECT;
        }
    }

    bool explain_has_analyze(const ExplainStmt& x)
    {
        if (x.options)
        {
            for (Node* pNode : pgu::NodeList(x.options))
            {
                if (const DefElem* pDef_elem = pgu::cast<const DefElem*>(pNode))
                {
                    if (pDef_elem->defname && strcmp(pDef_elem->defname, "analyze") == 0)
                    {
                        if (pDef_elem->arg)
                        {
                            if (const A_Const* pA_const = pgu::cast<const A_Const*>(pDef_elem->arg))
                            {
                                return pgu::is_truthy(*pA_const);
                            }
                        }
                        // If arg is null, the option is present without a value (treated as true)
                        return true;
                    }
                }
            }
        }
        return false;
    }

    void analyze(const ExplainStmt& x)
    {
        if (explain_has_analyze(x))
        {
            // EXPLAIN ANALYZE executes the sub-statement, inherit its type
            if (x.query)
            {
                analyze(*x.query);
            }
            m_op = sql::OP_EXPLAIN;
        }
        else
        {
            m_type_mask |= sql::TYPE_READ;
            m_op = sql::OP_EXPLAIN;
        }
    }

    void analyze(const FetchStmt& x)
    {
        if (x.ismove)
        {
            m_type_mask |= sql::TYPE_SESSION_WRITE;
            m_op = sql::OP_UNDEFINED;
        }
        else
        {
            m_type_mask |= (sql::TYPE_SESSION_WRITE | sql::TYPE_READ);
            m_op = sql::OP_SELECT;
        }
    }

    Parser::Result result() const
    {
        return m_result;
    }

    string_view get_canonical() const
    {
        return m_canonical;
    }

    Parser::DatabaseNames get_database_names() const
    {
        MXB_ERROR("Not implemented yet: %s", __func__);
        return Parser::DatabaseNames {};
    }

    void get_field_info(const Parser::FieldInfo** ppInfos, size_t* pnInfos) const
    {
        MXB_ERROR("Not implemented yet: %s", __func__);
        *ppInfos = nullptr;
        *pnInfos = 0;
    }

    void get_function_info(const Parser::FunctionInfo** ppInfos, size_t* pnInfos) const
    {
        *ppInfos = m_function_infos.empty() ? nullptr : &m_function_infos[0];
        *pnInfos = m_function_infos.size();
    }

    Parser::KillInfo get_kill_info() const
    {
        MXB_ERROR("Not implemented yet: %s", __func__);
        return Parser::KillInfo {};
    }

    mxs::sql::OpCode get_operation() const
    {
        return m_op;
    }

    GWBUF* get_preparable_stmt() const
    {
        MXB_ERROR("Not implemented yet: %s", __func__);
        return nullptr;
    }

    string_view get_prepare_name() const
    {
        MXB_ERROR("Not implemented yet: %s", __func__);
        return string_view {};
    }

    Parser::TableNames get_table_names() const
    {
        return m_table_names;
    }

    Parser::StmtResult get_stmt_result() const
    {
        return Parser::StmtResult { m_result, m_type_mask, m_op };
    }

    uint32_t get_trx_type_mask() const
    {
        MXB_ERROR("Not implemented yet: %s", __func__);
        return 0;
    }

    uint32_t get_type_mask() const
    {
        return m_type_mask;
    }

    bool relates_to_previous(const GWBUF& packet) const
    {
        // TODO: There is no FOUND_ROWS() function in Postgres that in the MariaDB
        // TODO: parser triggers true. But is there something else?
        return false;
    }

    bool is_multi_stmt(const GWBUF& packet) const
    {
        return m_multi_stmt;
    }

private:
    static string make_canonical(string_view sql)
    {
        string s(sql);

        maxsimd::get_canonical(&s);

        return s;
    }

    // Walker implementation - statement-level entry points
    void walker_impl(Node* node)
    {
        if (!node)
        {
            return;
        }

        switch (node->type)
        {
        case T_RawStmt:
            {
                auto* raw = reinterpret_cast<RawStmt*>(node);
                if (raw->stmt)
                {
                    walker_impl(raw->stmt);
                }
            }
            break;

        case T_SelectStmt:
            walk_select_stmt(reinterpret_cast<SelectStmt*>(node));
            break;

        case T_InsertStmt:
            walk_insert_stmt(reinterpret_cast<InsertStmt*>(node));
            break;

        case T_UpdateStmt:
            walk_update_stmt(reinterpret_cast<UpdateStmt*>(node));
            break;

        case T_DeleteStmt:
            walk_delete_stmt(reinterpret_cast<DeleteStmt*>(node));
            break;

        case T_CreateStmt:
            walk_create_stmt(reinterpret_cast<CreateStmt*>(node));
            break;

        case T_CreateTableAsStmt:
            walk_create_table_as_stmt(reinterpret_cast<CreateTableAsStmt*>(node));
            break;

        case T_DropStmt:
            walk_drop_stmt(reinterpret_cast<DropStmt*>(node));
            break;

        default:
            // For other node types, try to walk expressions
            walk_expression(node);
            break;
        }
    }

    void walk_select_stmt(SelectStmt* stmt)
    {
        if (!stmt)
        {
            return;
        }

        // fromClause contains RangeVar nodes (tables)
        if (stmt->fromClause)
        {
            for (Node* n : pgu::NodeList(stmt->fromClause))
            {
                walk_expression(n);
            }
        }

        // targetList contains expressions (may include FuncCall)
        if (stmt->targetList)
        {
            for (Node* n : pgu::NodeList(stmt->targetList))
            {
                walk_expression(n);
            }
        }

        // whereClause
        if (stmt->whereClause)
        {
            walk_expression(stmt->whereClause);
        }

        // groupClause
        if (stmt->groupClause)
        {
            for (Node* n : pgu::NodeList(stmt->groupClause))
            {
                walk_expression(n);
            }
        }

        // havingClause
        if (stmt->havingClause)
        {
            walk_expression(stmt->havingClause);
        }

        // sortClause
        if (stmt->sortClause)
        {
            for (Node* n : pgu::NodeList(stmt->sortClause))
            {
                walk_expression(n);
            }
        }

        // limitOffset/limitCount
        if (stmt->limitOffset)
        {
            walk_expression(stmt->limitOffset);
        }
        if (stmt->limitCount)
        {
            walk_expression(stmt->limitCount);
        }

        // larg and rarg for set operations (UNION, INTERSECT, EXCEPT)
        if (stmt->larg)
        {
            walker_impl(reinterpret_cast<Node*>(stmt->larg));
        }
        if (stmt->rarg)
        {
            walker_impl(reinterpret_cast<Node*>(stmt->rarg));
        }

        // withClause - CTEs may contain subqueries with table/function references
        if (stmt->withClause)
        {
            for (Node* n : pgu::NodeList(stmt->withClause->ctes))
            {
                if (auto* cte = reinterpret_cast<CommonTableExpr*>(n))
                {
                    if (cte->ctequery)
                    {
                        walker_impl(cte->ctequery);
                    }
                }
            }
        }

        // lockingClause - locked relations (FOR UPDATE/SHARE)
        if (stmt->lockingClause)
        {
            for (Node* n : pgu::NodeList(stmt->lockingClause))
            {
                if (auto* lock = reinterpret_cast<LockingClause*>(n))
                {
                    if (lock->lockedRels)
                    {
                        for (Node* rel : pgu::NodeList(lock->lockedRels))
                        {
                            walk_expression(rel);
                        }
                    }
                }
            }
        }
    }

    // Walk expression nodes (used by SELECT, INSERT, UPDATE, DELETE)
    void walk_expression(Node* node)
    {
        if (!node)
        {
            return;
        }

        switch (node->type)
        {
        case T_RangeVar:
            {
                auto* tab = reinterpret_cast<RangeVar*>(node);
                update_table_name(tab->schemaname, tab->relname);
            }
            break;

        case T_FuncCall:
            {
                auto* func = reinterpret_cast<FuncCall*>(node);
                update_func_name_from_func_call(func);
                // Walk function arguments
                if (func->args)
                {
                    for (Node* n : pgu::NodeList(func->args))
                    {
                        walk_expression(n);
                    }
                }
            }
            break;

        case T_ResTarget:
            {
                auto* rt = reinterpret_cast<ResTarget*>(node);
                if (rt->val)
                {
                    walk_expression(rt->val);
                }
            }
            break;

        case T_A_Expr:
            {
                auto* expr = reinterpret_cast<A_Expr*>(node);
                if (expr->lexpr)
                {
                    walk_expression(expr->lexpr);
                }
                if (expr->rexpr)
                {
                    walk_expression(expr->rexpr);
                }
            }
            break;

        case T_ColumnRef:
            // ColumnRef doesn't contain table/function info
            break;

        case T_A_Const:
            // Constants don't contain table/function info
            break;

        case T_SelectStmt:
            walk_select_stmt(reinterpret_cast<SelectStmt*>(node));
            break;

        case T_JoinExpr:
            {
                auto* join = reinterpret_cast<JoinExpr*>(node);
                if (join->larg)
                {
                    walk_expression(join->larg);
                }
                if (join->rarg)
                {
                    walk_expression(join->rarg);
                }
                if (join->quals)
                {
                    walk_expression(join->quals);
                }
            }
            break;

        case T_SortBy:
            {
                auto* sort = reinterpret_cast<SortBy*>(node);
                if (sort->node)
                {
                    walk_expression(sort->node);
                }
            }
            break;

        case T_BoolExpr:
            {
                auto* bexpr = reinterpret_cast<BoolExpr*>(node);
                if (bexpr->args)
                {
                    for (Node* n : pgu::NodeList(bexpr->args))
                    {
                        walk_expression(n);
                    }
                }
            }
            break;

        case T_TypeCast:
            {
                auto* tc = reinterpret_cast<TypeCast*>(node);
                if (tc->arg)
                {
                    walk_expression(tc->arg);
                }
            }
            break;

        case T_TypeName:
            // Type names don't contain table/function info
            break;

        default:
            // For unknown node types, log and skip
            MXB_WARNING("walk_expression: unhandled node type %d", node->type);
            break;
        }
    }

    void walk_insert_stmt(InsertStmt* stmt)
    {
        if (!stmt)
        {
            return;
        }

        // relation is the target table
        if (stmt->relation)
        {
            update_table_name(stmt->relation->schemaname, stmt->relation->relname);
        }

        // selectStmt is the source (could be SELECT or VALUES)
        if (stmt->selectStmt)
        {
            walker_impl(stmt->selectStmt);
        }

        // returningList
        if (stmt->returningList)
        {
            for (Node* n : pgu::NodeList(stmt->returningList))
            {
                walk_expression(n);
            }
        }
    }

    void walk_update_stmt(UpdateStmt* stmt)
    {
        if (!stmt)
        {
            return;
        }

        // relation is the target table
        if (stmt->relation)
        {
            update_table_name(stmt->relation->schemaname, stmt->relation->relname);
        }

        // fromClause contains additional tables
        if (stmt->fromClause)
        {
            for (Node* n : pgu::NodeList(stmt->fromClause))
            {
                walk_expression(n);
            }
        }

        // targetList contains ResTarget nodes (may include FuncCall)
        if (stmt->targetList)
        {
            for (Node* n : pgu::NodeList(stmt->targetList))
            {
                walk_expression(n);
            }
        }

        // whereClause
        if (stmt->whereClause)
        {
            walk_expression(stmt->whereClause);
        }

        // returningList
        if (stmt->returningList)
        {
            for (Node* n : pgu::NodeList(stmt->returningList))
            {
                walk_expression(n);
            }
        }
    }

    void walk_delete_stmt(DeleteStmt* stmt)
    {
        if (!stmt)
        {
            return;
        }

        // relation is the target table
        if (stmt->relation)
        {
            update_table_name(stmt->relation->schemaname, stmt->relation->relname);
        }

        // usingClause contains additional tables
        if (stmt->usingClause)
        {
            for (Node* n : pgu::NodeList(stmt->usingClause))
            {
                walk_expression(n);
            }
        }

        // whereClause
        if (stmt->whereClause)
        {
            walk_expression(stmt->whereClause);
        }

        // returningList
        if (stmt->returningList)
        {
            for (Node* n : pgu::NodeList(stmt->returningList))
            {
                walk_expression(n);
            }
        }
    }

    void walk_create_stmt(CreateStmt* stmt)
    {
        if (!stmt)
        {
            return;
        }

        // relation is the table being created
        if (stmt->relation)
        {
            update_table_name(stmt->relation->schemaname, stmt->relation->relname);
        }
    }

    void walk_create_table_as_stmt(CreateTableAsStmt* stmt)
    {
        if (!stmt)
        {
            return;
        }

        // relation is the table being created
        if (stmt->into && stmt->into->rel)
        {
            update_table_name(stmt->into->rel->schemaname, stmt->into->rel->relname);
        }

        // query is the source SELECT
        if (stmt->query)
        {
            walker_impl(stmt->query);
        }
    }

    void walk_drop_stmt(DropStmt* stmt)
    {
        if (!stmt || !stmt->objects)
        {
            return;
        }

        // Only collect table-like objects (tables, views, matviews, foreign tables, sequences)
        switch (stmt->removeType)
        {
        case OBJECT_TABLE:
        case OBJECT_VIEW:
        case OBJECT_MATVIEW:
        case OBJECT_FOREIGN_TABLE:
        case OBJECT_SEQUENCE:
            break;

        default:
            return;
        }

        for (Node* node : pgu::NodeList(stmt->objects))
        {
            if (!node)
            {
                continue;
            }

            if (IsA(node, RangeVar))
            {
                auto* rv = reinterpret_cast<RangeVar*>(node);
                update_table_name(rv->schemaname, rv->relname);
            }
            else if (IsA(node, List))
            {
                // For some object types, objects is a list of string lists
                auto* name_list = reinterpret_cast<List*>(node);
                Node* last = nullptr;
                for (Node* n : pgu::NodeList(name_list))
                {
                    last = n;
                }
                if (last && IsA(last, String))
                {
                    char* name = strVal(last);
                    update_table_name(nullptr, name);
                }
            }
        }
    }

    void update_table_name(const char* schemaname, const char* relname)
    {
        if (!relname)
        {
            return;
        }

        string_view db = schemaname ? get_string_view(schemaname) : string_view{};
        string_view table = get_string_view(relname);

        // Check if already exists
        auto it = std::find_if(m_table_names.begin(), m_table_names.end(),
                               [&](const Parser::TableName& tn) {
                                   return tn.db == db && tn.table == table;
                               });

        if (it == m_table_names.end())
        {
            Parser::TableName tn;
            tn.db = db;
            tn.table = table;
            m_table_names.push_back(tn);
        }

        // Check if this is a system table
        // All queries involving system tables should be routed to master
        if (pg_sys_catalog::is_system_table(relname))
        {
            m_type_mask |= sql::TYPE_WRITE;
        }
    }

    void update_func_name_from_func_call(FuncCall* func)
    {
        if (!func || !func->funcname || list_length(func->funcname) == 0)
        {
            return;
        }

        // funcname is a list of Value/String nodes
        // For "schema.func", it contains [schema, func]
        // For "func", it contains [func]
        Node* last_name_node = nullptr;

        // Get the last element which is the actual function name
        for (Node* pNode : pgu::NodeList(func->funcname))
        {
            last_name_node = pNode;
        }

        if (last_name_node && IsA(last_name_node, String))
        {
            char* funcname = strVal(last_name_node);
            update_func_name(funcname);
        }
    }

    void update_func_name(const char* funcname)
    {
        if (!funcname)
        {
            return;
        }

        string_view name = get_string_view(funcname);

        // Check if already exists
        auto it = std::find_if(m_function_infos.begin(), m_function_infos.end(),
                               [&](const Parser::FunctionInfo& fi) {
                                   return fi.name == name;
                               });

        if (it == m_function_infos.end())
        {
            Parser::FunctionInfo fi;
            fi.name = name;
            fi.fields = nullptr;
            fi.n_fields = 0;
            m_function_infos.push_back(fi);
        }

        // Check if this is a write operation function
        // Blacklist approach: only known write functions cause routing to master
        if (pg_sys_catalog::is_write_function(funcname))
        {
            m_type_mask |= sql::TYPE_WRITE;
        }
    }

    string_view get_string_view(const char* needle)
    {
        size_t n = strlen(needle);

        // First try to find in canonical (case-sensitive)
        auto pos = m_canonical.find(needle);
        if (pos != string::npos)
        {
            return string_view(m_canonical.data() + pos, n);
        }

        // Try case-insensitive search
        const char* pMatch = strcasestr(m_canonical.c_str(), needle);
        if (pMatch)
        {
            return string_view(pMatch, n);
        }

        // Check scratch buffers
        string_view needle_sv(needle, n);
        for (const auto& buf : m_scratch_buffers)
        {
            if (string_view(buf.data(), buf.size()) == needle_sv)
            {
                return string_view(buf.data(), n);
            }
        }

        // Add to scratch buffer
        m_scratch_buffers.emplace_back(needle, needle + n);
        return string_view(m_scratch_buffers.back().data(), n);
    }

    static bool is_query_parsed(const GWBUF& query, uint32_t collect)
    {
        bool rv = false;

        auto* pInfo = static_cast<PgQueryInfo*>(query.get_protocol_info().get());

        if (pInfo)
        {
            if ((~pInfo->m_collected & collect) != 0)
            {
                // The statement has been parsed once, but the needed information
                // was not collected at that time.
            }
            else
            {
                rv = true;
            }
        }

        return rv;
    }

    static void parse_query(const Parser::Helper& helper, const GWBUF& query, uint32_t collect)
    {
        mxb_assert(!is_query_parsed(query, collect));

        string_view sql = helper.get_sql(query);

        PgQueryInfo* pInfo = static_cast<PgQueryInfo*>(query.get_protocol_info().get());
        if (pInfo)
        {
            mxb_assert((~pInfo->m_collect & collect) != 0);
            mxb_assert((~pInfo->m_collected & collect) != 0);

            // If we get here, then the statement has been parsed once, but
            // not all needed was collected. Now we turn on all blinkenlichts to
            // ensure that a statement is parsed at most twice.
            collect = Parser::COLLECT_ALL;
        }
        else
        {
            auto sInfo = make_unique<PgQueryInfo>(sql);
            pInfo = sInfo.get();

            const_cast<GWBUF&>(query).set_protocol_info(move(sInfo));
        }

        pInfo->analyze(sql, collect);

        if (pInfo->m_type_mask & (mxs::sql::TYPE_ENABLE_AUTOCOMMIT | mxs::sql::TYPE_DISABLE_AUTOCOMMIT))
        {
            pInfo->set_cacheable(false);
        }
    }

    string         m_canonical;
    Parser::Result m_result     {Parser::Result::INVALID};
    uint32_t       m_type_mask  {0};
    sql::OpCode    m_op         {sql::OP_UNDEFINED};
    int32_t        m_collected  {0};
    int32_t        m_collect    {0};
    bool           m_multi_stmt {false};
    vector<Parser::TableName>    m_table_names;
    vector<string_view>          m_database_names;
    vector<Parser::FunctionInfo> m_function_infos;
    vector<vector<char>>         m_scratch_buffers;
};

/*
 * PgQueryParser
 */
class PgQueryParser : public mxs::Parser
{
public:
    using Info = PgQueryInfo;

    PgQueryParser(const mxs::ParserPlugin* pPlugin, const Helper* pHelper)
        : Parser(pPlugin, pHelper)
    {
    }

    Result parse(const GWBUF& query, uint32_t collect) const override
    {
        return get_info(query, collect)->result();
    }

    string_view get_canonical(const GWBUF& query) const override
    {
        return get_info(query)->get_canonical();
    }

    mxs::Parser::DatabaseNames get_database_names(const GWBUF& query) const override
    {
        return get_info(query, Parser::COLLECT_DATABASES)->get_database_names();
    }

    void get_field_info(const GWBUF& query,
                        const FieldInfo** ppInfos,
                        size_t* pnInfos) const override
    {
        get_info(query, Parser::COLLECT_FIELDS)->get_field_info(ppInfos, pnInfos);
    }

    void get_function_info(const GWBUF& query,
                           const FunctionInfo** ppInfos,
                           size_t* pnInfos) const override
    {
        get_info(query, Parser::COLLECT_FUNCTIONS)->get_function_info(ppInfos, pnInfos);
    }

    mxs::Parser::KillInfo get_kill_info(const GWBUF& query) const override
    {
        return get_info(query)->get_kill_info();
    }

    mxs::sql::OpCode get_operation(const GWBUF& query) const override
    {
        return get_info(query)->get_operation();
    }

    uint32_t get_options() const override
    {
        return this_thread.options;
    }

    GWBUF* get_preparable_stmt(const GWBUF& query) const override
    {
        return get_info(query)->get_preparable_stmt();
    }

    string_view get_prepare_name(const GWBUF& query) const override
    {
        return get_info(query)->get_prepare_name();
    }

    uint64_t get_server_version() const override
    {
        return this_thread.version;
    }

    mxs::Parser::SqlMode get_sql_mode() const override
    {
        return this_thread.sql_mode;
    }

    mxs::Parser::TableNames get_table_names(const GWBUF& query) const override
    {
        return get_info(query, Parser::COLLECT_TABLES)->get_table_names();
    }

    uint32_t get_trx_type_mask(const GWBUF& query) const override
    {
        return get_info(query)->get_trx_type_mask();
    }

    uint32_t get_type_mask(const GWBUF& query) const override
    {
        // Request table and function collection to enable system table and
        // write function detection for routing decisions
        return get_info(query, Parser::COLLECT_TABLES | Parser::COLLECT_FUNCTIONS)->get_type_mask();
    }

    bool relates_to_previous(const GWBUF& query) const override
    {
        return get_info(query)->relates_to_previous(query);
    }

    bool is_multi_stmt(const GWBUF& query) const override
    {
        return get_info(query)->is_multi_stmt(query);
    }

    QueryInfo get_query_info(const GWBUF& stmt) const override
    {
        mxb_assert(!true);
        return QueryInfo{};
    }

    bool set_options(uint32_t options) override
    {
        bool rv = false;

        if ((options & ~Parser::OPTION_MASK) == 0)
        {
            this_thread.options = options;
            rv = true;
        }
        else
        {
            mxb_assert(!true);
        }

        return rv;
    }

    void set_sql_mode(SqlMode sql_mode) override
    {
        switch (sql_mode)
        {
        case Parser::SqlMode::DEFAULT:
            this_thread.sql_mode = sql_mode;
            break;

        case Parser::SqlMode::ORACLE:
            this_thread.sql_mode = sql_mode;
            break;

        default:
            mxb_assert(!true);
        }
    }

    void set_server_version(uint64_t version) override
    {
        this_thread.server_version = version;
    }

private:
    PgQueryInfo* get_info(const GWBUF& query, uint32_t collect_extra = 0) const
    {
        uint32_t collect = Parser::COLLECT_ESSENTIALS | collect_extra;

        return PgQueryInfo::get(m_helper, query, collect);
    }
};

/*
 * PgQueryParserPlugin
 */
class PgQueryParserPlugin : public mxs::ParserPlugin
{
public:
    bool setup(Parser::SqlMode sql_mode) override;

    bool thread_init(void) const override
    {
        return module_thread_init() == 0;
    }

    void thread_end(void) const override
    {
        module_thread_finish();
    }

    const Parser::Helper& default_helper() const override
    {
        return PgParser::Helper::get();
    }

    bool get_current_stmt(const char** ppStmt, size_t* pLen) const override
    {
        *ppStmt = nullptr;
        *pLen = 0;
        return false;
    }

    Parser::StmtResult get_stmt_result(const GWBUF::ProtocolInfo* pInfo) const override
    {
        return static_cast<const PgQueryInfo*>(pInfo)->get_stmt_result();
    }

    string_view get_canonical(const GWBUF::ProtocolInfo* pInfo) const override
    {
        return static_cast<const PgQueryInfo*>(pInfo)->get_canonical();
    }

    unique_ptr<Parser> create_parser(const Parser::Helper* pHelper) const override
    {
        return make_unique<PgQueryParser>(this, pHelper);
    }
};

/*
 * this_unit
 */
struct
{
    bool                initialized {false};
    Parser::SqlMode     sql_mode {Parser::SqlMode::DEFAULT};
    PgQueryParserPlugin parser_plugin;
} this_unit;

bool PgQueryParserPlugin::setup(Parser::SqlMode sql_mode)
{
    this_unit.sql_mode = sql_mode;
    return true;
}

int32_t module_process_init(void)
{
    mxb_assert(!this_unit.initialized);

    pg_sys_catalog::init();

    this_unit.initialized = true;

    return 0;
}

void module_process_finish(void)
{
    mxb_assert(this_unit.initialized);

    pg_sys_catalog::finish();

    this_unit.initialized = false;
}

int32_t module_thread_init(void)
{
    this_thread.sql_mode = this_unit.sql_mode;
    return 0;
}

void module_thread_finish(void)
{
}

}

extern "C"
{
// To make it easy to get hold of the plugin when linking statically to the library.
mxs::ParserPlugin* mxs_get_parser_plugin()
{
    return &this_unit.parser_plugin;
}
}

/**
 * EXPORTS
 */

extern "C"
{

MXS_MODULE* MXS_CREATE_MODULE()
{

    static MXS_MODULE info =
    {
        mxs::MODULE_INFO_VERSION,
        MXB_MODULE_NAME,
        mxs::ModuleType::PARSER,
        mxs::ModuleStatus::GA,
        MXS_PARSER_VERSION,
        "Postgres SQL parser using libpg_query.",
        "V1.0.0",
        MXS_NO_MODULE_CAPABILITIES,
        &this_unit.parser_plugin,
        module_process_init,
        module_process_finish,
        module_thread_init,
        module_thread_finish,
    };

    return &info;
}
}
