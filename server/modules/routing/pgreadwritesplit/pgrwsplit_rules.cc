/*
 * Copyright (c) 2024 MariaDB plc
 *
 * Use of this software is governed by the Business Source License included
 * in the LICENSE.TXT file and at www.mariadb.com/bsl11.
 *
 * Change Date: 2027-04-10
 *
 * On the date above, in accordance with the Business Source License, use
 * of this software will be governed by version 2 or later of the General
 * Public License.
 */

#include "pgrwsplit_rules.hh"
#include "pgrwsplitsession.hh"

#include <maxscale/log.hh>

using namespace pgrwsplit;

namespace
{
const char* local_query_type_to_string(uint32_t query_type)
{
    switch (query_type)
    {
    case PgQueryClassifier::TYPE_READ:
        return "READ";
    case PgQueryClassifier::TYPE_WRITE:
        return "WRITE";
    case PgQueryClassifier::TYPE_SESSION_WRITE:
        return "SESSION_WRITE";
    case PgQueryClassifier::TYPE_BEGIN_TRX:
        return "BEGIN_TRX";
    case PgQueryClassifier::TYPE_COMMIT:
        return "COMMIT";
    case PgQueryClassifier::TYPE_ROLLBACK:
        return "ROLLBACK";
    case PgQueryClassifier::TYPE_CREATE_TMP_TABLE:
        return "CREATE_TMP_TABLE";
    case PgQueryClassifier::TYPE_UNKNOWN:
    default:
        return "UNKNOWN";
    }
}
}

RoutingContext::RoutingContext(const GWBUF& b, PgRWSplitSession* session, LogHandler* handler, mxs::Parser& parser)
    : buffer(b)
    , log_handler(handler)
    , session(session)
    , parser(&parser)
{
    if (!b.empty())
    {
        pg_command = b[0];
    }

    if (session)
    {
        query_type = session->query_classifier().classify(b, parser);
        trx_open = session->trx_tracker().is_trx_open();
        trx_read_only = session->trx_tracker().is_trx_read_only();
        locked_to_master = session->is_locked_to_master();
        has_tmp_tables = session->has_tmp_tables();
        autocommit = session->trx_tracker().is_autocommit();
        is_multi_stmt = parser.is_multi_stmt(b);
    }

}

// LockToMasterRule implementation
// PRIORITY: HIGHEST - Must be evaluated first
// FINAL DECISION: Yes - When locked, always route to master
void LockToMasterRule::apply(RoutingContext& ctx)
{
    if (ctx.locked_to_master)
    {
        ctx.target = TARGET_MASTER;
        ctx.final_decision = true;
        ctx.log("LockToMasterRule: Session locked to master -> MASTER [FINAL]");
    }
}

// TemporaryTableRule implementation
// PRIORITY: HIGH - Evaluated after LockToMasterRule
// FINAL DECISION: Yes - Only when query actually references a temp table
void TemporaryTableRule::apply(RoutingContext& ctx)
{
    if (!ctx.has_tmp_tables || !ctx.session || !ctx.parser)
    {
        return;
    }

    // Get tables referenced by the current query
    auto table_names = ctx.session->query_classifier().get_table_names(ctx.buffer, *ctx.parser);

    // Check if any referenced table is a session temp table
    for (const auto& tn : table_names)
    {
        if (ctx.session->has_tmp_table(std::string(tn.table)))
        {
            ctx.target = TARGET_MASTER;
            ctx.final_decision = true;
            ctx.log("TemporaryTableRule: Query involves temp table '" +
                    std::string(tn.table) + "' -> MASTER [FINAL]");
            return;
        }
    }

    // Query does not involve any temp table — let other rules decide
}

// TransactionStateRule implementation
// PRIORITY: MEDIUM - Evaluated after TemporaryTableRule
// FINAL DECISION: No - Allows query type classification to continue
void TransactionStateRule::apply(RoutingContext& ctx)
{
    // If we're in a transaction that's not read-only, route to master
    if (ctx.trx_open && !ctx.trx_read_only)
    {
        ctx.target = TARGET_MASTER;
        // Note: Not setting final_decision = true because we want
        // to continue evaluating rules for logging/debugging purposes
        ctx.log("TransactionStateRule: In RW transaction -> MASTER");
    }
    else if (ctx.trx_open && ctx.trx_read_only)
    {
        ctx.log("TransactionStateRule: In RO transaction");
    }
}

