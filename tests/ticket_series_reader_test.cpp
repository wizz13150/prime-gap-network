#include "ui/ticket_series_reader.h"
#include <QCoreApplication>
#include <QList>
#include <iostream>
#include <stdexcept>

using pgn::ui::TicketSeriesReader;
static void check(bool valid) {
    if (!valid) throw std::runtime_error("Ticket graph read failed");
}

int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    const QString a(64, 'a'), b(64, 'b'), c(64, 'c'), genesis(64, '0');
    TicketSeriesReader reader;
    QList<QJsonObject> messages;
    TicketSeriesReader::Reply reply;
    int offset = -1, limit = -1, requests = 0;
    reader.read = [&](int first, int size, TicketSeriesReader::Reply done) {
        ++requests;
        offset = first;
        limit = size;
        reply = std::move(done);
    };
    reader.publish = [&](QJsonObject message) { messages.append(message); };
    const auto answer = [&](QString tip, int height, QString previous) {
        QJsonArray rows;
        for (int i = 0; i < qMin(limit, height-offset); ++i) rows.append(QJsonArray{1800000000-i, i%3});
        reply({{"state",QJsonObject{{"bestblockhash",tip},{"height",height}}},
               {"previous",previous},{"offset",offset},{"blocks",rows}}, {});
        app.processEvents();
    };
    check(requests == 0);
    reader.observe(a, 2100);
    reader.observe(a, 2100);
    check(requests == 1 && offset == 0 && limit == 2048);
    answer(a, 2100, c);
    check(requests == 2 && offset == 2048 && limit == 52 && !messages.last()["done"].toBool());
    answer(a, 2100, genesis);
    check(messages.last()["done"].toBool());
    reader.observe(a, 2100);
    check(requests == 2);
    reader.winner(52, c);
    check(requests == 2);
    reader.winner(52, a);
    check(requests == 3 && offset == 2048 && limit == 1);
    reply({{"state",QJsonObject{{"bestblockhash",a},{"height",2100}}},
           {"offset",offset},{"winner_script",QString(44,'f')},{"winner_name","Miner One"}}, {});
    check(messages.last()["label"] == "Miner One");
    reader.winner(53, a);
    reply({{"state",QJsonObject{{"bestblockhash",b},{"height",2100}}},
           {"offset",offset},{"winner_script",QString(44,'f')},{"winner_name","Other fork"}}, {});
    check(messages.last()["label"].toString().isEmpty());
    reader.observe(b, 2101);
    check(offset == 0 && limit == 1);
    answer(b, 2101, a);
    check(messages.last()["extend"].toBool());
    reader.observe(c, 2102);
    answer(c, 2102, a); // wrong parent, discard and read the complete branch
    check(offset == 0 && limit == 2048);
    const auto before = messages.size();
    reader.stop();
    answer(c, 2102, a);
    check(messages.size() == before);
    reader.observe(a, 2101); // different tip, same height
    check(limit == 2048);
    answer(b, 2101, c);
    check(messages.last()["action"] == "unavailable");
    reader.observe(c, 0);
    answer(c, 0, genesis);
    check(messages.last()["done"].toBool() && messages.last()["blocks"].toArray().isEmpty());
    std::cout << "PASS ticket series, cancellation, fork replacement and genesis\n";
}
