#pragma once

#include <QDateTime>
#include <QList>
#include <QString>
#include <optional>

namespace pgn::ui {


// What the tray card says of this computer, of the chain and of the day.
struct HomeState {
    bool mining{};
    QString ticket, chain;
    std::optional<double> progress; // Fraction of this cycle.
    std::optional<qint64> peers, height, light, tickets, blocks; // light: miners served by this node; tickets, blocks: the last 24 hours.
    QList<qint64> hours; // The tickets of the last 24 hours, hour by hour.
    int firstHour{};     // The hour of the first one, UTC.
    QString gold;        // The last Gold, in a few words.
    std::optional<qint64> blockAge; // Seconds.
};
}
