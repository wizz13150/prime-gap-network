#include "ui/ticket_series_reader.h"
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QList>
#include <QTemporaryDir>
#include <QThread>
#include <iostream>
#include <stdexcept>

using pgn::ui::TicketSeriesReader;
static void check(bool valid) {
    if (!valid) throw std::runtime_error("Ticket graph read failed");
}

// A start after another one: the graph shows from the kept file before the node answers, and only the new blocks are read.
static void keptBetweenStarts(QCoreApplication& app) {
    const QString a(64, 'a'), b(64, 'b'), c(64, 'c'), genesis(64, '5');
    QTemporaryDir folder;
    const auto file = folder.filePath("runtime/ticket-curve.json");
    struct Start {
        TicketSeriesReader reader;
        QList<QJsonObject> messages;
        TicketSeriesReader::Reply reply;
        int offset = -1, limit = -1, requests = 0;
        Start(const QString& path, const QString& chain) {
            reader.keepIn(path, chain);
            reader.read = [this](int first, int size, TicketSeriesReader::Reply done) {
                ++requests; offset = first; limit = size; reply = std::move(done);
            };
            reader.publish = [this](QJsonObject message) { messages.append(message); };
        }
        void answer(const QString& tip, int height, const QString& previous) {
            QJsonArray rows;
            for (int i = 0; i < qMin(limit, height-offset); ++i)
                rows.append(QJsonArray{1800000000 + 600*(height-offset-i), (height-offset-i) % 3});
            reply({{"state",QJsonObject{{"bestblockhash",tip},{"height",height}}},
                   {"previous",previous},{"offset",offset},{"blocks",rows}}, {});
        }
    };
    const auto until = [&](const std::function<bool()>& ready) {
        QElapsedTimer waited; waited.start();
        while (!ready() && waited.elapsed() < 5000) { app.processEvents(); QThread::msleep(2); }
        check(ready());
    };
    const auto heightKept = [&] { return TicketSeriesReader::unpack(file, genesis).value("height").toInt(); };
    {
        Start first(file, genesis);
        first.reader.open();
        first.reader.observe(a, 300); // the head arrives while the missing file is looked for
        until([&] { return first.requests == 1; });
        check(first.messages.size() == 1 && first.messages[0]["action"] == "loading");
        first.answer(a, 300, genesis);
        until([&] { return heightKept() == 300; });
    }
    {
        Start second(file, genesis);
        second.reader.open();
        until([&] { return !second.messages.isEmpty(); });
        check(second.requests == 0 && second.messages[0]["action"] == "blocks" && second.messages[0]["done"].toBool());
        check(second.messages[0]["tip"] == a && second.messages[0]["blocks"].toArray().size() == 300);
        second.reader.observe(b, 302);
        check(second.requests == 1 && second.offset == 0 && second.limit == 2);
        check(second.messages.size() == 1); // the graph stays on screen meanwhile
        second.reply({}, "busy"); // the node is still starting: nothing is taken away
        check(second.messages.size() == 1);
        second.reader.stop();
        second.reader.observe(b, 302);
        second.answer(b, 302, a);
        check(second.messages.last()["extend"].toBool() && second.messages.last()["done"].toBool());
        until([&] { return heightKept() == 302; });
        const auto rows = TicketSeriesReader::unpack(file, genesis).value("blocks").toArray();
        for (int i = 0; i < rows.size(); ++i) check(rows[i].toArray()[0].toInteger() == 1800000000 + 600*(302-i));
        // The page starts again: it is given the whole series, without a read.
        second.reader.reset();
        second.reader.open();
        check(second.requests == 2 && !second.messages.last()["extend"].toBool() &&
              second.messages.last()["blocks"].toArray().size() == 302);
    }
    // A long chain leaves in pieces, in order, and only the last one closes it.
    {
        const auto longFile = file + ".long";
        QJsonArray rows;
        for (int i = 0; i < 5000; ++i) rows.append(QJsonArray{qint64(1800000000) + 600 * (5000 - i), i % 7});
        QFile kept(longFile);
        check(kept.open(QIODevice::WriteOnly));
        kept.write(QJsonDocument(QJsonObject{{"schema","PGN_TICKET_CURVE_V1"},{"genesis",genesis},{"tip",a},{"height",5000},{"blocks",rows}}).toJson());
        kept.close();
        Start start(longFile, genesis);
        start.reader.open();
        until([&] { return !start.messages.isEmpty(); });
        check(start.messages.size() == 3 && start.requests == 0);
        QJsonArray joined;
        for (const auto& message : start.messages) {
            check(message["offset"].toInt() == joined.size() && message["blocks"].toArray().size() <= 2048 && !message["extend"].toBool());
            for (const auto& row : message["blocks"].toArray()) joined.append(row);
            check(message["done"].toBool() == (joined.size() == 5000));
        }
        check(joined == rows);
    }
    {
        Start third(file, genesis); // the kept branch lost: everything is replaced
        third.reader.open();
        until([&] { return !third.messages.isEmpty(); });
        third.reader.observe(c, 303);
        third.answer(c, 303, a);
        until([&] { return third.requests == 2; });
        check(third.offset == 0 && third.limit == 303);
        third.answer(c, 303, genesis);
        check(!third.messages.last()["extend"].toBool());
        until([&] { return heightKept() == 303; });
    }
    check(TicketSeriesReader::unpack(file, QString(64, '6')).isEmpty()); // another chain
    { QFile cut(file); check(cut.open(QIODevice::ReadWrite) && cut.resize(cut.size() / 2)); }
    check(TicketSeriesReader::unpack(file, genesis).isEmpty());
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
    keptBetweenStarts(app);
    std::cout << "PASS ticket series kept between starts, cancellation, fork replacement and genesis\n";
}
