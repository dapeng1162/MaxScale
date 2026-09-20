#include "../pgresultsetoutput.hh"

#include <catch2/catch_test_macros.hpp>

#include <string>
#include <string_view>

namespace
{
GWBUF make_packet(std::string_view data)
{
    return GWBUF(reinterpret_cast<const uint8_t*>(data.data()), data.size());
}
}

SCENARIO("pg_resultset_output forwards packets immediately when resultset buffering is disabled")
{
    PgResultsetOutput output;

    auto first = output.route_buffer(make_packet("abc"), false, false);
    auto second = output.route_buffer(make_packet("def"), false, true);

    REQUIRE(first);
    CHECK(first.length() == 3);
    CHECK(std::string(reinterpret_cast<const char*>(first.data()), first.length()) == "abc");
    REQUIRE(second);
    CHECK(second.length() == 3);
    CHECK(std::string(reinterpret_cast<const char*>(second.data()), second.length()) == "def");
}

SCENARIO("pg_resultset_output buffers packets until the PostgreSQL reply completes")
{
    PgResultsetOutput output;

    auto partial = output.route_buffer(make_packet("abc"), true, false);
    auto complete = output.route_buffer(make_packet("def"), true, true);

    CHECK(!partial);
    REQUIRE(complete);
    CHECK(complete.length() == 6);
    CHECK(std::string(reinterpret_cast<const char*>(complete.data()), complete.length()) == "abcdef");
}

SCENARIO("pg_resultset_output starts a new aggregate after routing a complete reply")
{
    PgResultsetOutput output;

    auto first_partial = output.route_buffer(make_packet("abc"), true, false);
    auto first_complete = output.route_buffer(make_packet("def"), true, true);
    auto second_complete = output.route_buffer(make_packet("xyz"), true, true);

    CHECK(!first_partial);
    REQUIRE(first_complete);
    CHECK(std::string(reinterpret_cast<const char*>(first_complete.data()),
                      first_complete.length()) == "abcdef");
    REQUIRE(second_complete);
    CHECK(std::string(reinterpret_cast<const char*>(second_complete.data()),
                      second_complete.length()) == "xyz");
}

SCENARIO("pg_resultset_output clears partial state when routing aborts")
{
    PgResultsetOutput output;

    auto partial = output.route_buffer(make_packet("abc"), true, false);
    output.clear();
    auto next = output.route_buffer(make_packet("xyz"), true, true);

    CHECK(!partial);
    REQUIRE(next);
    CHECK(std::string(reinterpret_cast<const char*>(next.data()), next.length()) == "xyz");
}
