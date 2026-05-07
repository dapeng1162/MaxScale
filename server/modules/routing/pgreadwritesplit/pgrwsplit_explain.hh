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

#include <string_view>
#include <string>

// Forward declarations
struct json_t;
class GWBUF;

namespace pgrwsplit
{

class PgRWSplitSession;
class PgTrxTracker;

/**
 * Check if SQL is "select explain_last_route"
 *
 * @param sql The SQL query string
 * @return true if matches, false otherwise
 */
bool is_explain_last_route(std::string_view sql);

/**
 * Check if SQL is "set enable_explain_route = true/false"
 *
 * @param sql The SQL query string
 * @param enabled Output parameter, set to true if "= true", false if "= false"
 * @return true if the pattern matches, false otherwise
 */
bool is_set_enable_explain_route(std::string_view sql, bool& enabled);

/**
 * Generate JSON object with routing information for explain_last_route
 *
 * @param session The pgreadwritesplit session
 * @return json_t* JSON object with query details and routing decisions
 */
json_t* explain_last_route(PgRWSplitSession* session);

/**
 * Handle explain_last_route query
 * Checks if the packet is a "SELECT explain_last_route" query and sends response
 *
 * @param session The pgreadwritesplit session
 * @param packet The query packet
 * @return true if handled, false otherwise
 */
bool handle_explain_last_route(PgRWSplitSession* session, const GWBUF& packet);

/**
 * Create PostgreSQL response packet for explain_last_route query
 *
 * @param tracker The transaction tracker for determining ReadyForQuery status
 * @param json_data JSON data to return
 * @return GWBUF containing the response packets
 */
GWBUF create_explain_last_route_response(const PgTrxTracker& tracker, const std::string& json_data);

/**
 * Send explain_last_route response asynchronously
 * Schedules a callback to send the response via the event loop
 *
 * @param session The pgreadwritesplit session
 * @param json_data JSON data to send
 */
void send_explain_last_route_response(PgRWSplitSession* session, std::string json_data);

} // namespace pgrwsplit
