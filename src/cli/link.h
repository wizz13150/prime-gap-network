#pragma once

#include "cli/command_name.h"
#include "cli/setup.h"
#include "ui/date_text.h"

#include <QJsonArray>
#include <QJsonObject>

// `pgn link`: "Your computers" without a screen. The same steps in the same order: a code, the same number read on both
// computers, then what the other one may do here, card by card. Nothing is allowed unless this person says so.
namespace pgn::cli {

// One wish to the Horizon that runs, answered by what it knows then. An empty answer: it is gone.
using LinkAsk = std::function<QJsonObject(QJsonObject)>;

inline std::optional<QJsonArray> askRights(const Talk& talk, const QString& other, const QJsonArray& cards)
{
    QJsonArray out;
    if (cards.isEmpty()) talk.say(QStringLiteral("This computer has no mining card.\n"));
    for (const auto& value : cards) {
        auto card = value.toObject();
        const auto name = card.value("name").toString();
        const auto see = yes(talk, QStringLiteral("May %1 see %2?").arg(other, name), card.value("see").toBool());
        if (!see) return {};
        const auto command = *see ? yes(talk, QStringLiteral("May %1 start %2, and stop it after its ticket?").arg(other, name), card.value("command").toBool()) : std::optional(false);
        if (!command) return {};
        out.append(QJsonObject{{"id", card.value("id")}, {"see", *see}, {"command", *command}});
    }
    return out;
}

// True once linked. `wait` passes a moment between two looks.
inline bool linkComputer(const Talk& talk, const LinkAsk& ask, const std::function<void()>& wait)
{
    talk.say(QStringLiteral("Code shown by the other computer (Enter: show a code here instead): "));
    const auto typed = talk.hear();
    if (!typed) return false;
    const auto code = typed->trimmed();
    const auto leave = [&](const QString& why) { ask({{"op", "cancel"}}); talk.say(why + '\n'); return false; };
    // What Horizon answers at once is what it knew before the wish: the step is read again until it comes.
    const auto reach = [&](const QJsonObject& wish, const QString& step) {
        auto now = ask(wish);
        for (int looks = 0; now.value("step").toString() != step; now = ask({})) {
            if (now.isEmpty() || ++looks > 20) return QJsonObject{};
            wait();
        }
        return now;
    };
    // An earlier try, left in the middle, ends here.
    if (reach({{"op", "cancel"}}, "list").isEmpty()) return leave(QStringLiteral("Horizon does not answer. Nothing was linked."));
    auto now = reach({{"op", "add"}}, "code");
    if (now.isEmpty()) return leave(QStringLiteral("Horizon does not answer. Nothing was linked."));
    if (code.isEmpty()) talk.say(QStringLiteral("On the other computer, run " PGN_COMMAND " link or open \"Your computers\" and add another computer. Type there: %1\nWaiting for it...\n").arg(now.value("code").toString()));
    else {
        ask({{"op", "join"}, {"code", code}});
        talk.say(QStringLiteral("Looking for the other computer...\n"));
    }
    for (QString done;; now = ask({})) {
        if (now.isEmpty()) return talk.say(QStringLiteral("Horizon closed. Nothing was linked.\n")), false;
        const auto step = now.value("step").toString(), other = now.value("other").toString(), problem = now.value("problem").toString();
        if (step == "list") return leave(QStringLiteral("Nothing was linked."));
        if (step == "failed" || (step == "code" && !problem.isEmpty())) return leave(problem);
        if (step == "linked") {
            ask({{"op", "finish"}});
            talk.say(QStringLiteral("Linked with %1.\n").arg(other));
            return true;
        }
        if (step != done) { // each question once
            done = step;
            if (step == "compare") {
                talk.say(QStringLiteral("\n%1 answered. Both computers show a number.\n\n    %2\n\n").arg(other, now.value("number").toString()));
                const auto same = yes(talk, QStringLiteral("Does the other computer show the same number?"), false);
                if (!same) return leave(QStringLiteral("\nNothing was linked."));
                ask({{"op", "compared"}, {"same", *same}});
            } else if (step == "allow") {
                talk.say(QStringLiteral("\n"));
                const auto cards = askRights(talk, other, now.value("cards").toArray());
                if (!cards) return leave(QStringLiteral("\nNothing was linked."));
                ask({{"op", "allow"}, {"device", ""}, {"cards", *cards}});
            } else if (step == "waiting") talk.say(QStringLiteral("Waiting for the answer given on %1...\n").arg(other));
        }
        wait();
    }
}

inline QString computersText(const QJsonObject& now)
{
    QString out;
    for (const auto& value : now.value("computers").toArray()) {
        const auto one = value.toObject();
        QStringList cards, may;
        for (const auto& card : one.value("cards").toArray()) cards << card.toString();
        for (const auto& item : one.value("allowed").toArray()) {
            const auto card = item.toObject();
            if (card.value("command").toBool()) may << card.value("name").toString() + QStringLiteral(" (see, start and stop)");
            else if (card.value("see").toBool()) may << card.value("name").toString() + QStringLiteral(" (see)");
        }
        const bool here = one.value("here").toBool();
        const auto seen = one.value("seen").toInteger();
        out += one.value("name").toString() + QStringLiteral(" · ") + (here ? QStringLiteral("This computer") : one.value("online").toBool() ? QStringLiteral("Online")
            : seen > 0 ? QStringLiteral("Offline · last seen ") + ui::localDateText(seen) : QStringLiteral("Offline")) + '\n';
        out += QStringLiteral("  ") + (cards.isEmpty() ? QStringLiteral("No mining card") : cards.join(QStringLiteral(" · "))) + '\n';
        if (!here) out += QStringLiteral("  ") + (may.isEmpty() ? QStringLiteral("Sees nothing of this computer") : QStringLiteral("Here it may use ") + may.join(QStringLiteral(", "))) + '\n';
    }
    if (now.value("off").toBool()) out += QStringLiteral("Remote access is off on this computer. Allow it again: " PGN_COMMAND " link on\n");
    return out;
}

// The other computer called by its name, or by the beginning of it.
inline QJsonObject computerNamed(const QJsonObject& now, const QString& name)
{
    QJsonObject found;
    for (const auto& value : now.value("computers").toArray()) {
        const auto one = value.toObject();
        if (one.value("here").toBool() || name.isEmpty()) continue;
        if (one.value("name").toString().compare(name, Qt::CaseInsensitive) == 0) return one;
        if (one.value("name").toString().startsWith(name, Qt::CaseInsensitive)) {
            if (!found.isEmpty()) return {}; // two of them: the whole name is needed
            found = one;
        }
    }
    return found;
}

}
