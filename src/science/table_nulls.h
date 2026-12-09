#pragma once
// Number Lens · Distribution matrix: do the cells hold more or fewer reports than chance would put there?
//
// The page counts reports in a table (number-line band x block range) and sends that table. Here:
// - the null model deals the reports' column labels at random among them, so every random table keeps the
//   same row totals and column totals as the real one (it asks only whether rows and columns are related);
// - overall: Pearson's chi-square of the real table against the random tables;
// - per cell: the band of the random counts of that cell and the exact (hypergeometric) p-value of the real
//   count, then Holm's correction for the
//   many cells looked at (64 in an 8 x 8 table: one "3 sigma" cell appears by chance far too often).
// Pure C++, deterministic for a given seed.

#include "science/null_models.h"

#include <algorithm>
#include <cmath>

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace pgn::science::tables {

inline constexpr int MaxSide = 16;
inline constexpr std::int64_t MaxReports = 1000000;

using Grid = std::vector<std::vector<std::int64_t>>;

// Rectangular, small, non-negative, not empty.
inline bool valid(const Grid& grid)
{
    if (grid.empty() || grid.size() > std::size_t(MaxSide)) return false;
    std::int64_t total = 0;
    for (const auto& row : grid) {
        if (row.size() != grid[0].size() || row.empty() || row.size() > std::size_t(MaxSide)) return false;
        for (auto n : row) {
            if (n < 0 || n > MaxReports) return false;
            total += n;
        }
    }
    return total > 0 && total <= MaxReports;
}

inline double chiSquare(const Grid& grid)
{
    const std::size_t R = grid.size(), C = grid[0].size();
    std::vector<double> rows(R, 0), cols(C, 0);
    double total = 0;
    for (std::size_t r = 0; r < R; ++r)
        for (std::size_t c = 0; c < C; ++c) {
            rows[r] += double(grid[r][c]);
            cols[c] += double(grid[r][c]);
            total += double(grid[r][c]);
        }
    double chi = 0;
    for (std::size_t r = 0; r < R; ++r)
        for (std::size_t c = 0; c < C; ++c) {
            const double expected = rows[r] * cols[c] / total;
            if (expected > 0) chi += (double(grid[r][c]) - expected) * (double(grid[r][c]) - expected) / expected;
        }
    return chi;
}

// Exact two-sided p-value of a cell count under fixed margins: X ~ Hypergeometric(N, K row, n column),
// twice the smaller tail. NaN when the cell can take a single value (its row or column is empty).
inline double hypergeometricTwoSided(std::int64_t N, std::int64_t K, std::int64_t n, std::int64_t x)
{
    const std::int64_t lo = std::max<std::int64_t>(0, n + K - N), hi = std::min(K, n);
    if (lo >= hi || x < lo || x > hi) return extremes::NaN;
    const auto logChoose = [](double a, double b) { return std::lgamma(a + 1) - std::lgamma(b + 1) - std::lgamma(a - b + 1); };
    const double base = logChoose(double(N), double(n));
    double lower = 0, upper = 0;
    for (std::int64_t k = lo; k <= hi; ++k) {
        const double pk = std::exp(logChoose(double(K), double(k)) + logChoose(double(N - K), double(n - k)) - base);
        if (k <= x) lower += pk;
        if (k >= x) upper += pk;
    }
    return std::min(1.0, 2 * std::min(lower, upper));
}

struct TableTest {
    nulls::Comparison overall;              // chi-square against the random tables
    std::vector<nulls::Comparison> cells;   // row by row
    std::vector<nulls::Look> corrected;     // same order, Holm-corrected over the measurable cells
};

inline TableTest test(const Grid& grid, int worlds = nulls::DefaultWorlds, std::uint64_t seed = nulls::DefaultSeed)
{
    TableTest out;
    if (!valid(grid)) return out;
    const std::size_t R = grid.size(), C = grid[0].size();
    std::vector<int> rowOf, colOf;
    for (std::size_t r = 0; r < R; ++r)
        for (std::size_t c = 0; c < C; ++c)
            for (std::int64_t k = 0; k < grid[r][c]; ++k) {
                rowOf.push_back(int(r));
                colOf.push_back(int(c));
            }
    std::vector<double> chis;
    std::vector<std::vector<double>> counts(R * C);
    nulls::Rng rng(seed);
    Grid world(R, std::vector<std::int64_t>(C, 0));
    for (int w = 0; w < worlds; ++w) {
        nulls::shuffle(colOf, rng);
        for (auto& row : world) std::fill(row.begin(), row.end(), 0);
        for (std::size_t i = 0; i < rowOf.size(); ++i) ++world[std::size_t(rowOf[i])][std::size_t(colOf[i])];
        chis.push_back(chiSquare(world));
        for (std::size_t r = 0; r < R; ++r)
            for (std::size_t c = 0; c < C; ++c) counts[r * C + c].push_back(double(world[r][c]));
    }
    out.overall = nulls::compare(chiSquare(grid), chis);
    std::vector<std::int64_t> rowTotal(R, 0), colTotal(C, 0);
    std::int64_t total = 0;
    for (std::size_t r = 0; r < R; ++r)
        for (std::size_t c = 0; c < C; ++c) {
            rowTotal[r] += grid[r][c];
            colTotal[c] += grid[r][c];
            total += grid[r][c];
        }
    for (std::size_t r = 0; r < R; ++r)
        for (std::size_t c = 0; c < C; ++c) {
            // The band comes from the random tables; the p-value is exact (hypergeometric), so a cell can be
            // shown far beyond chance even after correcting for many cells, which 999 worlds alone cannot do.
            auto cell = nulls::compare(double(grid[r][c]), counts[r * C + c]);
            const double p = hypergeometricTwoSided(total, rowTotal[r], colTotal[c], grid[r][c]);
            const double expected = double(rowTotal[r]) * double(colTotal[c]) / double(total);
            cell.p = p;
            cell.atFloor = false;
            const double magnitude = nulls::sigmasFromP(std::max(p, 1e-300));
            cell.sigmas = std::isfinite(p) ? (double(grid[r][c]) > expected ? magnitude : double(grid[r][c]) < expected ? -magnitude : 0)
                                           : extremes::NaN;
            cell.zone = nulls::zone(cell.sigmas);
            out.cells.push_back(cell);
            out.corrected.push_back({std::to_string(r) + "," + std::to_string(c), cell.p});
        }
    out.corrected = nulls::correctLooks(out.corrected);
    // Keep the sign of each cell's deviation in its corrected sigmas.
    for (std::size_t i = 0; i < out.cells.size(); ++i)
        if (out.cells[i].sigmas < 0 && std::isfinite(out.corrected[i].adjustedSigmas))
            out.corrected[i].adjustedSigmas = -out.corrected[i].adjustedSigmas;
    return out;
}

}  // namespace pgn::science::tables
