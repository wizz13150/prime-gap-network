#pragma once

#include "cli/command_name.h"
#include <QDateTime>
#include <QJsonArray>
#include <QJsonObject>
#include <QLocale>
#include <QString>
#include <QStringList>
#include <algorithm>
#include <cmath>

// What `pgn` says of a running Horizon: one shape for scripts (--json), and the words for a person made from it.
namespace pgn::cli {

inline QString amount(const QJsonValue& cents)
{
    const auto value = cents.toInteger();
    return QStringLiteral("%1%2.%3").arg(value < 0 ? "-" : "").arg(std::abs(value) / 100).arg(std::abs(value) % 100, 2, 10, QChar('0'));
}

// `page` is what Home shows; `here`, the cards of this computer in their order.
inline QJsonObject state(const QJsonObject& page)
{
    const auto copy = [](const QJsonObject& from, const char* key, QJsonObject& to, const char* name) {
        if (const auto value = from.value(QLatin1String(key)); !value.isUndefined() && !value.isNull()) to.insert(QLatin1String(name), value);
    };
    // What each card measures now.
    const auto measures = page.value("measures").toObject();
    const auto measured = [&](const QJsonObject& row) { return measures.value(row.value("id").toString().toLower()).toObject(); };
    const auto sensors = [&](const QJsonObject& row, QJsonObject& card) {
        for (const auto* name : {"speed", "watts", "celsius"}) copy(measured(row), name, card, name);
    };
    const auto work = [&](const QJsonObject& row, QJsonObject& card) {
        // Nothing of a card that no longer answers is told as if it were now.
        if (row.value("ticket").toString().isEmpty() || row.value("late").toBool()) return;
        copy(row, "ticket", card, "ticket");
        copy(row, "stage", card, "stage");
        if (!row.value("stale").toBool()) {
            copy(row, "progress", card, "progress");
            copy(measured(row), "gaps", card, "ticket_gaps");
        }
        copy(row, "eta", card, "seconds_left");
        copy(row, "best", card, "best_gap");
        copy(row, "merit", card, "best_merit");
        copy(row, "audits", card, "audits");
    };
    const auto home = page.value("node").toObject(), money = page.value("wallet").toObject();
    QJsonObject node;
    node["mode"] = home.value("full").toBool() ? "Full Node" : "Light Miner";
    copy(page, "height", node, "block");
    copy(home, "peers", node, "peers");
    copy(home, "light", node, "light_miners");
    copy(page, "difficulty", node, "difficulty");
    if (!home.value("sync").toString().isEmpty()) copy(home, "sync", node, "state");
    if (!home.value("extra").toString().isEmpty()) copy(home, "extra", node, "extra_corpus");

    auto rows = page.value("mining").toObject().value("cards").toArray();
    QJsonArray cards, elsewhere;
    for (const auto& item : page.value("here").toArray()) {
        const auto one = item.toObject();
        QJsonObject card{{"number", cards.size() + 1}, {"id", one.value("id")}, {"name", one.value("name")},
            {"mining", one.value("mining").toBool()}, {"stopping", one.value("stopping").toBool()}, {"recovery", one.value("recovery").toBool()},
            {"waiting", one.value("wanted").toBool() && !one.value("mining").toBool()}};
        for (qsizetype i = 0; i < rows.size(); ++i) {
            const auto row = rows.at(i).toObject();
            if (row.value("id").toString().compare(one.value("id").toString(), Qt::CaseInsensitive) != 0) continue;
            work(row, card);
            rows.removeAt(i);
            break;
        }
        sensors(one, card);
        cards.append(card);
    }
    for (const auto& item : std::as_const(rows)) {
        const auto row = item.toObject();
        QJsonObject card{{"name", row.value("device")}, {"mining", row.value("running").toBool()}, {"answers", !row.value("late").toBool()}};
        work(row, card);
        sensors(row, card);
        elsewhere.append(card);
    }

    QJsonObject out{{"version", page.value("version")}, {"network", home.value("chain")}, {"time", page.value("now")}, {"node", node},
        {"cards", cards}};
    if (const auto address = page.value("mining_address").toString(); !address.isEmpty()) out["mining_address"] = address;
    if (!elsewhere.isEmpty()) out["linked_computers"] = elsewhere;
    if (const auto day = page.value("chain").toObject().value("spans").toArray().at(0).toObject(); !day.isEmpty()) {
        QJsonObject last;
        copy(day, "blocks", last, "golds");
        copy(day, "ranges", last, "tickets");
        copy(day, "mine", last, "my_tickets");
        if (day.contains("earned") && !money.value("hidden").toBool()) last["earned"] = amount(day.value("earned"));
        out["last_24_hours"] = last;
        QJsonObject best;
        const auto gap = [&](const QJsonObject& from, const char* name) {
            if (from.value("gap").toInteger() > 0) best[QLatin1String(name)] = QJsonObject{{"gap", from.value("gap")}, {"merit", from.value("merit")}};
        };
        gap(day.value("personal").toObject(), "mine");
        gap(day.value("gap").toObject(), "day");
        gap(page.value("chain").toObject().value("record").toObject(), "record");
        if (!best.isEmpty()) out["best_gaps"] = best;
    }
    if (money.contains("balance")) {
        QJsonObject wallet{{"balance", amount(money.value("balance"))}, {"unit", page.value("unit")}};
        if (money.contains("immature")) wallet["maturing"] = amount(money.value("immature"));
        out["wallet"] = wallet;
        QJsonArray paid;
        for (const auto& item : page.value("payments").toArray()) {
            const auto one = item.toObject();
            paid.append(QJsonObject{{"for", one.value("tier")}, {"time", one.value("time")}, {"amount", amount(one.value("amount"))}});
        }
        if (!paid.isEmpty()) out["payments"] = paid;
    }
    return out;
}

inline QString number(double value, int digits = 0) { return QLocale(QLocale::English, QLocale::UnitedStates).toString(value, 'f', digits); }

inline QString duration(qint64 seconds)
{
    if (seconds < 60) return QStringLiteral("%1 s").arg(std::max<qint64>(0, seconds));
    if (seconds < 3600) return QStringLiteral("%1 min").arg((seconds + 59) / 60);
    return QStringLiteral("%1 h %2 min").arg(seconds / 3600).arg(seconds / 60 % 60);
}

struct Style {
    bool colours{};
    QString strong(const QString& text) const { return paint("1", text); }
    QString good(const QString& text) const { return paint("36", text); }
    QString quiet(const QString& text) const { return paint("90", text); }
    QString bad(const QString& text) const { return paint("33", text); }
    QString paint(const char* code, const QString& text) const
    {
        return colours ? QStringLiteral("\x1b[%1m%2\x1b[0m").arg(QLatin1String(code), text) : text;
    }
};

inline QString work(const QJsonObject& card)
{
    if (!card.contains("ticket")) return {};
    QStringList words{QStringLiteral("Ticket %1").arg(card.value("ticket").toString())};
    if (const auto stage = card.value("stage").toString(); !stage.isEmpty())
        words << (card.contains("progress") ? QStringLiteral("%1 %2 %").arg(stage).arg(int(card.value("progress").toDouble() * 100)) : stage);
    if (card.contains("seconds_left")) words << duration(card.value("seconds_left").toInteger()) + QStringLiteral(" left");
    if (const auto gap = card.value("best_gap").toInteger(); gap > 0)
        words << QStringLiteral("best gap %1, merit %2").arg(number(double(gap)), number(card.value("best_merit").toDouble(), 2));
    return words.join(QStringLiteral(" · "));
}

inline QStringList cardLines(const QJsonObject& state, const Style& style)
{
    const auto cards = state.value("cards").toArray(), others = state.value("linked_computers").toArray();
    qsizetype width = 0;
    for (const auto* list : {&cards, &others}) for (const auto& item : *list) width = std::max(width, item.toObject().value("name").toString().size());
    const auto line = [&](const QString& mark, const QJsonObject& card, const QString& rest) {
        const bool on = card.value("mining").toBool();
        const auto said = on ? QStringLiteral("Mining") : card.value("recovery").toBool() ? QStringLiteral("Recovery running")
            : card.value("waiting").toBool() ? QStringLiteral("On, waiting for work") : rest;
        const auto now = on ? work(card) : QString{};
        const auto word = on ? style.good(said) : style.quiet(said);
        return QStringLiteral("  %1  %2  %3").arg(mark, card.value("name").toString().leftJustified(width), now.isEmpty() ? word : word + QStringLiteral(" · ") + now);
    };
    QStringList out;
    for (const auto& item : cards) out << line(QString::number(item.toObject().value("number").toInt()), item.toObject(), QStringLiteral("Off"));
    for (const auto& item : others)
        out << line(QStringLiteral("-"), item.toObject(), item.toObject().value("answers").toBool() ? QStringLiteral("Off") : QStringLiteral("No answer from its computer"));
    if (out.isEmpty()) out << style.quiet(QStringLiteral("  No graphics card found on this computer."));
    return out;
}

inline QString statusText(const QJsonObject& state, const Style& style)
{
    const auto node = state.value("node").toObject(), day = state.value("last_24_hours").toObject(), wallet = state.value("wallet").toObject();
    const auto row = [&style](const QString& name, const QStringList& words) { return style.quiet(name.leftJustified(10)) + words.join(QStringLiteral(" · ")); };
    QStringList title{style.strong(QStringLiteral("PGN Horizon"))};
    if (const auto version = state.value("version").toString(); !version.isEmpty()) title << version;
    title << state.value("network").toString() << node.value("mode").toString();
    QStringList lines{title.join(QStringLiteral(" · ")), {}};

    QStringList words;
    if (node.contains("block")) words << QStringLiteral("Block %1").arg(node.value("block").toInteger());
    if (node.contains("state")) words << node.value("state").toString();
    if (node.value("peers").toInteger() > 0) words << (node.value("peers").toInteger() == 1 ? QStringLiteral("1 peer") : QStringLiteral("%1 peers").arg(node.value("peers").toInteger()));
    if (node.value("light_miners").toInteger() > 0) words << QStringLiteral("serves %1 Light Miner%2").arg(node.value("light_miners").toInteger()).arg(node.value("light_miners").toInteger() == 1 ? "" : "s");
    if (node.contains("difficulty")) words << QStringLiteral("difficulty %1").arg(number(node.value("difficulty").toDouble(), 2));
    lines << row(QStringLiteral("Node"), words.isEmpty() ? QStringList{style.bad(QStringLiteral("Not ready yet"))} : words);

    if (!day.isEmpty()) {
        QStringList told{QStringLiteral("%1 Golds").arg(day.value("golds").toInteger()), QStringLiteral("%1 tickets").arg(day.value("tickets").toInteger())};
        if (day.value("my_tickets").toInteger() > 0) told << QStringLiteral("%1 of mine").arg(day.value("my_tickets").toInteger());
        if (day.contains("earned")) told << QStringLiteral("earned %1").arg(day.value("earned").toString());
        lines << row(QStringLiteral("Last 24 h"), told);
    }
    if (!wallet.isEmpty()) {
        QStringList told{QStringLiteral("%1 %2").arg(wallet.value("balance").toString(), wallet.value("unit").toString())};
        if (wallet.contains("maturing") && wallet.value("maturing") != "0.00") told << QStringLiteral("%1 maturing").arg(wallet.value("maturing").toString());
        lines << row(QStringLiteral("Wallet"), told);
    }
    lines << QString{} << style.quiet(QStringLiteral("Cards")) << cardLines(state, style);
    return lines.join('\n') + '\n';
}

// `pgn corpus`: the words of the window, with where the lists are and the room left there.
inline QString corpusText(const QJsonObject& told, const Style& style)
{
    const auto state = told.value("state").toString();
    const auto row = [&style](const char* name, const QString& text) { return style.quiet(QString::fromLatin1(name).leftJustified(14)) + text + '\n'; };
    auto out = row("Extra corpus", state == "on" ? style.good(QStringLiteral("On")) : state == "starting" ? QStringLiteral("Starting")
        : state == "no_folder" ? style.bad(QStringLiteral("Folder unavailable")) : QStringLiteral("Off"));
    if (told.contains("lists") && !told.value("lists").isNull() && state != "off") {
        auto lists = QStringLiteral("%1 saved here").arg(number(double(told.value("lists").toInteger())));
        if (!told.value("audited").isNull()) lists += QStringLiteral(" · %1 audited tickets").arg(number(double(told.value("audited").toInteger())));
        out += row("Lists", lists);
    }
    auto folder = told.value("folder").toString();
    if (told.contains("free")) folder += QStringLiteral(" · %1 GB free").arg(number(told.value("free").toDouble() / 1e9, 1));
    out += row("Folder", folder);
    if (told.value("held").toBool()) out += QStringLiteral("It starts once Horizon has kept the update it is checking.\n");
    if (const auto left = told.value("left").toString(); !left.isEmpty()) out += QStringLiteral("What %1 holds stays there: nothing was moved.\n").arg(left);
    return out;
}

// The cards an order is for: all of them, or one by its number, the start of its identifier, or a part of its name.
struct Choice {
    QJsonArray cards;
    QString error;
};
inline Choice choose(const QJsonArray& cards, const QString& wanted)
{
    if (cards.isEmpty()) return {{}, QStringLiteral("Horizon sees no graphics card on this computer.")};
    if (wanted.isEmpty()) return {cards, {}};
    QJsonArray found;
    // A small number is a place in the list and nothing else: "9" never means the RTX 3090.
    bool place = false;
    const auto number = wanted.toInt(&place);
    place = place && number < 100;
    for (const auto& item : cards) {
        const auto card = item.toObject();
        if (place) {
            if (number == card.value("number").toInt()) return {QJsonArray{card}, {}};
            continue;
        }
        if (card.value("name").toString().contains(wanted, Qt::CaseInsensitive) ||
            (wanted.size() >= 6 && card.value("id").toString().startsWith(wanted, Qt::CaseInsensitive))) found.append(card);
    }
    if (found.size() == 1) return {found, {}};
    return {{}, found.isEmpty() ? QStringLiteral("No card is called \"%1\". See: " PGN_COMMAND " cards").arg(wanted)
                                : QStringLiteral("Several cards match \"%1\". Use the number shown by: " PGN_COMMAND " cards").arg(wanted)};
}

}
