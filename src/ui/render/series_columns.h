#pragma once
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace pgn::ui {
// What one column of screen pixels holds of a series.
//
// A screen has far fewer columns than a chain has blocks. Instead of averaging,
// or keeping one point in N, each column remembers the first, the last, the
// lowest and the highest value that fall in it. Drawing a vertical stroke from
// low to high and joining last to the next first shows every extreme: a spike
// of one block among a million still reaches its true height.
struct SeriesColumn {
    int column{};                 // 0 .. pixels-1
    double first{}, last{}, low{}, high{};
    std::uint32_t count{};        // values in this column; absent ones are not counted
    std::size_t firstIndex{}, lastIndex{}, lowIndex{}, highIndex{};
    bool gapBefore{};             // an absent value separates this column from the previous one
};

// Index of the first element whose x is not below `value`. x must not decrease.
template <class XAt>
std::size_t SeriesLowerBound(std::size_t size, const XAt& xAt, double value)
{
    std::size_t low = 0, high = size;
    while (low < high) {
        const std::size_t middle = low + (high - low) / 2;
        if (xAt(middle) < value) low = middle + 1;
        else high = middle;
    }
    return low;
}

// Reduces the elements with minX <= x <= maxX to at most `pixels` columns.
// xAt(i) must not decrease with i. yAt(i) may be NaN: the element is absent, it
// is never read as zero, and it cuts the line (gapBefore on the next column).
template <class XAt, class YAt>
std::vector<SeriesColumn> SeriesColumns(std::size_t size, const XAt& xAt, const YAt& yAt,
                                        double minX, double maxX, int pixels)
{
    std::vector<SeriesColumn> columns;
    if (size == 0 || pixels < 1 || !(maxX > minX)) return columns;
    columns.reserve(std::size_t(pixels));
    const double scale = double(pixels) / (maxX - minX);
    bool gap = false;
    for (std::size_t index = SeriesLowerBound(size, xAt, minX); index < size; ++index) {
        const double x = xAt(index);
        if (x > maxX) break;
        const double y = yAt(index);
        if (!(y == y)) {
            gap = true;
            continue;
        }
        int column = int((x - minX) * scale);
        if (column >= pixels) column = pixels - 1; // x == maxX belongs to the last column
        if (columns.empty() || columns.back().column != column) {
            columns.push_back({column, y, y, y, y, 1, index, index, index, index, gap});
        } else {
            // An absent value inside a column cuts nothing on screen: the stroke spans its values.
            auto& current = columns.back();
            current.last = y;
            current.lastIndex = index;
            if (y < current.low) {
                current.low = y;
                current.lowIndex = index;
            }
            if (y > current.high) {
                current.high = y;
                current.highIndex = index;
            }
            ++current.count;
        }
        gap = false;
    }
    return columns;
}
}
