// Number Lens (tab 03) in a real WebView2, fed by a recorded read of the real PGN Gold testnet: the same sources
// Horizon gives it (work view pages, ticket atlas, raw coinbases), decoded and analysed by the shipped code.
// This program only hosts the tab, off the screen; tests/number_lens_tab_test.cjs opens every view in it and judges
// what is on the page. Usage: pgn-number-lens-tab-test <chain.qz> <profile folder> [miner folder]
// The gaps of each size are counted by the shipped code in the files these variables name: PGN_LENS_CORPUS, a database of
// the extra corpus; PGN_LENS_REPORTS, the audited tickets it belongs to (PGN_NUMBER_LENS_DISCLOSURES_V1) in the place of
// the recorded ones; PGN_LENS_OWNER, whose tickets are the own ones; PGN_LENS_GAPS, the published gaps that Horizon kept of the same chain.
#include "ui/number_lens_view.h"
#include "ui/recovery_view.h"
#include "wallet/core_rpc.h"
#include "wallet/disclosed_reports.h"
#include "wallet/public_work_snapshot.h"

#include <QApplication>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QStandardPaths>
#include <QTabWidget>
#include <QTimer>

#include <iostream>

namespace {
QJsonObject chain;

// A node that still starts: its first two answers to each read are refusals, as on 23 Dec 2026 when the tab stayed on
// "Not connected". Every check of the .cjs therefore also proves that the tab asks again by itself.
bool starting(int& asked) { return ++asked <= 2; }

// The atlas as Core answers it: the whole domain, or the range asked for.
void atlas(const QString& start, const QString& end, int, pgn::ui::NumberLensReply reply) {
    static int asked = 0;
    if (starting(asked)) return reply({}, "Verified Core connection and bounded atlas required");
    const auto views = chain.value("atlases").toArray();
    if (start.isEmpty()) return reply(views.at(0).toObject(), {});
    for (const auto& view : views)
        if (view.toObject().value("start") == start && view.toObject().value("end") == end) return reply(view.toObject(), {});
    reply({}, "This range was not recorded");
}
}

