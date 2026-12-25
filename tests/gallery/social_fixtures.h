#pragma once

#include "ui/social_view.h"

#include <QCryptographicHash>

namespace gallery {

struct SocialTrial {
    struct Names { QString me{64, 'a'}, robert{64, 'b'}, mart{64, 'c'}; };
    Names names;
    QDateTime start = QDateTime::currentDateTimeUtc().addSecs(-40000);
    QVector<pgn::social::Entry> said;
    QVector<QPair<QString, int>> ranking{{"Robert", 412}, {"Mart", 377}, {"Alex", 375}, {"Dejan", 298}};
    std::function<void(pgn::social::SendResult)> sent;
    pgn::social::SendRequest asked;

    SocialTrial()
    {
        for (int n = 0; n < 9; ++n) {
            if (n % 2) say(names.robert, "Robert", "The new range looks good on my side.");
            else say(names.mart, "Mart", "Two tickets passed overnight.");
        }
    }

    void say(const QString& who, const QString& name, const QString& text)
    {
        pgn::social::Entry entry;
        entry.id = QString("%1").arg(said.size() + 1, 64, 16, QChar('0'));
        entry.authorId = who;
        entry.author = name;
        entry.body = text;
        entry.bbcode = true;
        entry.createdUtc = start.addSecs(said.size() * 400);
        said.append(entry);
    }

    pgn::social::Services services()
    {
        using namespace pgn::social;
        Services services;
        services.read = [this](ReadRequest request, Services::Reply reply) {
            Snapshot out;
            out.identity = request.identity;
            out.section = request.section;
            out.window = request.window;
            out.authenticated = true;
            out.source = "TRIAL DATA";
            out.observedUtc = QDateTime::currentDateTimeUtc();
            if (request.section == Section::Chat) {
                out.channel = request.channel.isEmpty() ? "general" : request.channel;
                out.channels = QVector<Channel>{{"general", "general", {}}, {"other", "other", {}}};
                out.chatSend = SendAvailability{true, {}};
                out.chatHistoryGeneration = QString(64, 'd');
                if (out.channel == "general") out.entries = said;
            } else {
                for (const auto& [name, count] : ranking) {
                    Miner miner;
                    miner.id = QString(QCryptographicHash::hash(name.toUtf8(), QCryptographicHash::Sha256).toHex());
                    miner.name = name;
                    miner.socialMemberId = miner.id;
                    miner.validatedSearchPositions = {QString::number(count * 1000), known()};
                    miner.ticketsReported = {QString::number(count + 5), known()};
                    miner.ticketsValidated = {QString::number(count), known()};
                    miner.validatedAudits = {QString::number(count), known()};
                    miner.lastActivityHeight = {QString("977"), known()};
                    out.miners.append(miner);
                }
            }
            reply(out, {});
        };
        services.sendChat = [this](SendRequest request, auto done) { asked = request; sent = done; };
        return services;
    }

private:
    static pgn::social::Provenance known()
    {
        return {QString(64, 'a'), "TRIAL DATA", QDateTime::currentDateTimeUtc(), true};
    }
};

}  // namespace gallery
