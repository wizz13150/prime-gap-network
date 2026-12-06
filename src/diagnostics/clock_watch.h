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

} // namespace pgn::diagnostics
