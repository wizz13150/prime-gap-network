// 18A, 20A and 48B: a line opens in BEST, the counters roll, the title of a record lights up. Invented packets only.
#include "motion_bench.h"
#include "gallery/mining_tables_fixture.h"
#include "ui/mining_results_view.h"
#include "ui/rows_open.h"
#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonObject>
#include <QPushButton>
#include <QSettings>
#include <QStandardPaths>
#include <QTableWidget>
#include <QTemporaryDir>
#include <memory>

using namespace bench;
using namespace gallery::fixtures;

int main(int argc, char** argv)
{
    QApplication app(argc, argv);
    app.setStyle(new Quiet);
    QStandardPaths::setTestModeEnabled(true);
    QTemporaryDir home;
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, home.path());
    std::unique_ptr<QWidget> view(pgn::ui::createMiningResultsView(home.path()));
    view->setStyleSheet("QWidget{background:#02131a;color:#e7fff7}");
    view->resize(1380, 700);
    view->show();
    pass(60);
    QList<Pair> best = tableBest(), recent = best;
    const QString ticket(64, 'b');
    auto* table = view->findChild<QTableWidget*>("pgn-results-best");
    auto* sheetOver = static_cast<pgn::ui::RowsOpen*>(table->viewport()->findChild<QWidget*>("pgn-rows-open"));
    check(sheetOver, "no sheet over BEST");
    if (!sheetOver) return 1;
    pgn::ui::presentMiningTicketData(view.get(), tablePacket(best, recent, ticket));
    pass(150);
    check(!sheetOver->moving(), "the first reading opened lines");
    shot(table, true);

    // One gap found: at its rank in BEST, at the top of RECENT.
    best.insert(4, {1477, "28.9", 7}); recent.prepend({1477, "28.9", 7});
    pgn::ui::presentMiningTicketData(view.get(), tablePacket(best, recent, ticket, "mining", 1));
    check(sheetOver->moving(), "a new gap opened no line");
    check(table->item(4, 0)->text().contains("1477") || table->item(4, 0)->text().contains("477"), "the line is not at its rank at once");
    sheetOver->clock().hold(162); shot(table, true);
    sheetOver->clock().hold(360); shot(table, true);
    sheetOver->clock().hold(684); shot(table, true);
    sheetOver->clock().finish();
    const auto last = shot(table, true);
    sheet("18A");
    pass(30);
    table->viewport()->update();
    pass(30);
    check(shot(table) == last, "the sheet left something behind");

    best.insert(2, {1491, "29.1", 8}); recent.prepend({1491, "29.1", 8});
    Paints paints(sheetOver);
    pgn::ui::presentMiningTicketData(view.get(), tablePacket(best, recent, ticket, "mining", 2));
    pass(1900);
    std::cout << "18A one image of the table " << paints.wholeMean() << " ms, then of the line " << paints.mean() << " ms, " << paints.count << " parts, " << paints.whole << " whole" << std::endl;
    Paints under(table->viewport());
    paints.reset();
    pass(1000);
    check(paints.count + paints.whole + under.count + under.whole == 0, "painted after the end");

    // An audit, the next ticket, hidden, no animation: nothing opens.
    best.insert(0, {1520, "30.0", 9});
    pgn::ui::presentMiningTicketData(view.get(), tablePacket(best, recent, ticket, "audit"));
    check(!sheetOver->moving(), "the work of an audit opened a line");
    pgn::ui::presentMiningTicketData(view.get(), tablePacket(best, recent, ticket));
    best.insert(0, {1530, "30.2", 11});
    pgn::ui::presentMiningTicketData(view.get(), tablePacket(best, recent, QString(64, 'd')));
    check(!sheetOver->moving(), "the next ticket opened a line");
    Quiet::on = true;
    best.insert(0, {1540, "30.4", 12});
    pgn::ui::presentMiningTicketData(view.get(), tablePacket(best, recent, QString(64, 'd')));
    check(!sheetOver->moving(), "a line opened although animations are off");
    Quiet::on = false;
    view->hide();
    best.insert(0, {1550, "30.6", 13});
    pgn::ui::presentMiningTicketData(view.get(), tablePacket(best, recent, QString(64, 'd')));
    check(!sheetOver->moving(), "a hidden table opened a line");
    view->show();
    pass(100);

    // The two distributions: the count that grew pushes its bar.
    auto* merits = view->findChild<QTableWidget*>("pgn-results-merit-statistics");
    if (merits) {
        view->findChild<QPushButton*>("pgn-summary-ticket")->click();
        pass(3100);
        shot(merits, true);
        pgn::ui::presentMiningTicketData(view.get(), tablePacket(best, recent, QString(64, 'd'), "mining", 40));
        Paints bars(merits->viewport());
        pass(150); shot(merits, true);
        pass(200); shot(merits, true);
        bars.reset();
        pass(700);
        std::cout << "20A one image of the bars " << bars.mean() << " ms, " << bars.count << " parts, " << bars.whole << " whole" << std::endl;
        pass(400);
        shot(merits, true);
        bars.reset();
        pass(1000);
        check(bars.count + bars.whole == 0, "the bars are painted at rest");
        sheet("20A-barres");
    } else check(false, "no table of merits");

    // The summary: only the lines that changed are painted again.
    pgn::ui::MiningSessionSummary summary;
    summary.setStyleSheet("QWidget{background:#010b10;color:#c9eee7}");
    summary.resize(330, 620);
    const auto counts = [&](int ranges, int gold, int silver, int gap) {
        const auto scope = summaryScope(ranges, gold, silver, gap);
        summary.present(scope, scope, {{"bits", 68}, {"minimum_gap", 954}});
    };
    counts(29, 1, 9, 1410);
    summary.show();
    pass(200);
    const auto calm = shot(&summary);
    Paints lines(&summary);
    counts(29, 1, 9, 1410);
    pass(300);
    check(lines.count == 0, "the same counts moved a line");
    counts(30, 2, 9, 1477);
    pass(20);
    lines.reset();
    pass(130); shot(&summary, true);
    pass(300); shot(&summary, true);
    pass(900);
    std::cout << "20A one image of the lines " << lines.mean() << " ms, " << lines.count << " parts, " << lines.whole << " whole" << std::endl;
    const auto done = shot(&summary, true);
    sheet("20A-resume");
    check(done != calm, "the new counts are not shown");
    summary.update(); pass(40);
    check(shot(&summary) == done, "the counters left something behind");
    lines.reset();
    pass(1000);
    check(lines.count + lines.whole == 0, "the summary is painted at rest");

    // The title of a record.
    QWidget section;
    section.setStyleSheet("QWidget{background:#071b22}");
    auto* title = recordTitle(section);
    section.resize(640, 44);
    section.show();
    pass(60);
    title->present(oneRecord, false);
    check(!title->clock().moving(), "the first check lit the title");
    title->present(pgn::ui::RecordTitle::Nothing, false);
    pass(50);
    shot(&section, true);
    title->present(oneRecord, true);
    check(title->clock().moving() && title->text().contains("1322"), "a record lit nothing");
    pass(20);
    title->clock().hold(90); shot(&section, true);
    title->clock().hold(234); shot(&section, true);
    title->clock().hold(540); shot(&section, true);
    title->clock().finish();
    const auto still = shot(&section, true);
    sheet("48B");
    pass(30); title->update(); pass(30);
    check(shot(&section) == still, "the title left something behind");
    Paints on(title);
    title->present(twoRecords, true);
    pass(1900);
    std::cout << "48B one image of the title " << on.wholeMean() << " ms, " << on.whole << " whole" << std::endl;
    on.reset();
    pass(1000);
    check(on.count + on.whole == 0, "the title is painted at rest");
    std::cout << (failed ? "FAILED" : "PASS") << " mining tables motion" << std::endl;
    return failed ? 1 : 0;
}
