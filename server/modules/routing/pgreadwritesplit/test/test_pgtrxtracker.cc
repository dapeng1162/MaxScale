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

// Include pgreadwritesplit first to set MXB_MODULE_NAME
#include "../pgtrxtracker.hh"

#include <maxbase/log.hh>
#include <cstdio>
#include <cstring>

using namespace pgrwsplit;

namespace
{

int fails = 0;

void test(bool result, const char* msg)
{
    if (!result)
    {
        fails++;
        printf("FAIL: %s\n", msg);
    }
}

#define TEST(t) test(t, #t)

// ===== Initial state tests =====

void test_initial_state()
{
    printf("Testing initial state...\n");

    PgTrxTracker tracker;

    TEST(tracker.is_trx_open() == false);
    TEST(tracker.is_trx_read_only() == false);
    TEST(tracker.is_trx_failed() == false);
    TEST(tracker.is_autocommit() == true);
}

// ===== update_from_ready_for_query tests =====

void test_rfq_idle()
{
    printf("Testing ReadyForQuery 'I' (Idle)...\n");

    PgTrxTracker tracker;

    // First open a transaction
    tracker.begin_transaction(false);
    TEST(tracker.is_trx_open() == true);

    // Then receive ReadyForQuery with 'I' (Idle)
    tracker.update_from_ready_for_query('I');

    TEST(tracker.is_trx_open() == false);
    TEST(tracker.is_trx_failed() == false);
    TEST(tracker.is_trx_read_only() == false);
}

void test_rfq_in_transaction()
{
    printf("Testing ReadyForQuery 'T' (In transaction)...\n");

    PgTrxTracker tracker;

    tracker.update_from_ready_for_query('T');

    TEST(tracker.is_trx_open() == true);
    TEST(tracker.is_trx_failed() == false);
}

void test_rfq_failed_transaction()
{
    printf("Testing ReadyForQuery 'E' (Failed transaction)...\n");

    PgTrxTracker tracker;

    tracker.update_from_ready_for_query('E');

    TEST(tracker.is_trx_open() == true);
    TEST(tracker.is_trx_failed() == true);
}

void test_rfq_unknown_status()
{
    printf("Testing ReadyForQuery unknown status...\n");

    PgTrxTracker tracker;

    tracker.begin_transaction(false);
    TEST(tracker.is_trx_open() == true);

    // Unknown status should not change state
    tracker.update_from_ready_for_query('X');

    // State should remain unchanged (no crash, no modification)
    TEST(tracker.is_trx_open() == true);
}

// ===== Manual transaction state management tests =====

void test_begin_transaction_rw()
{
    printf("Testing begin_transaction(read_only=false)...\n");

    PgTrxTracker tracker;

    tracker.begin_transaction(false);

    TEST(tracker.is_trx_open() == true);
    TEST(tracker.is_trx_read_only() == false);
    TEST(tracker.is_trx_failed() == false);
}

void test_begin_transaction_ro()
{
    printf("Testing begin_transaction(read_only=true)...\n");

    PgTrxTracker tracker;

    tracker.begin_transaction(true);

    TEST(tracker.is_trx_open() == true);
    TEST(tracker.is_trx_read_only() == true);
    TEST(tracker.is_trx_failed() == false);
}

void test_commit_transaction()
{
    printf("Testing commit_transaction()...\n");

    PgTrxTracker tracker;

    tracker.begin_transaction(false);
    TEST(tracker.is_trx_open() == true);

    tracker.commit_transaction();

    TEST(tracker.is_trx_open() == false);
    TEST(tracker.is_trx_failed() == false);
}

void test_rollback_transaction()
{
    printf("Testing rollback_transaction()...\n");

    PgTrxTracker tracker;

    tracker.begin_transaction(false);
    TEST(tracker.is_trx_open() == true);

    tracker.rollback_transaction();

    TEST(tracker.is_trx_open() == false);
    TEST(tracker.is_trx_failed() == false);
}

// ===== Autocommit tests =====

void test_set_autocommit()
{
    printf("Testing set_autocommit()...\n");

    PgTrxTracker tracker;

    TEST(tracker.is_autocommit() == true);

    tracker.set_autocommit(false);
    TEST(tracker.is_autocommit() == false);

    tracker.set_autocommit(true);
    TEST(tracker.is_autocommit() == true);
}

// ===== Reset tests =====

void test_reset()
{
    printf("Testing reset()...\n");

    PgTrxTracker tracker;

    // Set some state
    tracker.begin_transaction(true);
    tracker.set_autocommit(false);
    TEST(tracker.is_trx_open() == true);
    TEST(tracker.is_trx_read_only() == true);
    TEST(tracker.is_autocommit() == false);

    // Reset
    tracker.reset();

    TEST(tracker.is_trx_open() == false);
    TEST(tracker.is_trx_read_only() == false);
    TEST(tracker.is_trx_failed() == false);
    TEST(tracker.is_autocommit() == true);
}

// ===== State transition tests =====

void test_state_transition_open_commit()
{
    printf("Testing state transition: OPEN -> COMMIT -> CLOSED...\n");

    PgTrxTracker tracker;

    // Initial state
    TEST(tracker.is_trx_open() == false);

    // Open transaction
    tracker.begin_transaction(false);
    TEST(tracker.is_trx_open() == true);
    TEST(tracker.is_trx_read_only() == false);

    // Commit
    tracker.commit_transaction();
    TEST(tracker.is_trx_open() == false);
}

void test_state_transition_open_rollback()
{
    printf("Testing state transition: OPEN -> ROLLBACK -> CLOSED...\n");

    PgTrxTracker tracker;

    // Open transaction
    tracker.begin_transaction(false);
    TEST(tracker.is_trx_open() == true);

    // Rollback
    tracker.rollback_transaction();
    TEST(tracker.is_trx_open() == false);
}

void test_state_transition_rw_to_ro()
{
    printf("Testing state transition: RW transaction -> RO transaction...\n");

    PgTrxTracker tracker;

    // Open RW transaction
    tracker.begin_transaction(false);
    TEST(tracker.is_trx_open() == true);
    TEST(tracker.is_trx_read_only() == false);

    // Commit
    tracker.commit_transaction();

    // Open RO transaction
    tracker.begin_transaction(true);
    TEST(tracker.is_trx_open() == true);
    TEST(tracker.is_trx_read_only() == true);
}

void test_state_transition_with_rfq()
{
    printf("Testing state transitions with ReadyForQuery...\n");

    PgTrxTracker tracker;

    // Start with idle
    tracker.update_from_ready_for_query('I');
    TEST(tracker.is_trx_open() == false);

    // Move to in-transaction
    tracker.update_from_ready_for_query('T');
    TEST(tracker.is_trx_open() == true);
    TEST(tracker.is_trx_failed() == false);

    // Move to failed transaction
    tracker.update_from_ready_for_query('E');
    TEST(tracker.is_trx_open() == true);
    TEST(tracker.is_trx_failed() == true);

    // Back to idle
    tracker.update_from_ready_for_query('I');
    TEST(tracker.is_trx_open() == false);
    TEST(tracker.is_trx_failed() == false);
}

void test_transaction_state_persistence()
{
    printf("Testing transaction state persistence across operations...\n");

    PgTrxTracker tracker;

    // Open RO transaction
    tracker.begin_transaction(true);
    TEST(tracker.is_trx_open() == true);
    TEST(tracker.is_trx_read_only() == true);

    // Rollback - RO flag should persist until next transaction starts
    tracker.rollback_transaction();
    TEST(tracker.is_trx_open() == false);
    // Note: is_trx_read_only is not explicitly cleared on commit/rollback
    // It gets reset when a new transaction starts or when reset() is called
}

// ===== Complex scenario tests =====

void test_multiple_transactions()
{
    printf("Testing multiple transaction cycles...\n");

    PgTrxTracker tracker;

    // Transaction 1: RW, commit
    tracker.begin_transaction(false);
    TEST(tracker.is_trx_open() == true);
    TEST(tracker.is_trx_read_only() == false);
    tracker.commit_transaction();
    TEST(tracker.is_trx_open() == false);

    // Transaction 2: RO, rollback
    tracker.begin_transaction(true);
    TEST(tracker.is_trx_open() == true);
    TEST(tracker.is_trx_read_only() == true);
    tracker.rollback_transaction();
    TEST(tracker.is_trx_open() == false);

    // Transaction 3: RW, rollback
    tracker.begin_transaction(false);
    TEST(tracker.is_trx_open() == true);
    TEST(tracker.is_trx_read_only() == false);
    tracker.rollback_transaction();
    TEST(tracker.is_trx_open() == false);
}

void test_failed_transaction_recovery()
{
    printf("Testing failed transaction recovery...\n");

    PgTrxTracker tracker;

    // Simulate failed transaction from ReadyForQuery
    tracker.update_from_ready_for_query('E');
    TEST(tracker.is_trx_open() == true);
    TEST(tracker.is_trx_failed() == true);

    // Recovery: new transaction starts
    tracker.update_from_ready_for_query('T');
    TEST(tracker.is_trx_open() == true);
    TEST(tracker.is_trx_failed() == false);

    // End transaction
    tracker.update_from_ready_for_query('I');
    TEST(tracker.is_trx_open() == false);
    TEST(tracker.is_trx_failed() == false);
}

void test_autocommit_during_transaction()
{
    printf("Testing autocommit changes during transaction...\n");

    PgTrxTracker tracker;

    // Start transaction
    tracker.begin_transaction(false);
    TEST(tracker.is_trx_open() == true);
    TEST(tracker.is_autocommit() == true);

    // Change autocommit during transaction
    tracker.set_autocommit(false);
    TEST(tracker.is_autocommit() == false);

    // Transaction state should not be affected
    TEST(tracker.is_trx_open() == true);

    // Commit
    tracker.commit_transaction();
    TEST(tracker.is_trx_open() == false);
    TEST(tracker.is_autocommit() == false);
}

// ===== ready_for_query_status tests =====

void test_rfq_status_idle()
{
    printf("Testing ready_for_query_status (idle)...\n");

    PgTrxTracker tracker;
    TEST(tracker.ready_for_query_status() == 'I');
}

void test_rfq_status_in_transaction()
{
    printf("Testing ready_for_query_status (in transaction)...\n");

    PgTrxTracker tracker;
    tracker.begin_transaction(false);
    TEST(tracker.ready_for_query_status() == 'T');
}

void test_rfq_status_ro_transaction()
{
    printf("Testing ready_for_query_status (read-only transaction)...\n");

    PgTrxTracker tracker;
    tracker.begin_transaction(true);
    TEST(tracker.ready_for_query_status() == 'T');
}

void test_rfq_status_failed()
{
    printf("Testing ready_for_query_status (failed transaction)...\n");

    PgTrxTracker tracker;
    tracker.begin_transaction(false);
    tracker.update_from_ready_for_query('E');
    TEST(tracker.ready_for_query_status() == 'E');
}

void test_rfq_status_after_commit()
{
    printf("Testing ready_for_query_status (after commit)...\n");

    PgTrxTracker tracker;
    tracker.begin_transaction(false);
    TEST(tracker.ready_for_query_status() == 'T');
    tracker.commit_transaction();
    TEST(tracker.ready_for_query_status() == 'I');
}

void test_rfq_status_after_rollback()
{
    printf("Testing ready_for_query_status (after rollback)...\n");

    PgTrxTracker tracker;
    tracker.begin_transaction(false);
    TEST(tracker.ready_for_query_status() == 'T');
    tracker.rollback_transaction();
    TEST(tracker.ready_for_query_status() == 'I');
}

} // namespace

