#pragma once
#include "ui/rational_formats.h"
#include "wallet/ticket_lease.h"
#include <QHash>
#include <QString>
#include <QVector>
#include <algorithm>
#include <optional>
#include <vector>

// The power of the network, in positions per second: what the graphics cards at work compute (Alex, 24 Dec 2026: "our
// cards run at an ultra stable speed", so must this number). A card runs at a steady speed; blocks do not come steadily.
// Counting the ranges a block brings in ten minutes therefore jumped from 0 to 13 T while the cards never moved.
//
// A miner starts a range each time another one is finished, and the second of each start is signed in the ticket. So the
// positions of the ranges started in an hour, divided by the time between the first and the last of those starts, are the
// speed of that miner, whatever the number of its cards and whether or not a block came.
namespace pgn::ui {

struct RangeStart {
    QString miner;        // the script the ticket is signed for: one identity, one or several cards
    qint64 issued{};      // the second signed in the ticket
    double positions{};   // the length of the range
    bool finished{true};  // its report exists
};

namespace network_power {
// The speed is an average over one hour, as the dashed line of the graph.
inline constexpr qint64 AverageSeconds = 3600;
// How late a start may reach this computer: two minutes on the network (SKEW in self_reservations.py: a ticket older than
// that is refused) and one between two readings of the list.
inline constexpr qint64 LateSeconds = 180;
// A miner is gone once this many of its usual waits passed without a start: two whole ranges are missing.
inline constexpr int MissedWaits = 3;

// The wait one meets at a random moment: the median of the waits, each counted for the time it lasts. The tickets taken in
// one go when a miner opens (one per card, then the next one of each) last no time and weigh nothing.
inline qint64 usualWait(std::vector<qint64> waits)
{
    if (waits.empty()) return 0;
    std::sort(waits.begin(), waits.end());
    qint64 total = 0, reached = 0;
    for (const auto wait : waits) total += wait;
    for (const auto wait : waits)
        if (2 * (reached += wait) >= total) return wait;
    return waits.back();
}

// The starts of one miner between two silences.
struct Stretch {
    qsizetype first{}, last{}, stock{}; // stock: the start from which each new one means a range finished
    qint64 end{}, usual{};              // the time it is known to work until
    bool measured{};
};

class Miner {
public:
    Miner(QVector<RangeStart> starts, qint64 now) : starts_(std::move(starts))
    {
        std::stable_sort(starts_.begin(), starts_.end(), [](const auto& a, const auto& b) { return a.issued < b.issued; });
        now = std::max(now, starts_.last().issued);
        for (const auto& start : starts_) finished_.push_back(finished_.back() + start.finished);
        qsizetype first = 0;
        for (qsizetype i = 0; i < starts_.size(); ++i) {
            const bool newest = i + 1 == starts_.size();
            const qint64 silence = (newest ? now : starts_[i + 1].issued) - starts_[i].issued;
            // No card holds a range longer than its reservation.
            bool pause = silence > wallet::reservedSeconds(starts_[i].issued);
            auto stretch = read(first, i, silence);
            if (!pause && stretch.measured && silence > allowed(stretch.usual)) {
                // A fast card may have left a slower one alone: the waits that follow tell.
                std::vector<qint64> after;
                for (qsizetype j = i + 1; j + 1 < starts_.size() && starts_[j].issued <= starts_[i + 1].issued + AverageSeconds; ++j)
                    after.push_back(starts_[j + 1].issued - starts_[j].issued);
                pause = silence > allowed(usualWait(std::move(after)));
            }
            if (!pause && !newest) continue;
            // Gone: it worked one usual wait after its last start, the time of the range it had begun.
            stretch.end = pause ? starts_[i].issued + std::min(silence, stretch.usual) : now;
            stretches_.push_back(stretch);
            first = i + 1;
        }
    }

    // Nothing when the miner is not at work at this time; below zero when it works at a speed not measured yet.
    std::optional<double> at(qint64 time) const
    {
        for (auto stretch = stretches_.rbegin(); stretch != stretches_.rend(); ++stretch) {
            if (time < starts_[stretch->first].issued) continue;
            if (time > stretch->end) return {};
            // Back after a silence: the speed of the last time until two starts tell the new one.
            for (auto known = stretch; known != stretches_.rend(); ++known)
                if (known->measured) return speed(*known, time);
            return -1.;
        }
        return {};
    }

private:
    static qint64 allowed(qint64 usual) { return MissedWaits * usual + LateSeconds; }

