#pragma once

#include <QDateTime>
#include <QList>
#include <QString>
#include <optional>

namespace pgn::ui {

enum class HomeMode { Auto, Mining, FullNode };

// What the tray card says of this computer, of the chain and of the day.
struct HomeState {
    bool mining{};
    QString ticket, chain;
    std::optional<double> progress; // Fraction of this cycle.
    std::optional<qint64> peers, height, light, tickets, blocks; // light: miners served by this node; tickets, blocks: today.
    QList<qint64> hours; // The tickets of today, by hour, UTC.
    QString gold;        // The last Gold, in a few words.
    std::optional<qint64> blockAge; // Seconds.
};
}
