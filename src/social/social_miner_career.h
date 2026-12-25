// The Golds of one miner, read from this computer's own rewards. Every number is
// counted from the blocks; nothing comes from the ranking and nothing is estimated. What it earned stays out: the
// sheet is read by everybody (Alex, 25 Dec 2026).
#pragma once

#include <QPair>
#include <QString>
#include <QVector>
#include <cmath>
#include <optional>

namespace pgn::social {

struct MinerCareer {
    struct Gold {
        int height{};
        qint64 time{};
        quint64 gap{};
        double merit{std::nan("")};
        QString block, ticket;  // no ticket until the report of the Gold settles
        bool operator==(const Gold& other) const { return height == other.height && block == other.block; }
    };
    qint64 golds{}, last100{};
    int tip{}, streak{}, longest{};  // streak: Golds in a row up to the newest block; longest: the best it ever had
    qint64 tipTime{};                    // when the newest block was found
    Gold best;                           // the highest merit
    double before{std::nan("")};         // the best merit of the chain before that Gold
    QVector<Gold> recent;                // all of them, newest first
    QVector<QPair<qint64, int>> days;    // every UTC day (Julian) from its first Gold to the newest block, and its Golds

    // Whether its best Gold was the best of the whole chain when it was found.
    bool chainRecord() const { return std::isfinite(best.merit) && (!std::isfinite(before) || best.merit > before); }
};

// The Gold of one block, whoever found it; no owner where this computer knows none.
struct MinedGold {
    qint64 time{};
    QString owner;                       // the key it was found with
    quint64 gap{};
    double merit{std::nan("")};
    QString ticket;                      // empty until the report of the Gold settles
    int rosettes{};                      // paid by this block, of all miners
    QString block;
};
using MinedGolds = QVector<MinedGold>;   // the block of height h stands at h - 1

}
