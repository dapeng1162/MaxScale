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
#pragma once

#include "pgreadwritesplit.hh"
#include "pgqueryclassifier.hh"
#include "pgtrxtracker.hh"

#include <maxscale/buffer.hh>
#include <maxscale/parser.hh>
#include <vector>
#include <string>
#include <memory>

namespace pgrwsplit
{

// Forward declarations
class PgRWSplitSession;
class ExplainCtx;

/**
 * Log handler interface for routing decisions
 */
class LogHandler
{
public:
    virtual ~LogHandler() = default;
    virtual void log(std::string message) = 0;
};

/**
 * Routing context passed through the rule chain
 */
struct RoutingContext
{
    const GWBUF& buffer;                    //< The query buffer
    std::unique_ptr<GWBUF> temp_buffer;     //< Temporary buffer for Parse packet conversion
    uint8_t pg_command = 0;                 //< PostgreSQL command type
    uint32_t query_type = PgQueryClassifier::TYPE_UNKNOWN;  //< Classified query type
    bool trx_open = false;                  //< Is a transaction open?
    bool trx_read_only = false;             //< Is current transaction read-only?
    bool locked_to_master = false;          //< Is session locked to master?
    bool has_tmp_tables = false;            //< Does session have temp tables?
    bool autocommit = true;                 //< Is autocommit enabled?
    bool is_multi_stmt = false;             //< Is this a multi-statement query?
    uint8_t target = TARGET_UNDEFINED;      //< Determined routing target
    bool final_decision = false;            //< If true, no further rules should be evaluated
    LogHandler* log_handler = nullptr;      //< Log handler for routing decisions
    PgRWSplitSession* session = nullptr;    //< Session for temp table and state lookups
    mxs::Parser* parser = nullptr;          //< Parser for table name extraction

    RoutingContext(const GWBUF& b, PgRWSplitSession* session, LogHandler* handler, mxs::Parser& parser);

    // Helper method to log a message
    void log(std::string message)
    {
        if (log_handler)
        {
            log_handler->log(std::move(message));
        }
    }
};

/**
 * Base class for routing rules
 */
class RoutingRule
{
public:
    virtual ~RoutingRule() = default;

    /**
     * Apply this rule to the routing context
     *
     * @param ctx The routing context
     */
    virtual void apply(RoutingContext& ctx) = 0;

    /**
     * Get the name of this rule
     */
    virtual const char* name() const = 0;

    /**
     * Check if this rule makes final decisions
     * When a rule makes a final decision, subsequent rules are skipped
     */
    virtual bool is_final() const = 0;
};

/**
 * Lock to master rule - routes to master if session is locked
 *
 * PRIORITY: HIGHEST (1st)
 * This rule has the highest priority because when a session is explicitly
 * locked to master (e.g., due to a previous write operation or user hint),
 * all subsequent queries must go to master to ensure consistency.
 *
 * FINAL DECISION: Yes
 * When locked_to_master is true, this rule makes a final decision to route
 * to master and no other rules are evaluated.
 */
class LockToMasterRule : public RoutingRule
{
public:
    void apply(RoutingContext& ctx) override;
    const char* name() const override { return "LockToMasterRule"; }
    bool is_final() const override { return true; }
};

/**
 * Temporary table rule - routes to master if session has temp tables
 *
 * PRIORITY: HIGH (2nd)
 * Temporary tables are session-specific and only exist on the master server.
 * Any query referencing temp tables must be routed to master.
 *
 * FINAL DECISION: Yes
 * When has_tmp_tables is true, this rule makes a final decision to route
 * to master and no other rules are evaluated.
 */
class TemporaryTableRule : public RoutingRule
{
public:
    void apply(RoutingContext& ctx) override;
    const char* name() const override { return "TemporaryTableRule"; }
    bool is_final() const override { return true; }
};

/**
 * Transaction state rule - routes to master if in a read-write transaction
 *
 * PRIORITY: MEDIUM (3rd)
 * When in a read-write transaction, queries must be routed to master
 * to ensure transaction consistency. However, read-only transactions
 * can still use slaves.
 *
 * FINAL DECISION: No
 * This rule does not make final decisions because transaction state
 * can change and we want to allow query type classification within
 * read-only transactions to use slaves.
 */
class TransactionStateRule : public RoutingRule
{
public:
    void apply(RoutingContext& ctx) override;
    const char* name() const override { return "TransactionStateRule"; }
    bool is_final() const override { return false; }
};

/**
 * Query type rule - routes based on query classification (read vs write)
 *
 * PRIORITY: LOW (4th)
 * This is the default rule that classifies queries based on their type:
 * - Read queries (SELECT) -> SLAVE
 * - Write queries (INSERT/UPDATE/DELETE) -> MASTER
 * - Transaction commands -> MASTER
 *
 * FINAL DECISION: No
 * This rule provides the default behavior but doesn't block further
 * processing (though it's typically the last rule in the chain).
 */
class QueryTypeRule : public RoutingRule
{
public:
    void apply(RoutingContext& ctx) override;
    const char* name() const override { return "QueryTypeRule"; }
    bool is_final() const override { return false; }
};

/**
 * Rule chain that executes rules in priority order
 *
 * RULE EXECUTION ORDER AND LOGIC:
 *
 * 1. LockToMasterRule (HIGHEST priority, FINAL)
 *    - If session is locked to master -> route to MASTER, stop
 *    - Otherwise, continue to next rule
 *
 * 2. TemporaryTableRule (HIGH priority, FINAL)
 *    - If session has temp tables -> route to MASTER, stop
 *    - Otherwise, continue to next rule
 *
 * 3. TransactionStateRule (MEDIUM priority, NON-FINAL)
 *    - If in a read-write transaction -> route to MASTER, continue
 *    - Note: This doesn't stop the chain because we still want to
 *      log the query type for debugging purposes
 *
 * 4. QueryTypeRule (LOW priority, NON-FINAL)
 *    - Classify based on SQL statement type
 *    - Read queries -> SLAVE
 *    - Write queries -> MASTER
 *    - Unknown -> MASTER (default for safety)
 *
 * IMPORTANT: The order of rules in the constructor MUST NOT be changed
 * without careful consideration of the priority and final decision logic.
 */
class RuleChain
{
public:
    RuleChain();
    ~RuleChain() = default;

    /**
     * Apply all rules to the routing context
     *
     * Rules are applied in priority order. If a rule makes a final decision,
     * subsequent rules are skipped.
     *
     * @param ctx The routing context
     */
    void apply(RoutingContext& ctx);

private:
    std::vector<std::unique_ptr<RoutingRule>> m_rules;
};

} // namespace pgrwsplit
