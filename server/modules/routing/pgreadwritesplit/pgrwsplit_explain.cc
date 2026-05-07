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

#include "pgrwsplit_explain.hh"
#include "pgrwsplit_utils.hh"
#include "pgrwsplitsession.hh"
#include "pgqueryclassifier.hh"

#include <maxbase/assert.hh>
#include <maxscale/buffer.hh>
#include <maxscale/routingworker.hh>
#include <jansson.h>

// Include postgres protocol definitions for pg:: namespace
#include "postgresprotocol.hh"

namespace pgrwsplit
{

bool is_explain_last_route(std::string_view sql)
{
    // Token-based parser for "select explain_last_route"
    // Uses first-character quick rejection following SetParser pattern

    // Quick rejection: minimum length is "select explain_last_route" = 6 + 1 + 18 = 25
    if (sql.length() < 25)
    {
        return false;
    }

    // First character quick rejection: must be 's' or 'S'
    char first = sql[0];
    if (first != 's' && first != 'S')
    {
        return false;
    }

    // Use TokenParser to match the two tokens
    TokenParser parser(sql);
    return parser.match_select_explain_last_route();
}

bool is_set_enable_explain_route(std::string_view sql, bool& enabled)
{
    // Token-based parser for "set enable_explain_route = true/false"
    // Uses first-character quick rejection following SetParser pattern

    // Quick rejection: minimum length is "set enable_explain_route = true" = 3 + 1 + 20 + 1 + 1 + 4 = 30
    if (sql.length() < 30)
    {
        return false;
    }

    // Use TokenParser to match the pattern
    TokenParser parser(sql);
    return parser.match_set_enable_explain_route(enabled);
}

json_t* explain_last_route(PgRWSplitSession* session)
{
    json_t* obj = json_object();

    json_object_set_new(obj, "query", json_string(session->m_last_query.c_str()));
    json_object_set_new(obj, "target", json_string(target_to_string(session->m_last_target)));
    json_object_set_new(obj, "backend", json_string(session->m_last_backend ? session->m_last_backend->name() : "none"));

    json_t* decisions = json_array();
    for (const auto& decision : session->m_decision_log)
    {
        json_array_append_new(decisions, json_string(decision.c_str()));
    }
    json_object_set_new(obj, "decisions", decisions);

    json_object_set_new(obj, "trx_open", json_boolean(session->m_trx_tracker.is_trx_open()));
    json_object_set_new(obj, "trx_read_only", json_boolean(session->m_trx_tracker.is_trx_read_only()));
    json_object_set_new(obj, "locked_to_master", json_boolean(session->m_locked_to_master));
    json_object_set_new(obj, "has_tmp_tables", json_boolean(session->has_tmp_tables()));

    return obj;
}

bool handle_explain_last_route(PgRWSplitSession* session, const GWBUF& packet)
{
    // Check command type
    if (packet.empty() || packet[0] != pg::QUERY)
    {
        return false;
    }

    std::string_view sql = pg::get_sql(packet);
    if (sql.empty())
    {
        return false;
    }

    // First check if this is a set enable_explain_route command
    bool enabled = false;
    if (is_set_enable_explain_route(sql, enabled))
    {
        session->set_explain_route_enabled(enabled);
        ExplainCtx::send_set_command_response(session, "SET");
        return true;
    }

    // Check if this is a select explain_last_route query
    if (!is_explain_last_route(sql))
    {
        return false;
    }

    // If explain route is not enabled, return empty JSON
    if (!session->is_explain_route_enabled())
    {
        send_explain_last_route_response(session, "{}");
        return true;
    }

    // Get JSON immediately - do NOT clear decision log, we want to show previous query's decisions
    json_t* json_obj = explain_last_route(session);
    char* json_str = json_dumps(json_obj, JSON_COMPACT);
    std::string response_data = json_str ? json_str : "{}";
    json_decref(json_obj);
    free(json_str);

    // Send response asynchronously after routeQuery returns
    send_explain_last_route_response(session, std::move(response_data));
    return true;
}

GWBUF create_explain_last_route_response(const PgTrxTracker& tracker, const std::string& json_data)
{
    const std::string& response_data = json_data;

    // Build PostgreSQL response packet sequence:
    // 1. RowDescription 'T'
    // 2. DataRow 'D'
    // 3. CommandComplete 'C'
    // 4. ReadyForQuery 'Z'

    // Column name for the result
    const std::string col_name = "explain_last_route";
    const uint32_t TEXT_OID = 25;  // PostgreSQL TEXT type OID

    // Calculate message body sizes (not including 1-byte type, but including 4-byte length)
    // Format: int32 length + message_body

    // RowDescription body: int16 field_count + per-field data
    // Per-field: string name + int32 table_oid + int16 col_num + int32 type_oid + int16 type_size + int32 type_mod + int16 format
    size_t row_desc_body_size =
        2                               // field count (int16)
        + (col_name.length() + 1)       // field name (null-terminated)
        + 4                             // table OID (int32)
        + 2                             // column number (int16)
        + 4                             // type OID (int32)
        + 2                             // type size (int16) - use -1 for variable
        + 4                             // type modifier (int32) - use -1
        + 2;                            // format code (int16)
    // Length field value includes itself: 4 + body_size
    size_t row_desc_len_value = 4 + row_desc_body_size;

    // DataRow body: int16 col_count + int32 data_len + data
    size_t data_row_body_size =
        2                               // column count (int16)
        + 4                             // column data length (int32)
        + response_data.length();       // actual data
    size_t data_row_len_value = 4 + data_row_body_size;

    // CommandComplete body: string tag + null
    const std::string cmd_tag = "SELECT 1";
    size_t cmd_complete_body_size = cmd_tag.length() + 1;  // string tag + null
    size_t cmd_complete_len_value = 4 + cmd_complete_body_size;

    // ReadyForQuery body: 1 byte status
    size_t rfq_body_size = 1;  // status byte
    size_t rfq_len_value = 4 + rfq_body_size;

    // Total size: 1 byte type + 4 bytes length + body for each message
    size_t total_size =
        (1 + row_desc_len_value) +
        (1 + data_row_len_value) +
        (1 + cmd_complete_len_value) +
        (1 + rfq_len_value);

    GWBUF buf(total_size);
    uint8_t* ptr = buf.data();
    uint8_t* start = ptr;  // For verification

    // 1. RowDescription 'T'
    *ptr++ = pg::ROW_DESCRIPTION;
    ptr += pg::set_uint32(ptr, row_desc_len_value);

    // Field count (int16) - 1 field
    *ptr++ = 0;
    *ptr++ = 1;

    // Field name (null-terminated string)
    ptr += pg::set_string(ptr, col_name);

    // Table OID (int32) - 0 for computed column
    ptr += pg::set_uint32(ptr, 0);

    // Column number (int16) - 0 for computed column
    *ptr++ = 0;
    *ptr++ = 0;

    // Type OID (int32) - TEXT type
    ptr += pg::set_uint32(ptr, TEXT_OID);

    // Type size (int16) - -1 for variable-length types
    *ptr++ = 0xFF;
    *ptr++ = 0xFF;

    // Type modifier (int32) - -1
    ptr += pg::set_uint32(ptr, 0xFFFFFFFF);

    // Format code (int16) - 0 for text
    *ptr++ = 0;
    *ptr++ = 0;

    // 2. DataRow 'D'
    *ptr++ = pg::DATA_ROW;
    ptr += pg::set_uint32(ptr, data_row_len_value);

    // Column count (int16) - 1 column
    *ptr++ = 0;
    *ptr++ = 1;

    // Column data length (int32) - use actual data length
    ptr += pg::set_uint32(ptr, response_data.length());

    // Column data
    memcpy(ptr, response_data.data(), response_data.length());
    ptr += response_data.length();

    // 3. CommandComplete 'C'
    *ptr++ = pg::COMMAND_COMPLETE;
    ptr += pg::set_uint32(ptr, cmd_complete_len_value);
    ptr += pg::set_string(ptr, cmd_tag);

    // 4. ReadyForQuery 'Z' - reflect current transaction state
    *ptr++ = pg::READY_FOR_QUERY;
    ptr += pg::set_uint32(ptr, rfq_len_value);
    *ptr++ = tracker.ready_for_query_status();

    // Verify we wrote the expected number of bytes
    mxb_assert(static_cast<size_t>(ptr - start) == total_size);

    return buf;
}

void send_explain_last_route_response(PgRWSplitSession* session, std::string json_data)
{
    // Schedule a callback to send the response via the event loop
    // This ensures the response is sent after routeQuery returns
    auto* worker = mxs::RoutingWorker::get_current();
    worker->execute(
        [session, json_data = std::move(json_data)]() {
            MXB_INFO("Sending explain_last_route response asynchronously");
            GWBUF response = create_explain_last_route_response(session->trx_tracker(), json_data);
            mxs::ReplyRoute route;
            mxs::Reply reply;
            reply.set_reply_state(mxs::ReplyState::DONE);
            // Call through the upstream component (filter chain -> client connection)
            // This is the proper way to send a response back to the client
            session->send_response(std::move(response), route, reply);
        },
        mxb::Worker::EXECUTE_QUEUED);
}

} // namespace pgrwsplit
