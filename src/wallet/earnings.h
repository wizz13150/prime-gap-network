#pragma once
#include "ui/reward_store.h"
#include <QDate>
#include <QDateTime>
#include <QList>
#include <QStringList>
#include <algorithm>
#include <array>
#include <memory>
#include <optional>

// What mining has paid to a wallet, and for what. The Explorer has read every block already and keeps each reward with the
// script it pays: this only opens that file to read it, so the Mining wallet, whose own history stops at its latest
// entries, has its whole past too. No key, no address leaves; nothing is written.
namespace pgn::wallet {
enum class Earned { Golds, Rosettes, Audits };
struct EarnedHour { qint64 hour{}; std::array<qint64, 3> coins{}, rewards{}; }; // hour: the first second of its quarter of an hour
struct Earnings {
    QList<EarnedHour> hours; // the oldest first; only those that paid
    qint64 readTo{};         // the time of the last block the Explorer has read
};
struct EarnedSum {
    std::array<qint64, 3> coins{}, rewards{};
    qint64 total() const { return coins[0] + coins[1] + coins[2]; }
};
enum class EarnedStep { Day, Week, Month };
struct EarnedBar { QDate from, to; EarnedSum sum; EarnedStep step{}; }; // both days included

// On any thread. Empty when the file is not there yet, or belongs to another chain or another version.
inline std::optional<Earnings> readEarnings(const QString& file, const QString& genesis, const QStringList& scripts)
{
    using namespace ui::rewards;
    sqlite3* raw = nullptr;
    const bool open = !file.isEmpty() && sqlite3_open_v2(file.toUtf8().constData(), &raw, SQLITE_OPEN_READONLY | SQLITE_OPEN_NOMUTEX, nullptr) == SQLITE_OK;
    const std::unique_ptr<sqlite3, decltype(&sqlite3_close_v2)> closing(raw, sqlite3_close_v2);
    if (!open) return {};
    sqlite3_busy_timeout(raw, 1000);
    SqlQuery q{SqlBase(raw)};
    if (!q.exec("SELECT value FROM meta WHERE key='identity'") || !q.next() || !q.value(0).toString().startsWith(genesis + ':' + QString::number(RewardStore::Format) + ':')) return {};
    q.finish();
    Earnings all;
    if (!q.exec("SELECT time FROM block ORDER BY height DESC LIMIT 1") || !q.next()) return {};
    all.readTo = q.value(0).toLongLong();
    q.finish();
    if (scripts.isEmpty()) return all;
    // By quarters: every clock on earth turns its day at the start of one, even those half an hour away from the others.
    q.prepare("SELECT time/900,grp,SUM(coin),COUNT(*) FROM award WHERE owner IN (" + QStringList(scripts.size(), "?").join(',') + ") GROUP BY 1,2 ORDER BY 1");
    for (const auto& script : scripts) q.addBindValue(script);
    if (!q.exec()) return {};
    while (q.next()) {
        const auto hour = q.value(0).toLongLong() * 900;
        const auto kind = q.value(1).toInt();
        if (kind < 0 || kind > 2) continue;
        if (all.hours.isEmpty() || all.hours.last().hour != hour) all.hours.append({hour, {}, {}});
        all.hours.last().coins[size_t(kind)] = q.value(2).toLongLong();
        all.hours.last().rewards[size_t(kind)] = q.value(3).toLongLong();
    }
    return all;
}
inline void addTo(EarnedSum& sum, const EarnedHour& hour)
{
    for (size_t i = 0; i < 3; ++i) { sum.coins[i] += hour.coins[i]; sum.rewards[i] += hour.rewards[i]; }
}
// From the start of this day, in the time of this computer; an invalid day: since the first reward.
inline EarnedSum earnedSince(const Earnings& all, const QDate& day)
{
    EarnedSum sum;
    const auto from = day.isValid() ? day.startOfDay().toSecsSinceEpoch() : 0;
    for (auto it = all.hours.crbegin(); it != all.hours.crend() && it->hour >= from; ++it) addTo(sum, *it);
    return sum;
}
// The first day of the day, the week (from Monday) or the month that holds this one, moved by so many of them.
inline QDate earnedStart(EarnedStep step, const QDate& day, int moved = 0)
{
    return step == EarnedStep::Day ? day.addDays(moved) : step == EarnedStep::Week ? day.addDays(1 - day.dayOfWeek() + 7 * moved) : QDate(day.year(), day.month(), 1).addMonths(moved);
}
// Every day, week or month between two days, both included; the empty ones are kept: a gap is a fact. The first and the
// last bar hold only the days asked for.
inline QList<EarnedBar> earnedBars(const Earnings& all, EarnedStep step, const QDate& from, const QDate& to)
{
    QList<EarnedBar> bars;
    for (auto start = from; start.isValid() && start <= to;) {
        const auto next = earnedStart(step, start, 1);
        bars.append({start, std::min(next.addDays(-1), to), {}, step});
        start = next;
    }
    qsizetype at = 0;
    for (const auto& hour : all.hours) {
        const auto day = QDateTime::fromSecsSinceEpoch(hour.hour).toLocalTime().date();
        if (day < from) continue;
        if (day > to || bars.isEmpty()) break;
        while (day > bars[at].to) ++at;
        addTo(bars[at].sum, hour);
    }
    return bars;
}
// The last `count` of them, the current one last.
inline QList<EarnedBar> earnedBars(const Earnings& all, EarnedStep step, int count, const QDate& today)
{
    return earnedBars(all, step, earnedStart(step, today, 1 - count), today);
}
}
