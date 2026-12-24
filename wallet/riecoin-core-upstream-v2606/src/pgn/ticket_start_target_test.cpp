// Copyright (c) 2026 The PGN developers. MIT.
// The target of the start of a ticket judges all its gaps (Alex, 24 Dec 2026): which block gives it.
#include <pgn/ticket_start_target.h>

#include <cstdio>
#include <functional>
#include <vector>

using namespace pgn::core;

const std::function<std::string(const char*)> G_TRANSLATION_FUN{nullptr};

static int failures{0};
static void Need(bool held, const char* what)
{
    if (held) return;
    std::printf("FAILED: %s\n", what);
    ++failures;
}

int main()
{
    // Block n carries the time 1,800,000,000 + 600 n, but block 40, dated twenty minutes ahead.
    constexpr int64_t origin{1800000000};
    std::vector<CBlockIndex> chain(101);
    for (int n = 0; n <= 100; ++n) {
        chain[n].nHeight = n;
        chain[n].pprev = n ? &chain[n - 1] : nullptr;
        chain[n].nTime = uint32_t(origin + 600 * n + (n == 40 ? 1200 : 0));
    }
    auto rules = ColourGoldRules;
    rules.ticket_target_from = origin;
    const auto at = [&](int placed, int64_t issued) {
        return TicketStartBlock(rules, chain[placed], uint64_t(issued + 7200), 1).value_or(-1);
    };
    Need(at(50, origin + 600 * 45) == 45, "a ticket started with block 45 as its tip");
    Need(at(50, origin + 600 * 45 + 599) == 45, "still 45 a second before block 46");
    Need(at(50, origin + 600 * 46) == 46, "46 from its own time on");
    Need(at(50, origin + 600 * 40) == 39 && at(50, origin + 600 * 41) == 41, "a block dated ahead is not the tip of an earlier start");
    Need(at(50, origin + 600 * 90) == 50, "a start in the future: the parent of the block that places the report");
    Need(at(50, origin) == 32, "a start signed far back counts as three hours before");
    Need(at(50, origin + 600 * 45) == at(47, origin + 600 * 45), "the same block, wherever the report is placed");
    Need(TicketStartBlock(rules, chain[50], 5, 1).value_or(-1) == 32, "a reservation without a length");
    Need(TicketStartBlock(rules, chain[50], ~uint64_t{0}, 1).value_or(-1) == 50, "an end beyond every clock");
    Need(TicketStartBlock(rules, chain[2], uint64_t(origin + 1), 1).value_or(-1) == 0, "never below the first block");
    rules.ticket_target_from = chain[50].GetMedianTimePast() + 1;
    Need(at(50, origin + 600 * 45) == -1 && at(51, origin + 600 * 45) == 45, "from its time on, for reports placed after it");
    rules.ticket_target_from = 0;
    Need(at(50, origin + 600 * 45) == -1, "0: the rule does not hold");
    if (failures) return 1;
    std::puts("ticket-start-target: ok");
    return 0;
}
