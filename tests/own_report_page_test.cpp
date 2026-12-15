// Portable exercise of the exact directory loop used by readOwnReports.
// No Qt, filesystem fixtures, report data or network are needed here.
#include "science/own_report_page.h"

#include <cassert>
#include <cstdio>

using namespace pgn::science::own_reports_detail;

struct Cursor {
    std::size_t nextIndex, length;
    bool hasNext() const { return nextIndex < length; }
    std::size_t next() { assert(hasNext()); return nextIndex++; }
};

int main()
{
    const auto running = [] { return false; };
    Cursor dirs{0, 16385};
    auto report = [](std::size_t index) { return index == 16384; };
    auto first = takeReportPage(dirs, report, running);
    assert(first.files == 0 && first.entries == 16384 && first.more);
    auto last = takeReportPage(dirs, report, running);
    assert(last.files == 1 && last.entries == 1 && !last.more);

    // Every attempted file consumes a place, even a rejected JSON body.
    Cursor invalid{0, 16385};
    std::size_t attempts = 0, accepted = 0, pages = 0;
    do {
        auto next = takeReportPage(invalid, [&](std::size_t index) {
            assert(attempts == index);
            ++attempts;
            if (index == 16384) ++accepted;
            return true;
        }, running);
        ++pages;
        assert(next.entries <= MaxPageEntries && next.files <= MaxPageFiles);
        if (!next.more) break;
    } while (true);
    assert(attempts == 16385 && accepted == 1 && pages == 33);
    Cursor exact{0, MaxPageFiles};
    assert(!takeReportPage(exact, [](auto) { return true; }, running).more);
    Cursor stop{0, 1000000};
    auto interrupted = takeReportPage(stop, report, [&] { return stop.nextIndex == 37; });
    assert(interrupted.cancelled && stop.nextIndex == 37);
    std::puts("Own report pages OK. Last valid file reached after 16384 empty entries and 16384 rejected files.");
}
