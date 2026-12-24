#pragma once

#include <QDateTime>
#include <QJsonObject>
#include <QList>
#include <QPair>
#ifdef Q_OS_WIN
#include <qt_windows.h>
#else
#include <ctime>
#endif

namespace pgn::diagnostics {

struct ClockReading {
    qint64 wallMs = 0;     // What the computer believes the time is.
    qint64 elapsedMs = 0;  // Since the computer started, sleep included.
    qint64 awakeMs = 0;    // Since the computer started, sleep excluded.
};

inline ClockReading readClocks()
{
    ClockReading reading{QDateTime::currentMSecsSinceEpoch(), 0, 0};
#ifdef Q_OS_WIN
    ULONGLONG awake = 0;
    QueryUnbiasedInterruptTime(&awake);
    reading.elapsedMs = qint64(GetTickCount64());
    reading.awakeMs = qint64(awake / 10000);
#else
    const auto read = [](clockid_t clock) {
        timespec value{};
        clock_gettime(clock, &value);
        return qint64(value.tv_sec) * 1000 + value.tv_nsec / 1000000;
    };
    reading.elapsedMs = read(CLOCK_BOOTTIME);
    reading.awakeMs = read(CLOCK_MONOTONIC);
#endif
    return reading;
}

// Read by a regular timer. Tells a sleeping computer, a corrected clock and a
// frozen interface apart: all three look like a gap in the history otherwise.
class ClockWatch {
public:
    explicit ClockWatch(qint64 intervalMs) : interval_(intervalMs) {}

    QList<QPair<QString, QJsonObject>> observe(const ClockReading& now)
    {
        QList<QPair<QString, QJsonObject>> events;
        if (known_) {
            const auto elapsed = now.elapsedMs - last_.elapsedMs;
            const auto awake = now.awakeMs - last_.awakeMs;
            const auto jump = now.wallMs - last_.wallMs - elapsed;
            if (elapsed - awake > 10000) events.append({"resumed_from_sleep", {{"slept_s", (elapsed - awake) / 1000}}});
            if (qAbs(jump) > 5000) events.append({"clock_changed", {{"by_s", jump / 1000}}});
            if (awake > interval_ + 8000) events.append({"interface_frozen", {{"for_s", (awake - interval_) / 1000}}});
        }
        last_ = now;
        known_ = true;
        return events;
    }

private:
    qint64 interval_;
    ClockReading last_;
    bool known_ = false;
};

// The shorter waits: a click left without an answer for a second or more is already felt (Alex, 24 Dec 2026: never a
// freeze), and ClockWatch only sees those above eight. Read by a quick timer of the interface; one line at most every ten
// seconds, with the longest wait and their number, so that a bad minute never fills the history.
class InterfaceWaits {
public:
    explicit InterfaceWaits(qint64 intervalMs) : interval_(intervalMs) {}

    // `awakeMs`: ClockReading::awakeMs, so that a sleeping computer is never a wait. `during`: what the window was doing.
    QJsonObject observe(qint64 awakeMs, const QString& during = {})
    {
        if (first_ < 0) first_ = awakeMs;
        else if (const auto wait = awakeMs - last_ - interval_; wait >= 1000) {
            if (!count_++ || wait > longest_) {
                longest_ = wait;
                at_ = last_ - first_;
                during_ = during;
            }
        }
        last_ = awakeMs;
        if (!count_ || (said_ >= 0 && awakeMs - said_ < 10000)) return {};
        QJsonObject line{{"longest_ms", longest_}, {"times", count_}, {"after_open_s", at_ / 1000}};
        if (!during_.isEmpty()) line.insert("during", during_);
        said_ = awakeMs;
        count_ = 0;
        longest_ = 0;
        during_.clear();
        return line;
    }

private:
    qint64 interval_, first_ = -1, last_ = 0, said_ = -1, longest_ = 0, at_ = 0;
    int count_ = 0;
    QString during_;
};

} // namespace pgn::diagnostics
