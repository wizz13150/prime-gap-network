#pragma once

#include <QDateTime>
#include <QString>
#include <optional>

namespace pgn::ui {

enum class HomeMode { Auto, Mining, FullNode };

// The few words of the tray card: what this computer does and where the chain is.
struct HomeState {
    bool mining{};
    QString ticket, chain;
    std::optional<double> progress; // Fraction of this cycle.
    std::optional<qint64> peers, height;
    std::optional<qint64> blockAge; // Seconds.
};
}