int main(int argc, char** argv) {
    qputenv("QT_QPA_PLATFORM", "windows");  // WebView2 needs a real window; it stays off the screen.
    QApplication app(argc, argv);
    if (argc < 3) return 2;
    qputenv("WEBVIEW2_USER_DATA_FOLDER", argv[2]);
    QFile file(QString::fromLocal8Bit(argv[1]));
    if (!file.open(QIODevice::ReadOnly)) return 2;
    chain = QJsonDocument::fromJson(qUncompress(file.readAll())).object();
    const auto genesis = chain.value("genesis").toString();
    const auto blocks = chain.value("blocks").toArray();
    if (genesis.isEmpty() || blocks.isEmpty()) return 2;

    pgn::ui::NumberLensSources sources;
    sources.atlas = atlas;
    sources.fullNode = true;
    sources.genesis = genesis;
    sources.minerState = argc > 3 ? QString::fromLocal8Bit(argv[3]) : QString();
    sources.disclosures = [genesis](pgn::ui::NumberLensReply reply, std::function<void(int, int)> progress) {
        static int asked = 0;
        if (starting(asked)) return reply({}, "Verified Core connection required");
        pgn::wallet::readDisclosedReports(genesis, "full_node", [](int offset, pgn::wallet::DisclosedPageReply page) {
            auto view = chain.value("pages").toArray().at(offset / 100).toObject();
            // The same joining of each ticket with its report and audits as CoreRuntime::readWorkView.
            const bool bound = pgn::wallet::bindNativeTicketRows(view, {});
            page(bound ? view : QJsonObject{}, bound ? QString() : QStringLiteral("Native ticket evidence mismatch"));
        }, std::move(reply), std::move(progress));
    };
    sources.blocks.tip = [](std::function<void(int, QString, QString)> reply) {
        static int asked = 0;
        if (starting(asked)) return reply(0, {}, "Verified Core connection required");
        reply(chain.value("height").toInt(), chain.value("tip").toString(), {});
    };
    sources.blocks.hashAt = [blocks](int height, std::function<void(QString, QString)> reply) {
        reply(blocks.at(height - 1).toObject().value("hash").toString(), {});
    };
    // The recorded blocks come back through the same bound as the real read of a coinbase from Core
    // (CoreRuntime::readCoinbase): a response past it is refused with Core's own message. The
    // environment variable PGN_TEST_CORE_BOUND replaces it, to replay the earlier 256 KiB bound.
    const qsizetype bound = qEnvironmentVariableIsSet("PGN_TEST_CORE_BOUND")
                                ? qEnvironmentVariable("PGN_TEST_CORE_BOUND").toLongLong()
                                : pgn::wallet::coreRpcResponseLimit("getrawtransaction", pgn::wallet::CoreBlockTransactionResponseBytes);
    sources.blocks.blockAt = [blocks, bound](int height, std::function<void(pgn::science::ChainBlock, QString)> reply) {
        const auto row = blocks.at(height - 1).toObject();
        constexpr qsizetype envelope = 100;  // {"result":"...","error":null,"id":"<uuid>"}
        if (row.value("coinbase").toString().size() + envelope > bound)
            return reply({}, QStringLiteral("Core RPC response exceeds %1 byte bound").arg(bound));
        reply({height, row.value("hash").toString(), row.value("previous").toString(), row.value("coinbase").toString()}, {});
    };

    // One person who mined two of the recorded blocks and every other range, on another computer. The first reading comes
    // back empty, as while the node starts: the next blocks read must ask again.
    sources.identity = [known = std::make_shared<bool>(false)](std::function<void(QJsonObject)> consume) {
        if (!std::exchange(*known, true)) return consume({});
        const QJsonObject best{{"gap", 1482}, {"merit", 31.9}, {"block", 31}};
        QJsonArray tickets;
        for (int number = 1; number < 100000; number += 2) tickets.append(number);
        consume({{"ranges", 2442}, {"golds", 2}, {"rosettes", 16716}, {"blocks", QJsonArray{31, 47}}, {"tickets", tickets}, {"longest", best}, {"best", best}});
    };
    if (const auto file = qEnvironmentVariable("PGN_LENS_CORPUS"); !file.isEmpty()) sources.extraCorpusFile = [file] { return file; };
    if (!sources.minerState.isEmpty()) sources.minerRoots = QStringList{sources.minerState};
    sources.countsFile = QString::fromLocal8Bit(argv[2]) + "/gap-counts.bin";
    if (QFile reports(qEnvironmentVariable("PGN_LENS_REPORTS")); reports.open(QIODevice::ReadOnly)) {
        const auto snapshot = QJsonDocument::fromJson(reports.readAll()).object();
        sources.genesis = snapshot.value("genesis").toString();
        sources.gapFile = qEnvironmentVariable("PGN_LENS_GAPS");
        sources.disclosures = [snapshot](pgn::ui::NumberLensReply reply, std::function<void(int, int)>) { reply(snapshot, {}); };
        sources.atlas = [](const QString&, const QString&, int, pgn::ui::NumberLensReply reply) { reply({}, "Not recorded for this chain"); };
        sources.blocks.tip = [](std::function<void(int, QString, QString)> reply) { reply(0, {}, "Not recorded for this chain"); };
        // PGN_LENS_OWNER: the script of the person whose tickets are the own ones; nobody known without it.
        QJsonArray mine;
        for (const auto& row : snapshot.value("rows").toArray())
            if (row.toObject().value("owner") == qEnvironmentVariable("PGN_LENS_OWNER")) mine.append(row.toObject().value("ticket_number").toString().toLongLong());
        sources.identity = [mine](std::function<void(QJsonObject)> consume) {
            consume(mine.isEmpty() ? QJsonObject{} : QJsonObject{{"ranges", mine.size()}, {"golds", 0}, {"rosettes", 0}, {"blocks", QJsonArray{}}, {"tickets", mine}});
        };
    }
    auto* view = pgn::ui::createNumberLensViews(std::move(sources));
    if (!view) { std::cerr << "FAILED: assets/number-lens.rcc is missing\n"; return 2; }
    // As in Horizon: the window opens on another tab, then the tab is clicked.
    auto* corpus = new pgn::ui::RecoverySetupView([] {}, [view] { pgn::ui::setNumberLensCorpusState(view, "On"); });
    corpus->present("D:/PGN corpus", 512ull << 30, {});
    pgn::ui::setNumberLensCorpus(view, corpus);
    pgn::ui::setNumberLensCorpusState(view, "Off");
    QTabWidget window;
    window.addTab(new QWidget, "01");
    window.addTab(view, "03");
    window.setAttribute(Qt::WA_ShowWithoutActivating);
    window.setWindowFlag(Qt::Tool, true);
    window.resize(1380, 620);  // what the tab gets in a 1380 x 728 Horizon window
    window.move(-30000, -30000);
    window.show();
    window.setCurrentWidget(view);
    // The page of the extra corpus is drawn by Qt over the browser: its own pictures, in an ordinary and in a small window.
    if (const auto folder = qEnvironmentVariable("PGN_LENS_PICTURES"); !folder.isEmpty()) {
        auto* wait = new QTimer(view);
        QObject::connect(wait, &QTimer::timeout, view, [=, &window] {
            if (!corpus->isVisible()) return;
            wait->stop();
            for (const int width : {1380, 1100}) {
                window.resize(width, 620);
                QCoreApplication::processEvents();
                std::cout << "extra corpus at " << width << ": " << corpus->x() << "," << corpus->y() << " " << corpus->width() << "x" << corpus->height() << std::endl;
                corpus->grab().save(folder + QString("/extra-corpus-%1.png").arg(width));
            }
            window.resize(1380, 620);
        });
        wait->start(100);
    }
    QTimer::singleShot(15 * 60 * 1000, &app, &QCoreApplication::quit);  // never outlives its test
    return app.exec();
}
