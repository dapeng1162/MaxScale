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

#include <maxscale/log.hh>

using namespace pgrwsplit;

// LockToMasterRule implementation
// PRIORITY: HIGHEST - Must be evaluated first
// FINAL DECISION: Yes - When locked, always route to master
void LockToMasterRule::apply(RoutingContext& ctx)
{
    if (ctx.locked_to_master)
    {
        ctx.target = TARGET_MASTER;
        ctx.final_decision = true;
        ctx.decision_log.push_back("LockToMasterRule: Session locked to master -> MASTER [FINAL]");
    }
}

// TemporaryTableRule implementation
// PRIORITY: HIGH - Evaluated after LockToMasterRule
// FINAL DECISION: Yes - With temp tables, always route to master
void TemporaryTableRule::apply(RoutingContext& ctx)
{
    if (ctx.has_tmp_tables)
    {
        ctx.target = TARGET_MASTER;
        ctx.final_decision = true;
        ctx.decision_log.push_back("TemporaryTableRule: Session has temp tables -> MASTER [FINAL]");
    }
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
        ctx.decision_log.push_back("TransactionStateRule: In RW transaction -> MASTER");
    }
    else if (ctx.trx_open && ctx.trx_read_only)
    {
        ctx.decision_log.push_back("TransactionStateRule: In RO transaction");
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
        ctx.decision_log.push_back("QueryTypeRule: Transaction command -> MASTER");
    }
    else if (PgQueryClassifier::is_write_query(ctx.query_type))
    {
        ctx.target = TARGET_MASTER;
        ctx.decision_log.push_back("QueryTypeRule: Write query -> MASTER");
    }
    else if (PgQueryClassifier::is_read_query(ctx.query_type))
    {
        // Only route to slave if not in a RW transaction
        if (!(ctx.trx_open && !ctx.trx_read_only))
        {
            ctx.target = TARGET_SLAVE;
            ctx.decision_log.push_back("QueryTypeRule: Read query -> SLAVE");
        }
        else
        {
            ctx.decision_log.push_back("QueryTypeRule: Read query in RW transaction -> MASTER");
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
            ctx.decision_log.push_back(std::string("Chain stopped by ") + rule->name());
            break;
        }

        // Also stop if target was set and this rule is final
        // (for rules that don't explicitly set final_decision)
        if (ctx.target != TARGET_UNDEFINED && rule->is_final())
        {
            ctx.decision_log.push_back(std::string("Chain stopped by final rule: ") + rule->name());
            break;
        }
    }

    // Default to master if still undefined
    if (ctx.target == TARGET_UNDEFINED)
    {
        ctx.target = TARGET_MASTER;
        ctx.decision_log.push_back("Default: No rule matched -> MASTER");
    }
}
