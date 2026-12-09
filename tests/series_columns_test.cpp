#include "ui/render/series_columns.h"
#include <chrono>
#include <cmath>
#include <iostream>
#include <limits>
#include <numeric>
#include <vector>
#define REQUIRE(x) do{if(!(x)){std::cerr<<"FAIL "<<__LINE__<<": "<<#x<<'\n';return 1;}}while(0)
using namespace pgn::ui;

int main()
{
    const double absent = std::numeric_limits<double>::quiet_NaN();
    const auto reduce = [](const std::vector<double>& x, const std::vector<double>& y, double low, double high, int pixels) {
        return SeriesColumns(x.size(), [&](std::size_t i) { return x[i]; }, [&](std::size_t i) { return y[i]; }, low, high, pixels);
    };
    const auto total = [](const std::vector<SeriesColumn>& columns) {
        return std::accumulate(columns.begin(), columns.end(), std::uint64_t{}, [](std::uint64_t sum, const SeriesColumn& c) { return sum + c.count; });
    };

    // One spike of a single block among 100 000 keeps its true height.
    std::vector<double> x(100000), y(100000, 28.);
    for (std::size_t i = 0; i < x.size(); ++i) x[i] = double(i);
    y[61803] = 31.5;
    y[20000] = 27.25;
    auto columns = reduce(x, y, 0., 99999., 1000);
    REQUIRE(columns.size() == 1000 && total(columns) == 100000);
    double highest = 0., lowest = 99.;
    std::size_t highestIndex = 0, lowestIndex = 0;
    for (const auto& column : columns) {
        REQUIRE(column.low <= column.first && column.first <= column.high && column.low <= column.last && column.last <= column.high);
        REQUIRE(column.firstIndex <= column.lastIndex && y[column.firstIndex] == column.first && y[column.lastIndex] == column.last);
        if (column.high > highest) { highest = column.high; highestIndex = column.highIndex; }
        if (column.low < lowest) { lowest = column.low; lowestIndex = column.lowIndex; }
    }
    REQUIRE(highest == 31.5 && highestIndex == 61803 && lowest == 27.25 && lowestIndex == 20000);

    // Only what is visible is counted; both ends of the range are included.
    columns = reduce(x, y, 1000., 1999., 50);
    REQUIRE(total(columns) == 1000 && columns.front().firstIndex == 1000 && columns.back().lastIndex == 1999 && columns.back().column == 49);

    // Zoomed in: one block per column has low == high and nothing is merged.
    columns = reduce(x, y, 61800., 61810., 1100);
    REQUIRE(columns.size() == 11 && total(columns) == 11);
    for (const auto& column : columns) REQUIRE(column.count == 1 && column.low == column.high && column.firstIndex == column.lastIndex);
    REQUIRE(columns[3].high == 31.5 && columns[3].column == 330);

    // An absent value is never zero and cuts the line.
    std::vector<double> gx{0, 1, 2, 3, 4, 5}, gy{5., 6., absent, absent, 7., 8.};
    columns = reduce(gx, gy, 0., 5., 6);
    REQUIRE(columns.size() == 4 && total(columns) == 4);
    REQUIRE(!columns[0].gapBefore && !columns[1].gapBefore && columns[2].gapBefore && columns[2].first == 7. && !columns[3].gapBefore);
    for (const auto& column : columns) REQUIRE(column.low >= 5.);
    columns = reduce(gx, {absent, absent, absent, absent, absent, absent}, 0., 5., 6);
    REQUIRE(columns.empty());

    // Equal x values (blocks sharing a chain time) stay in one column, all counted.
    columns = reduce({10., 10., 10., 20.}, {1., 9., 4., 2.}, 10., 20., 10);
    REQUIRE(columns.size() == 2 && columns[0].count == 3 && columns[0].first == 1. && columns[0].last == 4. && columns[0].high == 9. && columns[1].column == 9);

    // Degenerate requests draw nothing rather than inventing a column.
    REQUIRE(reduce(x, y, 5., 5., 100).empty() && reduce(x, y, 0., 10., 0).empty() && reduce({}, {}, 0., 1., 10).empty());
    REQUIRE(reduce(x, y, 200000., 300000., 100).empty());

    // The same result whatever the number of pixels the range is split into: counts always add up.
    for (const int pixels : {1, 7, 640, 1920, 3840}) REQUIRE(total(reduce(x, y, 0., 99999., pixels)) == 100000);

    std::vector<double> bx(1000000), by(1000000);
    for (std::size_t i = 0; i < bx.size(); ++i) {
        bx[i] = double(i) * 60.;
        by[i] = 28. + std::sin(double(i) * .001) + (i % 9973 == 0 ? 2. : 0.);
    }
    const auto start = std::chrono::steady_clock::now();
    columns = reduce(bx, by, bx.front(), bx.back(), 1600);
    const auto elapsed = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    REQUIRE(columns.size() == 1600 && total(columns) == 1000000);
    std::cout << "PASS series columns: single-block spike kept among 100000, visible counts exact, one block per column when zoomed, "
                 "absent values cut the line, 1000000 points reduced to 1600 columns in " << elapsed << " ms\n";
    return 0;
}
