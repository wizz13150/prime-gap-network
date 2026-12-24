// The files of the Number Lens hold everything, once, or do not exist (Alex, 23 Dec 2026: an export of the whole chain
// stopped at 3,897 lines, without the latest tickets). Every count below is past a maximum that used to be there.
#include "science/published_gaps_json.h"
#include "ui/number_lens_bridge.h"
#include "wallet/disclosed_reports.h"

#include <QBuffer>
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QProcess>
#include <QTemporaryDir>
#include <QTimer>

#ifdef Q_OS_LINUX
#include <csignal>
#include <sys/resource.h>
#endif

#include <chrono>
#include <cstdlib>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <thread>

using namespace pgn;

namespace {
const QString genesis(64, 'a');

void require(bool ok, const char* why)
{
    if (!ok) throw std::runtime_error(why);
}
QString hex(int n)
{
    return QString::number(n, 16).rightJustified(64, '0');
}
QByteArray written(const ui::number_lens::ExportWrite& write)
{
    QBuffer out;
    ui::number_lens::ExportRun run;
    require(out.open(QIODevice::WriteOnly) && write(out, run).isEmpty(), "A file was refused");
    return out.data();
}
// A folder on a drive that left home: the window keeps turning, and has its answer after a second at most.
void checkSilentDrive()
{
    using ui::number_lens::Place;
    const auto ask = [](std::function<bool()> there, int& turns, qint64& spent) {
        QEventLoop loop;
        QTimer window;
        QObject::connect(&window, &QTimer::timeout, &loop, [&turns] { ++turns; });
        window.start(10);
        Place got = Place::Silent;
        int answers = 0;
        QElapsedTimer clock;
        clock.start();
        ui::number_lens::askPlace(&loop, std::move(there), [&](Place place) { got = place; ++answers; spent = clock.elapsed(); QTimer::singleShot(100, &loop, &QEventLoop::quit); });
        loop.exec();
        require(answers == 1, "A question to the disk has not one answer");
        return got;
    };
    int turns = 0;
    qint64 spent = 0;
    const QTemporaryDir folder;
    require(ask([at = folder.path()] { return QDir(at).exists(); }, turns, spent) == Place::There && spent < 900, "A folder that is there is not found at once");
    require(ask([at = folder.filePath("gone")] { return QDir(at).exists(); }, turns, spent) == Place::Gone && spent < 900, "A folder that is gone is not told at once");
    turns = 0;
    const auto drive = ask([] { std::this_thread::sleep_for(std::chrono::seconds(4)); return true; }, turns, spent);
    require(drive == Place::Silent && spent >= 1000 && spent < 3000, "A drive that does not answer is waited for");
    require(turns > 20, "The window stops while a drive does not answer");
}
// A list of one row (braces would copy the row instead).
QJsonArray one(const QJsonArray& row)
{
    QJsonArray list;
    list.append(row);
    return list;
}
QByteArray content(const QString& path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

// The node lists its reports from the newest settlement to the oldest; number i + 1 is the i-th settled of the chain.
QJsonObject page(int offset, int rows, int pending = 0, int skip = 0)
{
    QJsonArray leases, reports, audits;
    const int total = pending + rows - skip;
    for (int i = offset; i < std::min(total, offset + 100); ++i) {
        if (i < pending) {
            leases.append(QJsonObject{{"request", hex(9000000 + skip + i)}, {"source", "gateway_pending"}});
            continue;
        }
        const int number = rows - skip - (i - pending), height = 1 + number / 6;
        const qint64 start = 1000000 + qint64(number) * 7919 % 1000003 * 1000;
        const auto id = hex(number);
        leases.append(QJsonObject{{"request", id}, {"start", QString::number(start)}, {"end", QString::number(start + 1000)},
                                  {"ticket_number", QString::number(number)}, {"state", "audits_passed"}, {"settlement_height", height}});
        reports.append(QJsonObject{{"request_id", id}, {"block", hex(height)}, {"height", height}, {"commitment_height", height}});
        audits.append(QJsonObject{{"request_id", id}, {"audited", true}});
    }
    return {{"schema", "PGN_WORK_VIEW_V1"}, {"kind", "tickets"}, {"offset", offset}, {"reports", reports}, {"audits", audits},
            {"state", QJsonObject{{"genesis", genesis}, {"bestblockhash", hex(77)}, {"height", 1 + rows / 6}, {"leases", leases},
                                  {"active_lease_count", total}}}};
}
QJsonObject read(const wallet::DisclosedPageRead& pages)
{
    QJsonObject snapshot;
    QString error = "no answer";
    wallet::readDisclosedReports(genesis, "full_node", pages, [&](QJsonObject value, QString why) { snapshot = value; error = why; });
    require(error.isEmpty(), "The chain could not be read");
    return snapshot;
}

void checkTickets()
{
    constexpr int tickets = 45678;
    const auto snapshot = read([](int offset, wallet::DisclosedPageReply reply) { reply(page(offset, tickets), {}); });
    const auto csv = written([&](QIODevice& out, ui::number_lens::ExportRun&) { wallet::writeDisclosuresCsv(snapshot, out); return QString(); });
    require(csv.endsWith("\r\n"), "The last line is cut");
    const auto lines = csv.split('\n');
    require(lines.size() == tickets + 2, "The file does not hold one line per ticket");
    QSet<int> seen;
    int before = 1 << 30;
    for (int i = 1; i <= tickets; ++i) {
        const auto cells = lines[i].split(',');
        require(cells.size() == 8 && lines[i].endsWith("\"\r"), "A line of the file is broken");
        const auto cell = [&](int k) { return cells[k].mid(1, cells[k].size() - 2).toInt(); };
        const int number = cell(2), settled = cell(4);
        require(settled <= before, "The newest tickets are not first");
        require(settled == 1 + number / 6, "A line does not hold its own ticket");
        before = settled;
        seen.insert(number);
    }
    require(seen.size() == tickets && seen.contains(tickets) && seen.contains(1), "A ticket is missing or written twice");
    require(lines[1].contains("\"" + QByteArray::number(1 + tickets / 6) + "\""), "The latest ticket is not at the top");

    // The JSON file holds the same bytes as before, without its whole text in memory.
    const auto rows = snapshot.value("rows").toArray();
    require(written([&](QIODevice& out, ui::number_lens::ExportRun&) {
                ui::number_lens::writeJsonRows(out, snapshot, "rows", rows.size(), [&](qsizetype i) { return rows.at(i).toObject(); });
                return QString();
            }) == QJsonDocument(snapshot).toJson(QJsonDocument::Indented),
            "The JSON file changed");

    // Unsettled rows are listed first. Some leave between two pages of one tip: the ticket that moved up is still read.
    int asked = 0;
    const auto shifted = read([&](int offset, wallet::DisclosedPageReply reply) { reply(page(offset, 350, ++asked == 1 ? 9 : 4), {}); });
    require(shifted.value("disclosed").toInt() == 350, "A ticket that moved up between two pages was lost");
}

void checkGaps()
{
    science::PublishedGapSnapshot snapshot;
    snapshot.genesis = genesis;
    snapshot.height = 3;
    for (int i = 0; i < 300; ++i) {
        science::PublishedGap gap;
        gap.lower = QString::number(1000003 + 1000 * i);
        gap.gap = 100 + 2 * i;
        gap.upper = QString::number(1000003 + 1000 * i + gap.gap);
        gap.height = 1 + i / 100;
        gap.block = hex(gap.height);
        gap.request = hex(i + 1);
        snapshot.gaps.append(gap);
    }
    auto whole = science::publishedGapsHead(snapshot);
    QJsonArray gaps;
    for (const auto& gap : snapshot.gaps) gaps.append(science::publishedGapJson(gap, "1000000", "1000"));
    whole.insert("gaps", gaps);
    const auto file = [&](const science::PublishedGapSnapshot& from) {
        return written([&](QIODevice& out, ui::number_lens::ExportRun&) {
            ui::number_lens::writeJsonRows(out, science::publishedGapsHead(from), "gaps", from.gaps.size(),
                                           [&](qsizetype i) { return science::publishedGapJson(from.gaps.at(i), "1000000", "1000"); });
            return QString();
        });
    };
    require(file(snapshot) == QJsonDocument(whole).toJson(QJsonDocument::Indented), "The JSON of the gaps changed");
    const auto chain = snapshot;
    snapshot.gaps.clear();
    whole.insert("gaps", QJsonArray{});
    require(file(snapshot) == QJsonDocument(whole).toJson(QJsonDocument::Indented), "The JSON without a gap changed");

    // The Workbench selection: no maximum, the upper prime and the merit of Horizon, no block for a report not on the chain.
    QVector<science::PublishedGap> selection;
    for (int i = 0; i < 60000; ++i) {
        auto gap = chain.gaps[i % 300];
        gap.height = i / 5;
        selection.append(gap);
    }
    selection[0].lower = "150249027458716157561";
    selection[0].upper = "150249027458716159087";
    selection[0].gap = 1526;
    selection[1].height = -1;
    const auto csv = written([&](QIODevice& out, ui::number_lens::ExportRun& run) { science::writeSelectionCsv(selection, out, run.step()); return QString(); });
    require(csv.count('\n') == 60001 && csv.startsWith("block,report,lower_prime,upper_prime,gap,merit\n0," + hex(1).toLatin1() + ",150249027458716157561,150249027458716159087,1526,32.84"),
            "The Workbench selection is not whole");
    require(csv.contains("\n," + hex(2).toLatin1() + ",1001003,1001105,102,"), "A gap that has no block was given one");
    const auto json = science::selectedGapJson(selection[1]);
    require(json.value("block").isNull() && json.value("upper_prime") == "1001105" && json.value("report") == hex(2), "The JSON of a selected gap is wrong");

    // A filtered table: its lines, in its order, with the values of the chain; nothing at all once one of them has left it.
    const auto row = [](const science::PublishedGap& gap) { return QJsonArray{gap.height, gap.request, gap.lower, qint64(gap.gap), int(gap.kind == science::PublishedGap::Kind::Gold)}; };
    auto listed = chain;
    require(science::keepListedGaps(listed, {row(chain.gaps[250]), row(chain.gaps[7])}) && listed.gaps.size() == 2 &&
                listed.gaps[0].lower == chain.gaps[250].lower && listed.gaps[1].upper == chain.gaps[7].upper,
            "A filtered list is not written as it is shown");
    auto moved = chain.gaps[7];
    moved.height = 99;
    listed = chain;
    require(!science::keepListedGaps(listed, one(row(moved))), "A gap that left the chain was written");
    moved = chain.gaps[7];
    moved.request = "-1+cmd";  // a guard: a spreadsheet would run it, and only names Horizon holds are written
    require(!science::keepListedGaps(listed, one(row(moved))), "A name invented by the page was written");
}

// The screen shows this computer's reports 512 at a time; the file holds them all.
void checkOwnGaps(const QString& fixtures)
{
    const auto entries = QDir(fixtures).entryList(QDir::Dirs | QDir::NoDotAndDotDot);
    require(!entries.isEmpty(), "No sealed report to copy");
    auto sealed = QJsonDocument::fromJson(content(fixtures + "/" + entries.first() + "/network-report.json")).object();
    auto body = sealed.value("body").toObject();
    const auto chain = body.value("genesis").toString();
    const auto kept = body.value("computed").toObject().value("best").toArray().size();
    QTemporaryDir state;
    constexpr int reports = 1100;
    for (int i = 1; i <= reports; ++i) {
        auto computed = body.value("computed").toObject();
        computed["ticket_id"] = hex(i);
        body["computed"] = computed;
        body["ticket"] = body["request_id"] = body["issue_context"] = hex(i);
        sealed["body"] = body;
        sealed["report_root"] = QString::fromLatin1(
            QCryptographicHash::hash(QJsonDocument(body).toJson(QJsonDocument::Compact), QCryptographicHash::Sha256).toHex());
        const auto folder = state.filePath("tickets/" + hex(i));
        QFile file(folder + "/network-report.json");
        require(QDir().mkpath(folder) && file.open(QIODevice::WriteOnly) && file.write(QJsonDocument(sealed).toJson()) > 0, "No report written");
    }
    const auto csv = written([&](QIODevice& out, ui::number_lens::ExportRun&) { return science::writeOwnGapsCsv(state.path(), chain, {}, {}, out); });
    require(kept > 0 && csv.count("\r\n") == 1 + reports * kept, "Only a page of this computer's reports was written");
    for (int i = 1; i <= reports; ++i) require(csv.count("\"" + hex(i).toLatin1() + "\"") == kept, "A report is missing or written twice");
    // The page on screen, filtered or chosen in the Workbench: only its lines, with the values of the report.
    const auto scan = science::readOwnReports(state.path(), chain);
    const auto& shown = scan.reports.first();
    auto mine = science::ownGapSnapshot(scan);
    require(mine.height == -1, "Reports that are not on the chain were given a block");
    require(science::keepListedGaps(mine, one(QJsonArray{shown.chainHeight, shown.request, shown.best.last().lower, qint64(shown.best.last().gap), 0})) &&
                mine.gaps.size() == 1 && mine.gaps[0].upper == shown.best.last().upper,
            "A gap of this computer is not found again");
    const auto listed = written([&](QIODevice& out, ui::number_lens::ExportRun& run) { science::writeListedOwnGapsCsv(mine.gaps, {}, {}, out, run.step()); return QString(); });
    require(listed.count("\r\n") == 2 && listed.startsWith(csv.left(csv.indexOf("\r\n"))) && csv.contains(listed.mid(listed.indexOf("\r\n") + 2)),
            "A filtered list of this computer's gaps does not have the lines of the whole file");
    mine = science::ownGapSnapshot(scan);
    auto placed = scan;  // the same reports, once blocks have registered them
    int last = -1, block = 7;
    for (auto& report : placed.reports) { report.chainHeight = block++; if (!report.best.isEmpty()) last = report.chainHeight; }
    require(last > 0 && science::ownGapSnapshot(placed).height == last, "The list of this computer does not say up to which block it goes");
    require(!science::keepListedGaps(mine, one(QJsonArray{shown.chainHeight, shown.request, "7", 4, 0})), "A gap of no report entered the Workbench file");
    const std::atomic_bool stop{true};
    QBuffer cut;
    cut.open(QIODevice::WriteOnly);
    require(!science::writeOwnGapsCsv(state.path(), chain, {}, {}, cut, &stop).isEmpty(), "An interrupted reading passed for a whole file");
}

// Never a cut file under the name the user chose: the former one stays, or none.
void checkInterrupted()
{
    using ui::number_lens::ExportRun;
    const auto saveWhole = [](const QString& to, const ui::number_lens::ExportWrite& write) {
        ExportRun run;
        return ui::number_lens::saveWhole(to, write, run);
    };
    QTemporaryDir folder;
    const auto path = folder.filePath("tickets.csv");
    const QByteArray rows(3 << 20, 'x');
    const auto some = [&](QIODevice& out) { out.write(rows); };
    require(!saveWhole(path, [&](QIODevice& out, ExportRun&) { some(out); return QString("stopped"); }).isEmpty() && !QFile::exists(path),
            "A stopped export left a file");
    require(saveWhole(path, [](QIODevice& out, ExportRun&) { out.write("whole\r\n"); return QString(); }).isEmpty() && content(path) == "whole\r\n",
            "A whole export was not saved");
    require(saveWhole(path, [&](QIODevice& out, ExportRun&) -> QString { some(out); throw std::runtime_error("no memory left"); }) == "no memory left" &&
                content(path) == "whole\r\n",
            "An export that failed replaced the former file");
    // Cancel, in the middle of the rows.
    const auto snapshot = read([](int offset, wallet::DisclosedPageReply reply) { reply(page(offset, 5000), {}); });
    ExportRun run;
    qsizetype last = 0;
    const auto cancelled = ui::number_lens::saveWhole(path, [&](QIODevice& out, ExportRun& own) {
        wallet::writeDisclosuresCsv(snapshot, out, [&, step = own.step()](qsizetype done, qsizetype total) {
            last = done;
            if (done == 2500) own.stop = true;
            return step(done, total);
        });
        return QString();
    }, run);
    require(cancelled == "cancelled" && last == 2500 && run.total == 5000 && content(path) == "whole\r\n",
            "A cancelled export went on, or replaced the former file");
    const auto absent = saveWhole(folder.filePath("absent/tickets.csv"), [](QIODevice&, ExportRun&) { return QString(); });
    require(!absent.isEmpty() && !absent.endsWith('.'), "A missing folder was not reported, or with a full stop of its own");
#ifdef Q_OS_LINUX
    // A disk that fills up: the write itself fails, in the middle.
    std::signal(SIGXFSZ, SIG_IGN);
    rlimit before{};
    getrlimit(RLIMIT_FSIZE, &before);
    auto small = before;
    small.rlim_cur = 1 << 20;
    setrlimit(RLIMIT_FSIZE, &small);
    const auto full = saveWhole(path, [&](QIODevice& out, ExportRun&) { some(out); return QString(); });
    // It fills up on the very last bytes, which wait in memory until the file is closed.
    const auto end = saveWhole(path, [&](QIODevice& out, ExportRun&) {
        out.write(rows.left((1 << 20) - 100));
        out.write(rows.left(200));
        return QString();
    });
    setrlimit(RLIMIT_FSIZE, &before);
    require(!full.isEmpty() && content(path) == "whole\r\n", "A full disk replaced the former file or passed for a success");
    require(end.contains("disk is full") && content(path) == "whole\r\n", "The last bytes were lost and the file passed for whole");
#endif
    // Horizon stopped dead in the middle of the rows.
    QProcess cut;
    cut.start(QCoreApplication::applicationFilePath(), {"--stop-inside", path});
    require(cut.waitForFinished() && cut.exitCode() == 3, "The interrupted export did not run");
    require(content(path) == "whole\r\n", "An export cut by a stop replaced the former file");
    require(QDir(folder.path()).entryList({"*.csv"}, QDir::Files) == QStringList{"tickets.csv"}, "A cut file looks like an export");
}
}

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    if (argc > 2 && QByteArray(argv[1]) == "--stop-inside")
        ui::number_lens::saveWhole(QString::fromLocal8Bit(argv[2]), [](QIODevice& out, ui::number_lens::ExportRun&) -> QString {
            out.write(QByteArray(3 << 20, 'x'));
            std::_Exit(3);
        }, *std::make_unique<ui::number_lens::ExportRun>());
    try {
        checkTickets();
        checkGaps();
        if (argc > 1) checkOwnGaps(QString::fromLocal8Bit(argv[1]));
        checkInterrupted();
        checkSilentDrive();
    } catch (const std::exception& failure) {
        std::cerr << "FAIL number lens export: " << failure.what() << "\n";
        return 1;
    }
    std::cout << "PASS number lens export: 45,678 tickets once each and newest first, same JSON bytes, every page of this "
                 "computer's reports, no maximum in a selection, no cut file after an error, a cancel, a full disk or a stop\n";
    return 0;
}
