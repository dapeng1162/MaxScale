/*
 * Copyright (c) 2026 MariaDB plc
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
#include "../pgreadwritesplit.hh"
#include "../pgrwsplit_utils.hh"

#include <cstdio>
#include <cstring>
#include <maxbase/log.hh>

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

#define TEST(t, ...) test(t, ##__VA_ARGS__)

// ===== match_select_explain_last_route tests =====

void test_match_select_explain_last_route_basic()
{
    printf("Testing match_select_explain_last_route (basic)...\n");

    // Basic case
    {
        TokenParser parser("select explain_last_route");
        TEST(parser.match_select_explain_last_route(), "Basic select explain_last_route should match");
    }

    // With semicolon
    {
        TokenParser parser("select explain_last_route;");
        TEST(parser.match_select_explain_last_route(), "With semicolon should match");
    }

    // With extra spaces
    {
        TokenParser parser("select   explain_last_route");
        TEST(parser.match_select_explain_last_route(), "With extra spaces should match");
    }

    // With trailing spaces
    {
        TokenParser parser("select explain_last_route   ");
        TEST(parser.match_select_explain_last_route(), "With trailing spaces should match");
    }
}

void test_match_select_explain_last_route_case_insensitive()
{
    printf("Testing match_select_explain_last_route (case insensitive)...\n");

    // Uppercase
    {
        TokenParser parser("SELECT EXPLAIN_LAST_ROUTE");
        TEST(parser.match_select_explain_last_route(), "Uppercase should match");
    }

    // Mixed case
    {
        TokenParser parser("Select Explain_Last_Route");
        TEST(parser.match_select_explain_last_route(), "Mixed case should match");
    }

    // All lowercase
    {
        TokenParser parser("select explain_last_route");
        TEST(parser.match_select_explain_last_route(), "Lowercase should match");
    }
}

void test_match_select_explain_last_route_negative()
{
    printf("Testing match_select_explain_last_route (negative cases)...\n");

    // Wrong first token
    {
        TokenParser parser("explain explain_last_route");
        TEST(!parser.match_select_explain_last_route(), "Wrong first token should not match");
    }

    // Wrong second token
    {
        TokenParser parser("select something_else");
        TEST(!parser.match_select_explain_last_route(), "Wrong second token should not match");
    }

    // Extra token
    {
        TokenParser parser("select explain_last_route extra");
        TEST(!parser.match_select_explain_last_route(), "Extra token should not match");
    }

    // Empty string
    {
        TokenParser parser("");
        TEST(!parser.match_select_explain_last_route(), "Empty string should not match");
    }

    // Partial match
    {
        TokenParser parser("select explain");
        TEST(!parser.match_select_explain_last_route(), "Partial match should not match");
    }
}

// ===== match_set_enable_explain_route tests =====

void test_match_set_enable_explain_route_basic()
{
    printf("Testing match_set_enable_explain_route (basic)...\n");

    // Set to true
    {
        bool enabled = false;
        TokenParser parser("set enable_explain_route = true");
        TEST(parser.match_set_enable_explain_route(enabled), "Set true should match");
        TEST(enabled == true, "Should set enabled to true");
    }

    // Set to false
    {
        bool enabled = true;
        TokenParser parser("set enable_explain_route = false");
        TEST(parser.match_set_enable_explain_route(enabled), "Set false should match");
        TEST(enabled == false, "Should set enabled to false");
    }
}

void test_match_set_enable_explain_route_with_semicolon()
{
    printf("Testing match_set_enable_explain_route (with semicolon)...\n");

    // With semicolon
    {
        bool enabled = false;
        TokenParser parser("set enable_explain_route = true;");
        TEST(parser.match_set_enable_explain_route(enabled), "With semicolon should match");
        TEST(enabled == true, "Should set enabled to true with semicolon");
    }

    // With spaces and semicolon
    {
        bool enabled = false;
        TokenParser parser("set enable_explain_route = false ;");
        TEST(parser.match_set_enable_explain_route(enabled), "With spaces and semicolon should match");
        TEST(enabled == false, "Should set enabled to false with spaces and semicolon");
    }
}

void test_match_set_enable_explain_route_case_insensitive()
{
    printf("Testing match_set_enable_explain_route (case insensitive)...\n");

    // Uppercase
    {
        bool enabled = false;
        TokenParser parser("SET ENABLE_EXPLAIN_ROUTE = TRUE");
        TEST(parser.match_set_enable_explain_route(enabled), "Uppercase should match");
        TEST(enabled == true, "Should set enabled to true (uppercase)");
    }

    // Mixed case
    {
        bool enabled = false;
        TokenParser parser("Set Enable_Explain_Route = True");
        TEST(parser.match_set_enable_explain_route(enabled), "Mixed case should match");
        TEST(enabled == true, "Should set enabled to true (mixed case)");
    }
}

void test_match_set_enable_explain_route_negative()
{
    printf("Testing match_set_enable_explain_route (negative cases)...\n");

    // Wrong first token
    {
        bool enabled = false;
        TokenParser parser("select enable_explain_route = true");
        TEST(!parser.match_set_enable_explain_route(enabled), "Wrong first token should not match");
    }

    // Wrong second token
    {
        bool enabled = false;
        TokenParser parser("set something_else = true");
        TEST(!parser.match_set_enable_explain_route(enabled), "Wrong second token should not match");
    }

    // Missing equal sign
    {
        bool enabled = false;
        TokenParser parser("set enable_explain_route true");
        TEST(!parser.match_set_enable_explain_route(enabled), "Missing equal sign should not match");
    }

    // Wrong value
    {
        bool enabled = false;
        TokenParser parser("set enable_explain_route = maybe");
        TEST(!parser.match_set_enable_explain_route(enabled), "Wrong value should not match");
    }

    // Extra token
    {
        bool enabled = false;
        TokenParser parser("set enable_explain_route = true extra");
        TEST(!parser.match_set_enable_explain_route(enabled), "Extra token should not match");
    }

    // Empty string
    {
        bool enabled = false;
        TokenParser parser("");
        TEST(!parser.match_set_enable_explain_route(enabled), "Empty string should not match");
    }
}

void test_match_set_enable_explain_route_whitespace()
{
    printf("Testing match_set_enable_explain_route (whitespace handling)...\n");

    // Extra spaces around tokens
    {
        bool enabled = false;
        TokenParser parser("set   enable_explain_route   =   true");
        TEST(parser.match_set_enable_explain_route(enabled), "Extra spaces should match");
        TEST(enabled == true, "Should set enabled to true with extra spaces");
    }

    // Tabs and mixed whitespace
    {
        bool enabled = false;
        TokenParser parser("set\tenable_explain_route = true");
        TEST(parser.match_set_enable_explain_route(enabled), "Tab whitespace should match");
        TEST(enabled == true, "Should set enabled to true with tab");
    }

    // Leading/trailing whitespace
    {
        bool enabled = false;
        TokenParser parser("  set enable_explain_route = false  ");
        TEST(parser.match_set_enable_explain_route(enabled), "Leading/trailing whitespace should match");
        TEST(enabled == false, "Should set enabled to false with leading/trailing whitespace");
    }
}

} // namespace

int main(int argc, char* argv[])
{
    mxb::Log log;

    printf("=== TokenParser Unit Tests ===\n\n");

    test_match_select_explain_last_route_basic();
    test_match_select_explain_last_route_case_insensitive();
    test_match_select_explain_last_route_negative();

    test_match_set_enable_explain_route_basic();
    test_match_set_enable_explain_route_with_semicolon();
    test_match_set_enable_explain_route_case_insensitive();
    test_match_set_enable_explain_route_negative();
    test_match_set_enable_explain_route_whitespace();

    printf("\n=== Test Summary ===\n");
    if (fails == 0)
    {
        printf("All tests PASSED\n");
        return 0;
    }
    else
    {
        printf("Tests FAILED with %d errors\n", fails);
        return 1;
    }
}
