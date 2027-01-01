#pragma once

// Inputs and bridge packet of the "Extremes per ticket" screen (Number Lens).
//
// Two sources, never mixed:
//  - chain: the gaps published in the coinbases of the current chain (Gold gap
//    and near misses). They are grouped by ticket on the chain's ticket grid. A
//    near miss is published when its merit reaches the merit target of the moment
//    its card started, minus 3. The chain tells which block published a gap, not
//    when the card started: each ticket's list is taken as complete above the
//    highest target of the PublicationReach blocks before, minus 3.
//    Claims arrive over several blocks: tickets with a gap published in the last
//    RecentBlocks blocks are left out, and counted.
//  - own: this machine's own range reports (100 retained pairs each), labelled
//    OwnReportLabel. They never leave this machine.

#include "science/gap_extremes.h"
#include "science/rhythms.h"
#include "science/own_reports.h"
#include "science/published_gaps.h"

#include <QJsonArray>

#include <algorithm>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSet>
#include <QString>
#include <QStringList>

#include <boost/multiprecision/cpp_int.hpp>

#include <cmath>
#include <map>
#include <vector>

namespace pgn::science {

inline constexpr int ExtremesRecentBlocks = 20;
inline constexpr int PublicationReach = 200;  // no near miss of the first 2,026 blocks lies outside (1 Jan 2027)
inline constexpr int ExtremesMaxPlotPoints = 1200;

struct ExtremeInput {
    std::vector<extremes::Ticket> tickets;
    double lnX = extremes::NaN, width = extremes::NaN;
    QJsonObject counts;  // honest counters, shown as they are
    QString orderLabel;  // what "order" means for the windows
    QString error;       // why nothing can be analysed
    // The exact lower prime and the length of every gap kept above, for Residue maps (study of 9 Dec 2026, step 9).
    std::vector<std::pair<QString, quint64>> pairs;
    // The merit (gap / ln p) of each ticket's largest gap, in the order of `tickets`, for Merit over your tickets.
    std::vector<double> topMerits;
    std::vector<QString> topLowers;  // the exact lower prime of each ticket's largest gap, same order
    std::vector<double> places;  // each ticket's number on the number line, same order (published gaps only)
    // The 100 positional counts of each own report (large gaps per hundredth of the ticket), for Rhythms (step 10).
    std::vector<std::vector<double>> positional;
    // For each row of `positional`, how many integers coprime to 30030 each hundredth holds (empty when unknown).
    std::vector<std::vector<double>> positionalWheel;
    // For each ticket of `tickets`, where its listed gaps sit, as fractions of the ticket, for Spacing of large gaps.
    std::vector<std::vector<double>> placements;
};

namespace extremes_detail {
using boost::multiprecision::cpp_int;

inline bool decimal(const QString& text)
{
    static const QRegularExpression pattern(QStringLiteral("\\A(0|[1-9][0-9]{0,79})\\z"));
    return pattern.match(text).hasMatch();
}
inline double logOf(const cpp_int& value) { return std::log(value.convert_to<double>()); }
inline QJsonValue number(double value, double unit = 0.001)
{
    if (!std::isfinite(value)) return QJsonValue();
    return std::round(value / unit) * unit;
}
inline QJsonArray estimate(const extremes::Estimate& e)
{
    return {number(e.value), number(e.low), number(e.high)};
}
// A null model as every Number Lens tool will select it: its key and its Gumbel.
struct NullModel {
    QString key, name;
    extremes::Prediction gumbel;
};

// A fit, with its distance to each null model in standard errors (shape: distance to 0, Gumbel).
inline QJsonObject fit(const extremes::Fit& f, bool shape, const std::vector<NullModel>& nulls = {})
{
    if (!f.ok) return {{"ok", false}};
    QJsonObject out{{"ok", true}, {"tickets", f.tickets}, {"gaps", qint64(f.gaps)}, {"short", f.shortTickets},
                    {"loglik", number(f.logLikelihood)}, {"location", estimate(f.location)}, {"scale", estimate(f.scale)}};
    if (shape) out.insert("shape", estimate(f.shape));
    QJsonObject sigmas;
    for (const auto& model : nulls) {
        QJsonObject z{{"location", number(extremes::deviationSigmas(f.location, model.gumbel.location), 0.01)},
                      {"scale", number(extremes::deviationSigmas(f.scale, model.gumbel.scale), 0.01)}};
        if (shape) z.insert("shape", number(extremes::deviationSigmas(f.shape, 0), 0.01));
        sigmas.insert(model.key, z);
    }
    if (!nulls.empty()) out.insert("sigmas", sigmas);
    return out;
}
// Evenly spaced indices into a sorted list, so that large samples stay drawable.
inline std::vector<std::size_t> thin(std::size_t n, std::size_t limit)
{
    std::vector<std::size_t> idx;
    if (n <= limit) {
        for (std::size_t i = 0; i < n; ++i) idx.push_back(i);
        return idx;
    }
    for (std::size_t i = 0; i < limit; ++i) idx.push_back(std::size_t(std::llround(double(i) * double(n - 1) / double(limit - 1))));
    return idx;
}
inline QJsonArray pick(const std::vector<double>& values, const std::vector<std::size_t>& idx, double unit = 0.01)
{
    QJsonArray out;
    for (const auto i : idx) out.append(i < values.size() ? number(values[i], unit) : QJsonValue());
    return out;
}
}  // namespace extremes_detail

// Tickets from the published gaps. origin and width are the chain's ticket grid
// (range_origin, ticket_width); revealedStarts are the starts of revealed tickets.
inline ExtremeInput chainExtremeInput(const PublishedGapSnapshot& snapshot, const QString& origin, const QString& width,
                                      const QStringList& revealedStarts, int recentBlocks = ExtremesRecentBlocks)
{
    using namespace extremes_detail;
    ExtremeInput input;
    input.orderLabel = QStringLiteral("Block of first publication");
    input.counts = QJsonObject{{"blocks", snapshot.height}, {"gold_blocks", snapshot.goldBlocks},
                               {"unreadable_blocks", int(snapshot.unreadableHeights.size())},
                               {"published_gaps", int(snapshot.gaps.size())}, {"recent_blocks", recentBlocks}};
    if (!decimal(origin) || !decimal(width) || cpp_int(width.toStdString()) <= 0) {
        input.error = QStringLiteral("The chain did not state its ticket grid.");
        return input;
    }
    const cpp_int base(origin.toStdString()), unit(width.toStdString());
    struct Group {
        std::vector<double> gaps;
        std::vector<std::pair<QString, quint64>> pairs;
        QString topLower;
        QSet<QString> lowers;
        int first = 0, last = 0;
        double logLower = 0;
        double selected = extremes::NaN;  // the smallest Gold target of the ticket, in gaps: why it is on the chain
    };
    std::map<cpp_int, Group> groups;
    quint64 smallest = 0;
    int outside = 0;
    QSet<QString> winners;
    int others = 0;  // the first block that published a ticket without a Gold: before it, the chain shows winners only
    for (const auto& gap : snapshot.gaps)
        if (gap.kind == PublishedGap::Kind::Gold) winners.insert(gap.request);
    for (const auto& gap : snapshot.gaps)
        if (!winners.contains(gap.request) && (others == 0 || gap.height < others)) others = gap.height;
    input.counts.insert("winners_only_until", std::max(0, others - 1));
    for (const auto& gap : snapshot.gaps) {
        if (!decimal(gap.lower) || gap.gap == 0) continue;
        const cpp_int lower(gap.lower.toStdString());
        if (lower < base) {
            ++outside;
            continue;
        }
        auto& group = groups[(lower - base) / unit];
        if (group.lowers.contains(gap.lower)) continue;  // the same gap published twice
        group.lowers.insert(gap.lower);
        if (group.gaps.empty()) group.first = group.last = gap.height;
        group.first = std::min(group.first, gap.height);
        group.last = std::max(group.last, gap.height);
        if (group.gaps.empty() || double(gap.gap) > *std::max_element(group.gaps.begin(), group.gaps.end())) {
            group.logLower = logOf(lower);
            group.topLower = gap.lower;
        }
        group.gaps.push_back(double(gap.gap));
        group.pairs.emplace_back(gap.lower, quint64(gap.gap));
        // A ticket reaches the chain through its Gold: the target of the block that published it, times ln p.
        if (gap.kind == PublishedGap::Kind::Gold && gap.height >= 1) {
            const int q = snapshot.targetsQ16.value(gap.height - 1, -1);
            if (q > 0) {
                const double t = double(q) / 65536.0 * logOf(lower);
                if (!std::isfinite(group.selected) || t < group.selected) group.selected = t;
            }
        }
        smallest = smallest == 0 ? gap.gap : std::min(smallest, gap.gap);
    }
    QSet<QString> revealed;
    int revealedWithout = 0;
    for (const auto& start : revealedStarts) {
        if (!decimal(start)) continue;
        const cpp_int s(start.toStdString());
        if (s < base) continue;
        const cpp_int index = (s - base) / unit;
        if (revealed.contains(QString::fromStdString(index.str()))) continue;
        revealed.insert(QString::fromStdString(index.str()));
        if (!groups.count(index)) ++revealedWithout;
    }
    // The gaps above which the list of a ticket is complete. One floor for every ticket, the smallest gap of the chain, read
    // as missing the gaps that a ticket started at a higher target never had to publish (1 Jan 2027).
    double highestFloor = extremes::NaN, lowestFloor = extremes::NaN;
    const auto floorOf = [&](const Group& group) {
        int target = 0;
        for (int height = std::max(1, group.first - PublicationReach); height <= group.last; ++height)
            target = std::max(target, snapshot.targetsQ16.value(height - 1, -1));
        // The gaps are even: one just below the limit is left out, never one that should be there.
        return target > 0 ? std::ceil((double(target) / 65536.0 - 3) * group.logLower) - 1 : double(smallest) - 1;
    };
    int recent = 0;
    double logSum = 0;
    for (auto& [index, group] : groups) {
        if (group.last > snapshot.height - recentBlocks) {
            ++recent;
            continue;
        }
        std::sort(group.gaps.begin(), group.gaps.end(), std::greater<>());
        const double floor = floorOf(group);
        if (!(floor >= lowestFloor)) lowestFloor = floor;
        if (!(floor <= highestFloor)) highestFloor = floor;
        // Once the chain publishes the tickets without a Gold too, none is there because of its Gold.
        input.tickets.push_back({group.gaps, floor, double(group.first), others ? extremes::NaN : group.selected});
        input.topMerits.push_back(group.logLower > 0 ? group.gaps.front() / group.logLower : extremes::NaN);
        input.topLowers.push_back(group.topLower);
        input.places.push_back(cpp_int(index + 1).convert_to<double>());
        input.pairs.insert(input.pairs.end(), group.pairs.begin(), group.pairs.end());
        std::vector<double> placed;
        const cpp_int ticketStart = base + index * unit;
        for (const auto& [lower, length] : group.pairs)
            placed.push_back(cpp_int(cpp_int(lower.toStdString()) - ticketStart).convert_to<double>() / unit.convert_to<double>());
        input.placements.push_back(std::move(placed));
        logSum += group.logLower;
    }
    if (!input.tickets.empty()) input.lnX = logSum / double(input.tickets.size());
    input.width = unit.convert_to<double>();
    input.counts.insert("tickets_with_gaps", int(groups.size()));
    input.counts.insert("tickets_used", int(input.tickets.size()));
    input.counts.insert("recent_excluded", recent);
    input.counts.insert("revealed_without_gaps", revealedWithout);
    input.counts.insert("outside_grid", outside);
    const auto shown = [](double floor) { return std::isfinite(floor) ? QJsonValue(qint64(floor) + 1) : QJsonValue(); };
    input.counts.insert("publication_floor", shown(lowestFloor));
    input.counts.insert("publication_floor_high", shown(highestFloor));
    input.counts.insert("ticket_width", width);
    return input;
}

// Tickets from this machine's own reports: the 100 retained pairs of each.
inline ExtremeInput ownExtremeInput(const OwnReportScan& scan)
{
    using namespace extremes_detail;
    ExtremeInput input;
    input.orderLabel = QStringLiteral("Position on the number line");
    input.counts = QJsonObject{{"reports", int(scan.reports.size())}, {"skipped", int(scan.skipped.size())}};
    if (scan.hidden) {
        input.error = QStringLiteral("Your own reports are hidden by the project's policy.");
        return input;
    }
    QString width;
    int mixed = 0, pairs = 0;
    double logSum = 0;
    for (const auto& report : scan.reports) {
        if (report.counts.size() == 100) {
            std::vector<double> row;
            for (const auto& count : report.counts) row.push_back(count.toDouble());
            input.positional.push_back(std::move(row));
            std::vector<double> wheel;
            if (decimal(report.start) && decimal(report.positions) && report.positions.size() <= 19) {
                const cpp_int start(report.start.toStdString());
                rhythms::WheelStart at;
                at.mod = cpp_int(start % rhythms::WheelModulus).convert_to<std::uint64_t>();
                for (const std::uint32_t q : rhythms::outerPrimes()) at.residues.push_back(cpp_int(start % q).convert_to<std::uint32_t>());
                wheel = rhythms::sieveWheel(at, report.positions.toULongLong());
            }
            input.positionalWheel.push_back(std::move(wheel));
        }
        if (report.best.isEmpty() || !decimal(report.start) || !decimal(report.positions)) continue;
        if (width.isEmpty()) width = report.positions;
        if (report.positions != width) {
            ++mixed;  // one block size per fit
            continue;
        }
        extremes::Ticket ticket;
        const OwnGap* top = nullptr;
        for (const auto& gap : report.best) {
            ticket.gaps.push_back(double(gap.gap));
            if (!top || gap.gap > top->gap) top = &gap;
        }
        std::sort(ticket.gaps.begin(), ticket.gaps.end(), std::greater<>());
        ticket.order = cpp_int(report.start.toStdString()).convert_to<double>();
        pairs += int(report.best.size());
        for (const auto& gap : report.best)
            if (decimal(gap.lower)) input.pairs.emplace_back(gap.lower, quint64(gap.gap));
        {
            std::vector<double> placed;
            const cpp_int start(report.start.toStdString()), positions(report.positions.toStdString());
            for (const auto& gap : report.best)
                if (decimal(gap.lower) && positions > 0)
                    placed.push_back(cpp_int(cpp_int(gap.lower.toStdString()) - start).convert_to<double>() / positions.convert_to<double>());
            input.placements.push_back(std::move(placed));
        }
        const double logTop = logOf(cpp_int(top->lower.toStdString()));
        logSum += logTop;
        input.topMerits.push_back(logTop > 0 ? double(top->gap) / logTop : extremes::NaN);
        input.topLowers.push_back(top->lower);
        input.tickets.push_back(std::move(ticket));
    }
    if (!input.tickets.empty()) {
        input.lnX = logSum / double(input.tickets.size());
        input.width = cpp_int(width.toStdString()).convert_to<double>();
    }
    input.counts.insert("tickets_used", int(input.tickets.size()));
    input.counts.insert("retained_pairs", pairs);
    input.counts.insert("other_widths", mixed);
    if (!width.isEmpty()) input.counts.insert("ticket_width", width);
    return input;
}

// PGN_NUMBER_LENS_EXTREMES_V1: everything the page draws, already computed.
inline QJsonObject extremesPacket(const QString& source, const ExtremeInput& input, const extremes::Analysis& a,
                                  std::uint64_t seed = extremes::DefaultSeed, int resamples = 200)
{
    using namespace extremes_detail;
    static const char* statuses[] = {"empty", "too_few", "ready"};
    QJsonObject packet{{"channel", "extremes"}, {"schema", "PGN_NUMBER_LENS_EXTREMES_V1"}, {"source", source},
                       {"status", statuses[int(a.status)]}, {"tickets", a.tickets}, {"gaps", qint64(a.gaps)},
                       {"ln_x", number(input.lnX, 1e-6)}, {"order_label", input.orderLabel}, {"counts", input.counts},
                       {"min_fit_tickets", extremes::MinFitTickets}, {"min_shape_tickets", extremes::MinShapeTickets},
                       {"seed", QString::number(seed)}, {"resamples", resamples}};
    if (source == "own") packet.insert("label", OwnReportLabel);
    const auto idx = thin(a.maxima.size(), ExtremesMaxPlotPoints);
    packet.insert("thinned", idx.size() < a.maxima.size());
    if (!a.maxima.empty()) packet.insert("largest_gap", *std::max_element(a.maxima.begin(), a.maxima.end()));
    packet.insert("maxima", pick(a.maxima, idx));
    packet.insert("reduced", pick(a.reduced, idx, 1e-4));
    packet.insert("cramer", QJsonObject{{"location", number(a.cramer.location)}, {"scale", number(a.cramer.scale)}});
    packet.insert("granville", QJsonObject{{"location", number(a.granville.location)}, {"scale", number(a.granville.scale)},
                                           {"sieve_limit", a.granvilleModel.sieveLimit}, {"rho", number(a.granvilleModel.rho, 1e-6)}});
    QJsonArray granvilleLine;
    if (!a.granvilleModel.tail.empty())
        for (const auto i : idx) granvilleLine.append(number(a.granvilleModel.tail.quantile(std::exp(-a.reduced[i])), 0.01));
    // The null models in the shape the shared null-model selector of the tab will take.
    const std::vector<NullModel> nulls{{"cramer", QStringLiteral("Cramér"), a.cramer},
                                       {"granville", QStringLiteral("Granville"), a.granville}};
    QJsonArray models;
    for (const auto& model : nulls) {
        QJsonArray line;
        if (model.key == "cramer")
            for (const auto i : idx) line.append(number(a.cramer.location + a.cramer.scale * a.reduced[i], 0.01));
        else line = granvilleLine;
        models.append(QJsonObject{{"key", model.key}, {"name", model.name}, {"location", number(model.gumbel.location)},
                                  {"scale", number(model.gumbel.scale)}, {"line", line},
                                  {"simulated", pick(model.key == "cramer" ? a.nullCramer : a.nullGranville, idx)}});
    }
    packet.insert("nulls", models);
    if (!a.band.low.empty())
        packet.insert("band", QJsonObject{{"low", pick(a.band.low, idx)}, {"high", pick(a.band.high, idx)},
                                          {"resamples", a.band.resamples}, {"shape", estimate(a.band.shape)}});
    QJsonArray ranks;
    for (const auto& rank : a.ranks) {
        QJsonArray windows;
        for (const auto& w : rank.windows)
            windows.append(QJsonObject{{"from", number(w.firstOrder, 1)}, {"to", number(w.lastOrder, 1)}, {"tickets", w.tickets},
                                       {"gumbel", fit(w.gumbel, false, nulls)}, {"gev", fit(w.gev, true, nulls)}});
        ranks.append(QJsonObject{{"r", rank.r}, {"gumbel", fit(rank.gumbel, false, nulls)}, {"gev", fit(rank.gev, true, nulls)},
                                 {"windows", windows}});
    }
    packet.insert("ranks", ranks);
    return packet;
}

// The whole computation for one source: blocking, run it on a worker thread.
inline QJsonObject extremesFor(const QString& source, const ExtremeInput& input, extremes::Options options = {})
{
    if (!input.error.isEmpty())
        return {{"channel", "extremes"}, {"source", source}, {"status", "unavailable"}, {"error", input.error}, {"counts", input.counts}};
    options.lnX = input.lnX;
    options.width = input.width;
    return extremesPacket(source, input, extremes::analyse(input.tickets, options), options.seed, options.resamples);
}

}  // namespace pgn::science
