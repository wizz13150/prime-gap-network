#pragma once
// The computers of one person, as the device service of this computer reports them. Nothing here is a key or an address.
#include <QString>
#include <QVector>
#include <functional>

namespace pgn::ui {
struct ComputerCard {
    QString id, name;      // "RTX 3090"
    bool see{}, command{}; // what one other computer may do with this card of ours
    bool operator==(const ComputerCard&) const = default;
};
struct Computer {
    QString id, name;
    QString cards;                 // "RTX 3090 · RTX 3060", empty when it has none or never told
    bool here{}, online{};
    QString seen;                  // "19:42", when it is offline
    QVector<ComputerCard> allowed; // every card of this computer, and what this one may do with it
    QString asked;                 // the last order it gave here: "Started RTX 3090, Dec 12, 19:42"
    bool operator==(const Computer&) const = default;
};
struct ComputersState {
    enum class Step { List, Code, Compare, Allow, Waiting, Linked, Failed };
    Step step = Step::List;
    QVector<Computer> computers;
    bool accessOff{};      // everything is refused here, network or not, until this person allows it again
    bool busy{};           // an answer is awaited
    QString code;          // typed on the other computer
    QString number;        // the same on both screens, or somebody stands between them
    QString other;         // the computer being linked, once it has answered
    QString otherId;
    QVector<ComputerCard> cards; // the cards of this computer, for the step Allow
    QString problem;       // one plain sentence
    bool operator==(const ComputersState&) const = default;
};
struct ComputersActions {
    std::function<void()> add, cancel, stopAll, allowAgain, finish;
    std::function<void(const QString&)> join, remove;                    // a code; a computer
    std::function<void(bool)> compared;                                  // the numbers are the same
    std::function<void(const QString&, const QVector<ComputerCard>&)> allow;
};
} // namespace pgn::ui
