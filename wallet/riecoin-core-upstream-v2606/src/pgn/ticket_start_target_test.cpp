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
        const auto start = TicketStartOf(rules, chain[placed], chain[placed].GetBlockTime() + 600, uint64_t(issued + 7200), 1);
        return start ? start->height : -1;
    };
    Need(at(50, origin + 600 * 45) == 45, "a ticket started with block 45 as its tip");
    Need(at(50, origin + 600 * 45 + 599) == 45, "still 45 a second before block 46");
    Need(at(50, origin + 600 * 46) == 46, "46 from its own time on");
    Need(at(50, origin + 600 * 40) == 39 && at(50, origin + 600 * 41) == 41, "a block dated ahead is not the tip of an earlier start");
    Need(at(50, origin + 600 * 90) == 50, "a start in the future: the parent of the block that places the report");
    Need(at(50, origin) == 32, "a start signed far back counts as three hours before");
    Need(at(50, origin + 600 * 45) == at(47, origin + 600 * 45), "the same block, wherever the report is placed");
    const auto signed_end = [&](int placed, uint64_t deadline) { return TicketStartOf(rules, chain[placed], chain[placed].GetBlockTime() + 600, deadline, 1)->height; };
    Need(signed_end(50, 5) == 32, "a reservation without a length");
    Need(signed_end(50, ~uint64_t{0}) == 50, "an end beyond every clock");
    Need(signed_end(2, uint64_t(origin + 1)) == 0, "never below the first block");
    rules.ticket_target_from = chain[50].GetMedianTimePast() + 1;
    Need(at(50, origin + 600 * 45) == -1 && at(51, origin + 600 * 45) == 45, "from its time on, for reports placed after it");
    rules.ticket_target_from = 0;
    Need(at(50, origin + 600 * 45) == -1, "0: the rule does not hold");

    // No block for four hours after block 100. The report of a ticket that started `after` seconds later is placed in
    // the next block, at `placed` seconds.
    rules.ticket_target_from = rules.steady_target_from = rules.settled_target_from = origin;
    const int64_t tip = chain[100].GetBlockTime();
    const auto start = [&](int64_t after, int64_t placed) {
        return *TicketStartOf(rules, chain[100], tip + placed, uint64_t(tip + after + 7200), 1);
    };
    Need(start(0, 14400) == TicketStart{100} && start(2999, 14400) == TicketStart{100}, "45 minutes and the first step: no wait");
    Need(start(3000, 14400) == TicketStart{100, 300} && start(3299, 14400) == TicketStart{100, 300}, "50 minutes: five count");
    Need(start(3300, 14400) == TicketStart{100, 600} && start(14400, 14400) == TicketStart{100, 11700}, "five minutes at a time");
    Need(start(86400, 4000) == TicketStart{100, 1200}, "a start in the future waited until the block that places it, no longer");
    Need(start(86400, 2000) == TicketStart{100}, "nor a start in the future with no wait at all");
    Need(start(-10800, 14400).waited == 0 && start(-10800, 14400).height == 82, "a start signed three hours back waited for nothing");
    for (int n = 80; n <= 100; ++n) chain[n].nTime += 5000; // An hour and a half between blocks 79 and 80.
    const auto between = [&](int64_t after) {
        return *TicketStartOf(rules, chain[90], chain[90].GetBlockTime() + 600, uint64_t(chain[79].GetBlockTime() + after + 7200), 1);
    };
    Need(between(5000) == TicketStart{79, 2100} && between(5600) == TicketStart{80}, "a long wait already over");
    rules.settled_target_from = chain[79].GetMedianTimePast() + 1;
    Need(between(5000) == TicketStart{79}, "a block before the rule: no wait");
    rules.settled_target_from = 0;
    Need(start(14400, 14400) == TicketStart{100}, "0: no wait");
    if (failures) return 1;
    std::puts("ticket-start-target: ok");
    return 0;
}
