// The exports of the Number Lens driven in its real page, from the click to the file (Alex, 23 Dec 2026: a file that is
// not whole must never pass for a whole one). Offscreen, on a made-up chain; the choice of the file is accepted by itself.
#include "ui/number_lens_view.h"
#include "wallet/disclosed_reports.h"

#include <QApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileDialog>
#include <QLineEdit>
#include <QTemporaryDir>
#include <QTimer>
#include <QWebEngineView>

#include <cstdlib>
#include <iostream>
#include <stdexcept>

using namespace pgn;

namespace {
constexpr int Tickets = 4500, Blocks = 401;
const QString genesis(64, 'a');
bool answers = true;  // whether the node answers

void require(bool ok, const char* why)
{
    if (!ok) throw std::runtime_error(why);
}
QString hex(int n)
{
    return QString::number(n, 16).rightJustified(64, '0');
}
QJsonObject page(int offset)
{
    QJsonArray leases, reports, audits;
    for (int i = offset; i < std::min(Tickets, offset + 100); ++i) {
        const int number = Tickets - i, height = 1 + (number - 1) * Blocks / Tickets;
        const auto id = hex(number), start = QString::number(1000000 + number * 1000);
        leases.append(QJsonObject{{"request", id}, {"start", start}, {"end", QString::number(1001000 + number * 1000)},
                                  {"ticket_number", QString::number(number)}, {"state", "audits_passed"}, {"settlement_height", height}});
        reports.append(QJsonObject{{"request_id", id}, {"block", hex(height)}, {"height", height}, {"commitment_height", height}});
        audits.append(QJsonObject{{"request_id", id}, {"audited", true}});
    }
    return {{"schema", "PGN_WORK_VIEW_V1"}, {"kind", "tickets"}, {"offset", offset}, {"reports", reports}, {"audits", audits},
            {"state", QJsonObject{{"genesis", genesis}, {"bestblockhash", hex(Blocks)}, {"height", Blocks}, {"leases", leases},
                                  {"active_lease_count", Tickets}, {"range_origin", "1000000"}, {"range_limit", "9000000"},
                                  {"ticket_width", "1000"}}}};
}

struct Lens {
    QTemporaryDir folder;
    QWidget* view{};
    QWebEngineView* web{};

