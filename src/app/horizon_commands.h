#pragma once

#include "diagnostics/flight_recorder.h"

#include <QByteArray>
#include <QCoreApplication>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocalSocket>
#include <QObject>
#include <QPointer>
#include <QString>
#include <functional>
#include <utility>

namespace pgn::app {

#ifdef PGN_WITHOUT_WINDOW
// What the `pgn` command (src/cli) may ask of the Horizon that runs for this user: one line of JSON, one line back.
// It reads what Home reads and gives the orders of the clicks, nothing more. The socket belongs to this user alone.
class HorizonCommands final : public QObject {
public:
    using QObject::QObject;
    using Answer = std::function<void(QJsonObject)>;

    std::function<void(bool fresh, Answer)> status;
    std::function<void(const QString& card, bool start, std::function<void(bool, const QString&)>)> order;
    std::function<QJsonObject(bool install)> update;
    std::function<void(const QString& place, Answer)> backup;
    std::function<QJsonObject(const QJsonObject& wish)> link;
    std::function<void(const QJsonObject& wish, Answer)> corpus;
    std::function<void()> quit;

    static constexpr qint64 LineBytes = 16384;     // the longest question
    static constexpr int PatienceMs = 600000;      // a wallet backup may take this long; one question per connection
    static bool understands(const QByteArray& line) { return line.startsWith('{'); }
    static constexpr auto WithoutWindow = "without-window\n"; // told to a Horizon with a window that opens beside this one

    void answer(QLocalSocket* socket, const QByteArray& line)
    {
        const auto reply = [socket = QPointer(socket)](const QJsonObject& value) {
            if (!socket) return;
            socket->write(QJsonDocument(value).toJson(QJsonDocument::Compact) + '\n');
            socket->disconnectFromServer(); // once everything is written
        };
        const auto refuse = [&reply](const QString& reason) { reply({{"done", false}, {"reason", reason}}); };
        const auto question = QJsonDocument::fromJson(line).object();
        const auto op = question.value("op").toString();
        if (op == "status") {
            if (!status) return refuse(QStringLiteral("Horizon is still opening. Try again in a moment."));
            status(question.value("fresh").toBool(true), reply);
        } else if (op == "start" || op == "stop") {
            const auto card = question.value("card").toString();
            if (!order) return refuse(QStringLiteral("Horizon is still opening. Try again in a moment."));
            order(card, op == "start", [reply, card, op](bool done, const QString& reason) {
                diagnostics::recordEvent("command_line", {{"action", op}, {"device", card}, {"done", done}, {"reason", reason}});
                reply({{"done", done}, {"reason", reason}});
            });
        } else if (op == "update") {
            if (!update) return refuse(QStringLiteral("Horizon is still opening. Try again in a moment."));
            const bool install = question.value("install").toBool();
            const auto told = update(install);
            if (install) diagnostics::recordEvent("command_line", {{"action", op}, {"done", told.value("done")}, {"reason", told.value("label")}});
            reply(told);
        } else if (op == "backup") {
            if (!backup) return refuse(QStringLiteral("Horizon is still opening. Try again in a moment."));
            backup(question.value("place").toString(), [reply, op](const QJsonObject& told) {
                diagnostics::recordEvent("command_line", {{"action", op}, {"done", told.value("done")}, {"reason", told.value("reason")}});
                reply(told);
            });
        } else if (op == "link") {
            if (!link) return refuse(QStringLiteral("Only a Full Node links computers. This Horizon is a Light Miner."));
            const auto wish = question.value("wish").toObject();
            const auto told = link(wish);
            static const QStringList quiet{"", "cancel", "finish"};
            if (const auto what = wish.value("op").toString(); !quiet.contains(what))
                diagnostics::recordEvent("command_line", {{"action", "link"}, {"wish", what}, {"done", told.value("done")}, {"reason", told.value("reason")}});
            reply(told);
        } else if (op == "corpus") {
            if (!corpus) return refuse(QStringLiteral("Only a Full Node keeps the extra corpus. This Horizon is a Light Miner, or is still opening."));
            const auto wish = question.value("wish").toObject();
            corpus(wish, [reply, what = wish.value("op").toString()](const QJsonObject& told) {
                if (!what.isEmpty())
                    diagnostics::recordEvent("command_line", {{"action", "corpus"}, {"wish", what}, {"done", told.value("done")}, {"reason", told.value("reason")}});
                reply(told);
            });
        } else if (op == "quit") {
            if (!quit) return refuse(QStringLiteral("Horizon is still opening. Try again in a moment."));
            diagnostics::recordEvent("command_line", {{"action", op}, {"done", true}});
            reply({{"done", true}, {"pid", QCoreApplication::applicationPid()}});
            quit();
        } else refuse(QStringLiteral("This version of Horizon does not know this command."));
    }
};
#else
// Horizon with its window takes no order from a terminal: it only says so to the `pgn` of another package.
class HorizonCommands final : public QObject {
public:
    using QObject::QObject;
    static constexpr qint64 LineBytes = 16384;
    static constexpr int PatienceMs = 2000;
    static constexpr auto WithoutWindow = "without-window\n";
    static bool understands(const QByteArray& line) { return line.startsWith('{'); }

    void answer(QLocalSocket* socket, const QByteArray&)
    {
        socket->write("{\"done\":false,\"reason\":\"Horizon is open with its window on this computer. Close it to use this command.\"}\n");
        socket->disconnectFromServer();
    }
};
#endif

}