int main(int argc, char** argv)
{
    mxb::Log log;

    printf("=== PgTrxTracker Unit Tests ===\n\n");

    // Initial state tests
    test_initial_state();

    // ReadyForQuery tests
    test_rfq_idle();
    test_rfq_in_transaction();
    test_rfq_failed_transaction();
    test_rfq_unknown_status();

    // Manual transaction management tests
    test_begin_transaction_rw();
    test_begin_transaction_ro();
    test_commit_transaction();
    test_rollback_transaction();

    // Autocommit tests
    test_set_autocommit();

    // Reset tests
    test_reset();

    // State transition tests
    test_state_transition_open_commit();
    test_state_transition_open_rollback();
    test_state_transition_rw_to_ro();
    test_state_transition_with_rfq();
    test_transaction_state_persistence();

    // Complex scenario tests
    test_multiple_transactions();
    test_failed_transaction_recovery();
    test_autocommit_during_transaction();

    // ready_for_query_status tests
    test_rfq_status_idle();
    test_rfq_status_in_transaction();
    test_rfq_status_ro_transaction();
    test_rfq_status_failed();
    test_rfq_status_after_commit();
    test_rfq_status_after_rollback();

    printf("\n=== Test Summary ===\n");
    if (fails == 0)
    {
        printf("All tests PASSED!\n");
        return 0;
    }
    else
    {
        printf("%d test(s) FAILED!\n", fails);
        return 1;
    }
}