    QVariant js(const QString& code)
    {
        QVariant answer;
        bool answered = false;
        QEventLoop loop;
        web->page()->runJavaScript(code, [&](const QVariant& value) { answer = value; answered = true; loop.quit(); });
        if (!answered) loop.exec();
        return answer;
    }
    void wait(const QString& code, const char* why)
    {
        for (QElapsedTimer spent = [] { QElapsedTimer t; t.start(); return t; }(); !js(code).toBool();) {
            require(spent.elapsed() < 60000, why);
            QEventLoop pause;
            QTimer::singleShot(50, &pause, &QEventLoop::quit);
            pause.exec();
        }
    }
    QString status() { return js("byId('export-status').innerText").toString(); }
    void click(const QString& key)
    {
        js("exportStatus('')");
        js("document.querySelector('" + key + "').click()");
    }
    QList<QByteArray> lines(const QString& name)
    {
        QFile file(folder.filePath(name));
        return file.open(QIODevice::ReadOnly) ? file.readAll().split('\n') : QList<QByteArray>{};
    }
};

void run(const QString& coinbase)
{
    Lens lens;
    ui::NumberLensSources sources;
    sources.fullNode = true;
    sources.genesis = genesis;
    sources.atlas = [](const QString&, const QString&, int, ui::NumberLensReply reply) { reply({}, "absent"); };
    sources.disclosures = [](ui::NumberLensReply done, std::function<void(int, int)> progress) {
        wallet::readDisclosedReports(genesis, "full_node", [](int offset, wallet::DisclosedPageReply reply) {
            QTimer::singleShot(answers ? 0 : 1500, [offset, reply] {
                if (answers) reply(page(offset), {});
                else reply({}, "Connection refused");
            });
        }, std::move(done), std::move(progress));
    };
    sources.blocks.tip = [](auto reply) { if (answers) reply(Blocks, hex(Blocks), {}); else reply(0, {}, "Connection refused"); };
    sources.blocks.hashAt = [](int height, auto reply) { reply(hex(height), {}); };
    sources.blocks.blockAt = [coinbase](int height, auto reply) {
        QTimer::singleShot(0, [=] { reply({height, hex(height), height == 1 ? genesis : hex(height - 1), coinbase}, {}); });
    };
    lens.view = ui::createNumberLensViews(std::move(sources));
    require(lens.view, "The page is missing");
    lens.view->resize(1200, 800);
    lens.view->show();
    lens.web = lens.view->findChild<QWebEngineView*>();

    QTimer accept;
    QObject::connect(&accept, &QTimer::timeout, [&] {
        for (auto* widget : QApplication::topLevelWidgets())
            if (auto* dialog = qobject_cast<QFileDialog*>(widget); dialog && dialog->isVisible()) {
                dialog->findChild<QLineEdit*>()->setText(lens.folder.filePath(QFileInfo(dialog->selectedFiles().value(0)).fileName()));
                QMetaObject::invokeMethod(dialog, "accept", Qt::QueuedConnection);
            }
    });
    accept.start(30);

    lens.wait("typeof byId==='function'", "The page did not open");
    lens.js("lensSend('refresh-extremes',{force:true})");
    lens.wait("window.pgnLive?.status==='ready'&&window.pgnScience.store.chain.gaps.length>0", "The chain was not read");

    // Every revealed report, and a last line that says where the file is.
    lens.click("[data-export=\"disclosures-csv\"]");
    lens.wait("/^Saved/.test(byId('export-status').textContent)", "The reports were not saved");
    require(lens.lines(QStringLiteral("pgn-revealed-reports-h%1.csv").arg(Blocks)).size() == Tickets + 2, "Reports are missing in the file");
    require(lens.status().contains("Open folder"), "The saved file cannot be reached from the page");

    // A Workbench selection larger than one message of the page.
    lens.js("show('workbench-live')");
    lens.wait("byId('workbench-rows').children.length>0", "The Workbench is empty");
    const int gaps = lens.js("window.pgnScience.store.chain.gaps.length").toInt();
    require(gaps > 401, "The selection is too small for this test");
    lens.click("#workbench-csv");
    lens.wait("/^(Saved|Export failed)/.test(byId('export-status').textContent)", "The selection had no answer");
    require(lens.lines("pgn-workbench-selection.csv").size() == gaps + 2, "Gaps of the selection are missing in the file");

    // Another source without a gap: nothing of the chain stays on screen, nor leaves under the new name.
    require(QFile::remove(lens.folder.filePath("pgn-workbench-selection.csv")), "No file to remove");
    lens.js("byId('workbench-bhi').value=20;byId('workbench-bhi').dispatchEvent(new Event('change'))");
    require(!lens.js("byId('workbench-csv').disabled").toBool(), "A selection of twenty blocks cannot be saved");
    lens.js("byId('workbench-source').value='own';byId('workbench-source').dispatchEvent(new Event('change'))");
    lens.click("#workbench-csv");
    QEventLoop pause;
    QTimer::singleShot(1500, &pause, &QEventLoop::quit);
    pause.exec();
    require(!QFile::exists(lens.folder.filePath("pgn-workbench-selection.csv")), "The gaps of the chain were saved as this computer's");
    require(lens.js("byId('workbench-rows').children.length").toInt() == 0, "The gaps of the chain stay on screen as this computer's");

    // The node stops answering: a reason, and no file. Cancel answers at once.
    answers = false;
    lens.click("[data-export=\"published-csv\"]");
    lens.wait("/^(Saved|Export failed)/.test(byId('export-status').textContent)", "The export of the gaps had no answer");
    require(lens.status().contains("Connection refused") && !QFile::exists(lens.folder.filePath(QStringLiteral("pgn-published-gaps-h%1.csv").arg(Blocks))),
            "A file without the newest blocks was saved");
    lens.click("[data-export=\"disclosures-json\"]");
    lens.wait("/^Reading/.test(byId('export-status').textContent)", "The reading is not shown");
    lens.js("byId('export-status').querySelector('button').click()");
    lens.wait("/^Export cancelled/.test(byId('export-status').textContent)", "Cancel had no answer");
    require(!QFile::exists(lens.folder.filePath(QStringLiteral("pgn-revealed-reports-h%1.json").arg(Blocks))), "A cancelled export left a file");
}
}

int main(int argc, char** argv)
{
    QApplication app(argc, argv);
    QFile coinbase(argc > 1 ? QString::fromLocal8Bit(argv[1]) : QString());
    int result = 0;
    try {
        require(coinbase.open(QIODevice::ReadOnly), "No recorded block");
        const auto text = QString::fromLatin1(coinbase.readAll()).trimmed();
        run(text.startsWith('{') ? QJsonDocument::fromJson(text.toUtf8()).object().value("coinbase_hex").toString() : text);
        std::cout << "PASS number lens page export: every report and gap saved, no gap of another source, no file without the newest blocks\n";
    } catch (const std::exception& failure) {
        std::cerr << "FAIL number lens page export: " << failure.what() << "\n";
        result = 1;
    }
    std::cout.flush();
    std::_Exit(result);  // the embedded browser is slow to close, and nothing is left to test
}
