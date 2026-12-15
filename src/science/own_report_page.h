#pragma once

#include <cstddef>

namespace pgn::science::own_reports_detail {

// One pass in directory order. Bound metadata work even in an empty tree,
// and bound report reads even if every file is invalid. No history vector.
inline constexpr std::size_t MaxPageEntries = 16384;
inline constexpr std::size_t MaxPageFiles = 512;

struct PageProgress {
    std::size_t entries = 0;
    std::size_t files = 0;
    bool more = false;
    bool cancelled = false;
};

template<class Cursor, class Inspect, class Stop>
PageProgress takeReportPage(Cursor& cursor, Inspect inspect, Stop stop)
{
    PageProgress page;
    while (page.entries < MaxPageEntries && page.files < MaxPageFiles) {
        if (stop()) {
            page.cancelled = true;
            return page;
        }
        if (!cursor.hasNext()) return page;
        ++page.entries;
        if (inspect(cursor.next())) ++page.files;
    }
    page.more = cursor.hasNext();
    return page;
}

}  // namespace pgn::science::own_reports_detail
