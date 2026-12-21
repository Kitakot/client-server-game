#include "server/strategy_lobbies.hpp"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

namespace {
using Catch::Matchers::ContainsSubstring;

struct Table {
    strategy::Lobbies rooms;
    Table() {
        REQUIRE_THAT(Send(1, "CREATE|0|1|3", 100), ContainsSubstring(R"("phase":0)"));
        REQUIRE_THAT(Send(2, "JOIN|1", 100), ContainsSubstring(R"("phase":0)"));
        REQUIRE_THAT(Send(3, "JOIN|1", 100), ContainsSubstring(R"("phase":1)"));
    }

    std::string Send(uint64_t peer, const std::string& command, uint64_t now) {
        return rooms.Receive(peer, "4X|" + command, now);
    }

    void KeepAlive(uint64_t now) {
        for (uint64_t peer = 1; peer <= 3; ++peer)
            REQUIRE_THAT(Send(peer, "STATE|1", now), ContainsSubstring(R"("type":"state")"));
    }
};
}

TEST_CASE("Commands received at the turn deadline use the new turn") {
    Table table;
    table.KeepAlive(110);
    auto old = table.Send(1, "ACT|1|1|1|BUILD|1|0", 120);
    CHECK_THAT(old, ContainsSubstring(R"("turn":2)"));
    CHECK_THAT(old, ContainsSubstring(R"("active":1)"));
    CHECK_THAT(old, ContainsSubstring(R"("result":"stale_turn")"));
    CHECK_THAT(old, ContainsSubstring(R"("gold":12)"));
    CHECK_THAT(table.Send(2, "ACT|1|1|2|END", 120), ContainsSubstring(R"("active":2)"));
}

TEST_CASE("An uncast vote counts against a resolution at the deadline") {
    Table table;
    uint32_t turn = 1;
    for (int round = 0; round < 2; ++round) {
        for (uint64_t peer = 1; peer <= 3; ++peer) {
            std::string command = "ACT|1|" + std::to_string(round + 1) + "|" +
                                  std::to_string(turn++) + "|END";
            REQUIRE_THAT(table.Send(peer, command, 101), ContainsSubstring(R"("result":"ok")"));
        }
    }
    REQUIRE_THAT(table.Send(1, "ACT|1|3|7|VOTE|1", 101), ContainsSubstring(R"("vote":1)"));
    table.KeepAlive(110);
    auto late = table.Send(2, "ACT|1|3|7|VOTE|1", 116);
    CHECK_THAT(late, ContainsSubstring(R"("result":"stale_turn")"));
    CHECK_THAT(late, ContainsSubstring(R"("lastVote":0)"));
    CHECK_THAT(late, ContainsSubstring(R"("round":3)"));
}

TEST_CASE("Simultaneous departures finish before advancing a round") {
    Table table;
    REQUIRE_THAT(table.Send(1, "ACT|1|1|1|END", 100), ContainsSubstring(R"("active":1)"));
    REQUIRE_THAT(table.Send(2, "ACT|1|1|2|END", 100), ContainsSubstring(R"("active":2)"));
    table.Send(1, "STATE|1", 110);
    auto finished = table.Send(1, "STATE|1", 112);
    CHECK_THAT(finished, ContainsSubstring(R"("phase":3)"));
    CHECK_THAT(finished, ContainsSubstring(R"("winner":0)"));
    CHECK_THAT(finished, ContainsSubstring(R"("round":1)"));
}
