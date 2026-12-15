// Own reports: the sealed report written by the miner, its root checked
// against a Python-computed fixture and against the chain's work view.
#include "science/own_reports.h"

#include <QCoreApplication>
#include <QEventLoop>
#include <QTemporaryDir>
#include <QTimer>

#include <iostream>
#include <stdexcept>

using namespace pgn::science;

namespace {
void require(bool ok, const std::string& why)
{
    if (!ok) throw std::runtime_error(why);
}

QJsonObject readJson(const QString& path)
{
    QFile file(path);
    require(file.open(QIODevice::ReadOnly), "cannot read " + path.toStdString());
    return QJsonDocument::fromJson(file.readAll()).object();
}

void writeJson(const QString& path, const QJsonObject& value)
{
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile file(path);
    require(file.open(QIODevice::WriteOnly) && file.write(QJsonDocument(value).toJson()) > 0, "cannot write " + path.toStdString());
}

// Reseals a modified body with the same rule as the miner, so that each test
// below fails for its own reason and not for a stale root.
QJsonObject reseal(QJsonObject sealed, const QJsonObject& body)
{
    sealed["body"] = body;
    sealed["report_root"] = QString::fromLatin1(
        QCryptographicHash::hash(QJsonDocument(body).toJson(QJsonDocument::Compact), QCryptographicHash::Sha256).toHex());
    return sealed;
}

QString hashOf(const char* text)
{
    return QString::fromLatin1(QCryptographicHash::hash(text, QCryptographicHash::Sha256).toHex());
}

struct Expected {
    QString genesis, request, ticket, root, countTotal;
};
Expected readme(const QString& folder)
{
    QFile file(QDir(folder).filePath("README.txt"));
    require(file.open(QIODevice::ReadOnly), "the own-report fixture README is missing");
    Expected expected;
    for (const auto& line : QString::fromUtf8(file.readAll()).split('\n')) {
        const auto parts = line.trimmed().split(' ');
        if (parts.size() != 2) continue;
        if (parts[0] == "genesis") expected.genesis = parts[1];
        else if (parts[0] == "request") expected.request = parts[1];
        else if (parts[0] == "ticket") expected.ticket = parts[1];
        else if (parts[0] == "report_root") expected.root = parts[1];
        else if (parts[0] == "count_total") expected.countTotal = parts[1];
    }
    require(!expected.root.isEmpty() && !expected.ticket.isEmpty(), "the own-report fixture README is incomplete");
    return expected;
}

QJsonObject workView(const QString& request, const QString& root, int height, bool pending = false)
{
    QJsonObject row{{"request_id", request}, {"report_root", root}, {"height", height}};
    if (pending) row.insert("source", "gateway_pending");
    return {{"schema", "PGN_WORK_VIEW_V1"}, {"reports", QJsonArray{row}}};
}
}  // namespace

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    try {
        require(argc > 1, "usage: pgn-own-reports-test <own-reports fixture folder>");
        const QString fixtures = QString::fromLocal8Bit(argv[1]);
        const auto expected = readme(fixtures);
        const auto sealed = readJson(QDir(fixtures).filePath(expected.ticket + "/network-report.json"));

        QTemporaryDir state;
        require(state.isValid(), "no temporary folder");
        const auto tickets = QDir(state.path()).filePath("tickets");

        // No tickets yet: nothing, and no error.
        auto scan = readOwnReports(state.path(), expected.genesis);
        require(scan.reports.isEmpty() && scan.skipped.isEmpty() && !scan.hidden, "an empty state invented reports");

        // The Python-sealed report is read, and its root agrees with Qt's hashing.
        writeJson(tickets + "/" + expected.ticket + "/network-report.json", sealed);
        scan = readOwnReports(state.path(), expected.genesis);
        require(scan.skipped.isEmpty(), "the fixture report was skipped: " + scan.skipped.join("; ").toStdString());
        require(scan.reports.size() == 1, "the fixture report was not read");
        const OwnReport report = scan.reports[0];  // a copy: scan is read again below
        require(report.reportRoot == expected.root && report.request == expected.request && report.ticket == expected.ticket,
                "report identity differs from the fixture");
        require(report.best.size() == 3 && report.counts.size() == 100 && report.countTotal == expected.countTotal &&
                    report.positions == "250000000000000" && report.best[0].gap == 1220,
                "report contents differ from the fixture");

        // Reports that must be skipped, each for its own reason.
        const auto body = sealed.value("body").toObject();
        // Each variant lives in a folder named after its own ticket, so only the
        // intended defect remains.
        const auto variant = [&](const char* name, QJsonObject changed, const QString& forcedRoot = {}) {
            const auto ticket = hashOf(name);
            changed["ticket"] = ticket;
            auto computed = changed.value("computed").toObject();
            computed["ticket_id"] = ticket;
            changed["computed"] = computed;
            auto file = reseal(sealed, changed);
            if (!forcedRoot.isEmpty()) file["report_root"] = forcedRoot;
            writeJson(tickets + "/" + ticket + "/network-report.json", file);
            return ticket;
        };
        auto other = body;
        other["genesis"] = hashOf("another chain");
        variant("other-chain", other);
        auto badPair = body;
        auto computed = badPair.value("computed").toObject();
        auto best = computed.value("best").toArray();
        auto pair = best[0].toObject();
        pair["upper_prime"] = "150147706400187773";  // upper - lower no longer equals the gap
        best[0] = pair;
        computed["best"] = best;
        badPair["computed"] = computed;
        variant("bad-pair", badPair);
        auto badRange = body;
        computed = badRange.value("computed").toObject();
        computed["positions"] = "1";
        badRange["computed"] = computed;
        variant("bad-range", badRange);
        variant("tampered", body, hashOf("tampered"));
        writeJson(tickets + "/" + hashOf("moved") + "/network-report.json", sealed);  // folder differs from its ticket
        QDir().mkpath(tickets + "/" + hashOf("still mining"));                     // no report yet: not an error
        QDir().mkpath(tickets + "/not-a-ticket");

        scan = readOwnReports(state.path(), expected.genesis);
        require(scan.reports.size() == 1 && scan.skipped.size() == 5,
                "wrong reports were accepted or skipped: " + scan.skipped.join("; ").toStdString());
        const auto skipped = scan.skipped.join('\n');
        for (const char* reason : {"another chain", "a retained pair is impossible", "range and positions differ",
                                   "report_root does not match the body", "ticket differs from its folder"})
            require(skipped.contains(reason), std::string("missing skip reason: ") + reason);

        // The real reader can advance past a full page of malformed files.
        // No assumption about filesystem order, and no duplicate or lost entry.
        QTemporaryDir paged;
        require(paged.isValid(), "no temporary page folder");
        const auto many = QDir(paged.path()).filePath("tickets");
        writeJson(many + "/" + expected.ticket + "/network-report.json", sealed);
        const auto capacity = int(own_reports_detail::MaxPageFiles);
        for (int i = 0; i < capacity; ++i) {
            const auto folder = hashOf(("malformed-" + std::to_string(i)).c_str());
            writeJson(many + "/" + folder + "/network-report.json", QJsonObject{});
        }
        auto first = readOwnReports(paged.path(), expected.genesis);
        require(first.next && first.page == 1 && first.reports.size() + first.skipped.size() == capacity,
                "the first local page was not bounded");
        OwnReportPolicy policy;
        policy.resume = first.next;
        require(readOwnReports(paged.path(), hashOf("other chain"), policy).cancelled,
                "a cursor crossed a chain boundary");
        auto last = readOwnReports(paged.path(), expected.genesis, policy);
        require(!last.next && last.page == 2 && last.reports.size() + last.skipped.size() == 1,
                "the second local page was lost");
        require(first.reports.size() + last.reports.size() == 1 &&
                    first.skipped.size() + last.skipped.size() == capacity, "pagination changed the sealed corpus");
        require(readOwnReports(paged.path(), expected.genesis, policy).cancelled, "a cursor was consumed twice");

        // The single switch hides everything.
        scan = readOwnReports(state.path(), expected.genesis, OwnReportPolicy{.showUnpublished = false});
        require(scan.hidden && scan.reports.isEmpty(), "the policy switch did not hide own reports");

        // Chain comparison.
        OwnReport mark = report;
        markOnChain(mark, chainReportRoots(workView(expected.request, expected.root, 42)));
        require(mark.onChain == OwnReport::OnChain::Confirmed && mark.chainHeight == 42, "a matching root was not confirmed");
        markOnChain(mark, chainReportRoots(workView(expected.request, hashOf("x"), 42)));
        require(mark.onChain == OwnReport::OnChain::Differs, "a different root was not reported");
        markOnChain(mark, chainReportRoots(workView(expected.request, expected.root, -1, true)));
        require(mark.onChain == OwnReport::OnChain::Pending, "a gateway-pending report was not reported as pending");
        markOnChain(mark, chainReportRoots(workView(hashOf("someone else"), expected.root, 42)));
        require(mark.onChain == OwnReport::OnChain::Absent, "an absent report was not reported");

        // Off the UI thread, with chain lookups; only request ids are asked for.
        QStringList asked;
        OwnReportScan result;
        QString error = "no answer";
        QEventLoop loop;
        const auto read = OwnReportRead::start(state.path(), expected.genesis, {},
            [&](const QString& request, auto reply) {
                asked.append(request);
                reply(workView(expected.request, expected.root, 7), {});
            },
            {}, [&](OwnReportScan scan, QString why) { result = std::move(scan); error = why; loop.quit(); });
        QTimer::singleShot(10000, &loop, &QEventLoop::quit);
        loop.exec();
        require(error.isEmpty() && !read->running(), "the background read failed: " + error.toStdString());
        require(asked == QStringList{expected.request}, "the lookup was asked for something other than request ids");
        require(result.reports.size() == 1 && result.reports[0].onChain == OwnReport::OnChain::Confirmed &&
                    result.reports[0].chainHeight == 7,
                "the background read did not confirm the report on chain");

        // Cancel before the files are read.
        error.clear();
        const auto cancelled = OwnReportRead::start(state.path(), expected.genesis, {}, {}, {},
            [&](OwnReportScan, QString why) { error = why; loop.quit(); });
        cancelled->cancel();
        QTimer::singleShot(10000, &loop, &QEventLoop::quit);
        loop.exec();
        require(error == "cancelled", "cancel did not stop the read");

        // Exports carry the label in the first column of every row.
        const auto csv = QString::fromUtf8(ownPairsCsv(result.reports)).split("\r\n", Qt::SkipEmptyParts);
        require(csv.size() == 4 && csv[0].startsWith("Source,"), "CSV header or row count is wrong");
        for (int i = 1; i < csv.size(); ++i)
            require(csv[i].startsWith(OwnReportLabel + ",") && csv[i].contains("root confirmed on chain"), "a CSV row lost its label");
    } catch (const std::exception& failure) {
        std::cerr << "FAIL own reports: " << failure.what() << "\n";
        return 1;
    }
    std::cout << "PASS own reports: sealed root agrees with Python, invalid reports skipped with their reason, policy switch, "
                 "chain comparison, background read with request-only lookups, labelled CSV\n";
    return 0;
}