    Stretch read(qsizetype first, qsizetype last, qint64 silence) const
    {
        Stretch out{first, last, last, 0, 0, false};
        std::vector<qint64> waits;
        qint64 longest = LateSeconds;
        const bool finished = finished_[last + 1] > finished_[first];
        // The newest hour is enough to know a usual wait.
        for (qsizetype i = last; i > first && (waits.empty() || starts_[last].issued - starts_[i].issued < AverageSeconds); --i) {
            waits.push_back(starts_[i].issued - starts_[i - 1].issued);
            longest = std::max(longest, waits.back());
        }
        // The silence after the last start counts as a wait too, or tickets taken in one go would read as ranges computed.
        waits.push_back(std::min(silence, longest));
        out.usual = usualWait(std::move(waits));
        for (qsizetype i = first; i < last; ++i)
            if (2 * (starts_[i + 1].issued - starts_[i].issued) >= out.usual) {
                out.stock = i;
                break;
            }
        out.measured = finished && out.stock < last && starts_[last].issued > starts_[out.stock].issued;
        return out;
    }

    // The last start at or before this time, between these two; the first one when all are later.
    qsizetype lastStart(qsizetype first, qsizetype last, qint64 time) const
    {
        const auto after = std::upper_bound(starts_.cbegin() + first, starts_.cbegin() + last + 1, time,
                                            [](qint64 at, const RangeStart& start) { return at < start.issued; });
        return std::max(first, qsizetype(after - starts_.cbegin()) - 1);
    }

    double speed(const Stretch& stretch, qint64 time) const
    {
        // The hour before this time; the first hour of a stretch is read whole.
        const qint64 until = std::max(time, starts_[stretch.stock].issued + AverageSeconds);
        const qsizetype to = lastStart(stretch.stock + 1, stretch.last, until);
        const qsizetype from = lastStart(stretch.stock, to - 1, starts_[to].issued - AverageSeconds);
        double positions = 0.;
        for (qsizetype i = from; i < to; ++i) positions += starts_[i].positions;
        return positions / double(std::max<qint64>(1, starts_[to].issued - starts_[from].issued));
    }

    QVector<RangeStart> starts_;
    std::vector<qsizetype> finished_{0};  // how many ranges were finished before each start
    std::vector<Stretch> stretches_;
};
}

// The one number every screen shows. since: every start is known from this time on. now: when the list was last read.
// Nothing (never 0) where the starts are not known, or while no speed is measured yet; 0 only when nobody works.
inline std::vector<std::optional<double>> workingPower(const QVector<RangeStart>& starts, qint64 since, qint64 now,
                                                       const std::vector<qint64>& times)
{
    std::vector<std::optional<double>> out(times.size());
    QHash<QString, QVector<RangeStart>> byMiner;
    for (const auto& start : starts)
        if (!start.miner.isEmpty() && start.issued > 0 && start.positions > 0. &&
            start.issued <= now + network_power::LateSeconds)
            byMiner[start.miner].append(start);
    if (byMiner.isEmpty()) return out;
    std::vector<network_power::Miner> miners;
    miners.reserve(std::size_t(byMiner.size()));
    for (auto it = byMiner.begin(); it != byMiner.end(); ++it) miners.emplace_back(std::move(it.value()), now);
    for (std::size_t i = 0; i < times.size(); ++i) {
        const qint64 time = std::min(times[i], now);
        if (time < since) continue;
        double sum = 0.;
        int measured = 0, waiting = 0;
        for (const auto& miner : miners)
            if (const auto speed = miner.at(time)) {
                if (*speed < 0.) ++waiting;
                else sum += *speed, ++measured;
            }
        if (measured || !waiting) out[i] = sum;
    }
    return out;
}

// The one way every screen writes this number.
inline QString networkPowerText(std::optional<double> power)
{
    return power ? reportedRateText(QString::number(*power, 'f', 0), 1) : QStringLiteral("no reading");
}

}  // namespace pgn::ui