// QueryTypeRule implementation
// PRIORITY: LOW - Evaluated last
// FINAL DECISION: No - Provides default classification
void QueryTypeRule::apply(RoutingContext& ctx)
{
    // Check query type
    // IMPORTANT: Check transaction commands BEFORE read/write queries
    // because some transaction commands (e.g., BEGIN READ ONLY) may also
    // have the TYPE_READ flag set, but should be treated as transaction commands
    if (PgQueryClassifier::is_transaction_command(ctx.query_type))
    {
        // Transaction commands go to master
        ctx.target = TARGET_MASTER;
        ctx.log("QueryTypeRule: Transaction command -> MASTER");

        // Preemptively mark transaction as open for BEGIN/START TRANSACTION.
        // This ensures subsequent pipelined queries see trx_open=true before
        // the backend ReadyForQuery 'T' arrives.
        if ((ctx.query_type & PgQueryClassifier::TYPE_BEGIN_TRX)
            && ctx.session)
        {
            bool read_only = (ctx.query_type & PgQueryClassifier::TYPE_READ) != 0;
            ctx.session->trx_tracker().begin_transaction(read_only);
            ctx.log(read_only
                    ? "QueryTypeRule: Preemptive begin_transaction(READ ONLY)"
                    : "QueryTypeRule: Preemptive begin_transaction(RW)");
        }
    }
    else if (PgQueryClassifier::is_write_query(ctx.query_type))
    {
        ctx.target = TARGET_MASTER;
        ctx.log("QueryTypeRule: Write query -> MASTER");
    }
    else if (PgQueryClassifier::is_session_write_query(ctx.query_type))
    {
        // Session writes: broadcast if single-statement, master if multi-statement
        if (ctx.is_multi_stmt)
        {
            ctx.target = TARGET_MASTER;
            ctx.log("QueryTypeRule: Multi-statement session write -> MASTER");
        }
        else
        {
            ctx.target = TARGET_ALL;
            ctx.log("QueryTypeRule: Session write -> ALL");
        }
    }
    else if (PgQueryClassifier::is_read_query(ctx.query_type))
    {
        // Only route to slave if not in a RW transaction
        if (!(ctx.trx_open && !ctx.trx_read_only))
        {
            ctx.target = TARGET_SLAVE;
            ctx.log("QueryTypeRule: Read query -> SLAVE");
        }
        else
        {
            ctx.log("QueryTypeRule: Read query in RW transaction -> MASTER");
        }
    }
    // For unknown types, leave as UNDEFINED for default handling
}

// RuleChain implementation
// IMPORTANT: Rule order is critical and must not be changed!
// 1. LockToMasterRule (HIGHEST, FINAL)
// 2. TemporaryTableRule (HIGH, FINAL)
// 3. TransactionStateRule (MEDIUM, NON-FINAL)
// 4. QueryTypeRule (LOW, NON-FINAL)
RuleChain::RuleChain()
{
    // Rules are applied in strict priority order
    // DO NOT CHANGE THIS ORDER without updating the comments above
    // and understanding the final decision logic
    m_rules.push_back(std::make_unique<LockToMasterRule>());
    m_rules.push_back(std::make_unique<TemporaryTableRule>());
    m_rules.push_back(std::make_unique<TransactionStateRule>());
    m_rules.push_back(std::make_unique<QueryTypeRule>());
}

void RuleChain::apply(RoutingContext& ctx)
{
    for (auto& rule : m_rules)
    {
        rule->apply(ctx);

        // If a rule made a final decision, stop the chain
        if (ctx.final_decision)
        {
            ctx.log(std::string("Chain stopped by ") + rule->name());
            break;
        }

        // Also stop if target was set and this rule is final
        // (for rules that don't explicitly set final_decision)
        if (ctx.target != TARGET_UNDEFINED && rule->is_final())
        {
            ctx.log(std::string("Chain stopped by final rule: ") + rule->name());
            break;
        }
    }

    // Default to master if still undefined
    if (ctx.target == TARGET_UNDEFINED)
    {
        ctx.target = TARGET_MASTER;
        ctx.log("Default: No rule matched -> MASTER");
    }
}
