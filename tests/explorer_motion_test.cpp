// The movements of the Block Explorer. Argument: a folder for the pictures.
#include "ui/explorer_chart.h"
#include "ui/screen_motion.h"
#include "gallery/chain_explorer_fixture.h"
#include "ui/explorer_widgets.h"
#include "screen_bench.h"

#include <QMouseEvent>

using namespace pgn::ui;
using namespace gallery::explorer_fixture;
using bench::check;

namespace {
bool still(BlockLifeView& v, bench::Paints& paints) { bench::pass(60); paints.reset(); bench::pass(1000); return paints.count == 0 && !v.moving(); }

// 3A: the block takes its tickets, their audits, its Gold, pays, and joins the chain.
void assembly()
{
    BlockLifeView v;
    dress(v);
    v.resize(1000, 340);
    v.tip = 977;
    bench::Paints paints(&v);
    v.present(sealed(), true);
    check(!v.moving() && v.instant() == BlockLifeView::Whole, "3A hidden: it moves");
    v.show();
    bench::pass(60);
    const auto last = bench::shot(&v, "3A-end");
    check(still(v, paints), "3A: the first picture moves");
    v.replay();
    check(v.moving() && v.instant() < 500, "3A: a replay does not start");
    for (const auto& [ms, what] : {std::pair{1500, "tickets"}, {3900, "audits"}, {5400, "gold"}, {5800, "seal"}, {6900, "payments"}, {8600, "chain"}}) {
        v.holdAt(ms);
        check(bench::shot(&v, QString("3A-%1").arg(what)) != last, QString("3A at %1 ms: nothing to see").arg(ms));
    }
    v.holdAt(BlockLifeView::Whole);
    check(bench::shot(&v) == last, "3A: the last instant is not the still picture");
    // Whole, at its real pace, from the Gold: what one picture costs.
    v.arrive(sealed());
    check(v.instant() >= BlockLifeView::StepAt[BlockLifeView::Gold], "3A: a block just arrived starts from its tickets");
    paints.reset();
    bench::pass(BlockLifeView::Whole - BlockLifeView::StepAt[BlockLifeView::Gold] + 200);
    std::cout << "3A: " << paints.count << " paintings, " << paints.mean() << " ms each, worst " << paints.worst / 1e6 << std::endl;
    check(!v.moving() && bench::shot(&v) == last, "3A: it does not end on the still picture");
    check(still(v, paints), "3A: at rest it is painted again");
    // A step in one click, and the bar dragged.
    const auto bar = v.stepBar();
    const auto at = [&](int ms) { return QPointF(bar.left() + bar.width() * ms / BlockLifeView::Whole, bar.center().y()); };
    const auto mouse = [&](QEvent::Type type, QPointF where) { QMouseEvent e(type, where, v.mapToGlobal(where), Qt::LeftButton, type == QEvent::MouseButtonRelease ? Qt::NoButton : Qt::LeftButton, Qt::NoModifier); QCoreApplication::sendEvent(&v, &e); };
    mouse(QEvent::MouseButtonPress, at(5500)); mouse(QEvent::MouseButtonRelease, at(5500));
    check(v.moving() && std::abs(v.instant() - BlockLifeView::StepAt[BlockLifeView::Gold]) < 200, "3A: a click does not go back to its step");
    mouse(QEvent::MouseButtonPress, at(5500)); mouse(QEvent::MouseMove, at(3300));
    check(!v.moving() && std::abs(v.instant() - 3300) < 60, "3A: the bar does not follow the hand");
    mouse(QEvent::MouseButtonRelease, at(3300));
    check(v.moving() && std::abs(v.instant() - 3300) < 200, "3A: it does not go on from where the bar was left");
    v.hide();
    check(!v.moving(), "3A: it goes on while hidden");
    v.show();
    bench::Quiet::on = true;
    v.replay();
    bench::pass(30);
    check(!v.moving() && bench::shot(&v) == last, "3A without animations: not the still picture");
    bench::Quiet::on = false;
    // A block of 120 tickets, and a small place.
    v.present(sealed(120), false);
    bench::shot(&v, "3A-120-tickets");
    v.replay();
    v.holdAt(1800);
    bench::shot(&v, "3A-120-moving");
    v.resize(700, 170);
    v.present(sealed(), false);
    bench::pass(30);
    bench::shot(&v, "3A-small");
    v.resize(1000, 340);
}

// 4A: each ticket in the column of its state.
void threeColumns()
{
    BlockLifeView v;
    dress(v);
    v.setObjectName("live");
    v.resize(1100, 330);
    v.show();
    bench::pass(60);
    bench::Paints paints(&v);
    check(v.observe(built()).isEmpty() && !v.moving(), "4A: the first look moves something");
    bench::shot(&v, "4A-before");
    check(v.auditsDone() == "9 of 14 audits done", "4A: 3 tickets in audit and 4 ready: " + v.auditsDone());
    check(v.observe(built()).isEmpty() && !v.moving(), "4A: the same answer moves something");
    const auto next = liveChanges();
    const auto facts = v.observe(next);
    check(facts.size() == 5 && v.moving(), QString("4A: %1 facts for 5").arg(facts.size()));
    for (const int ms : {200, 420}) { v.holdNews(ms); bench::shot(&v, QString("4A-moving-%1").arg(ms)); }
    v.observe(next);
    check(!v.moving(), "4A: an answer without news moves something");
    const auto last = bench::shot(&v, "4A-after");
    v.forget();
    v.observe(built());
    paints.reset();
    v.observe(next);
    bench::pass(1300);
    std::cout << "4A: " << paints.count << " paintings, " << paints.mean() << " ms each, worst " << paints.worst / 1e6 << std::endl;
    check(!v.moving() && bench::shot(&v) == last, "4A: it does not end on the still picture");
    check(still(v, paints), "4A: at rest it is painted again");
    bench::Quiet::on = true;
    v.observe(built());
    v.observe(next);
    check(!v.moving() && bench::shot(&v) == last, "4A without animations: not the still picture");
    bench::Quiet::on = false;
    // Five hundred tickets, twenty of them change at once: one movement.
    v.forget();
    v.observe(built(500));
    bench::shot(&v, "4A-500");
    check(v.auditsDone() == "9 of 348 audits done", "4A: the audits of the tickets that are ready are not counted: " + v.auditsDone());
    auto crowd = built(500);
    for (int i = 0; i < 20; ++i) crowd.tickets[11 + 3 * i + 1].stage = "pending_audits";
    v.observe(crowd);
    v.holdNews(300);
    bench::shot(&v, "4A-500-moving");
    std::cout << "4A, 500 tickets: " << v.paintNs() / 1e6 << " ms a painting" << std::endl;
}
// 2A: the new block goes down from the card above and becomes the first row, the others make room for it.
void arrival()
{
    QWidget page;
    page.setStyleSheet("background:#04161b;color:#e8fffb;font:13px 'Segoe UI';");
    page.resize(560, 330);
    ArrivalFixture arrival(page);
    auto* next = arrival.next;
    auto* list = arrival.list;
    arrival.fill(976);
    next->present("Block 977", "3 searching · 2 in audit · 6 ready");
    page.show();
    QCursor::setPos(page.mapToGlobal(QPoint(900, 900)));
    bench::pass(60);
    check(!next->moving() && !list->arriving(), "2A: the first reading moves something");
    bench::shot(&page, "2A-before");
    arrival.come(977, 1);
    check(list->item(0, 0)->text() == "977" && next->text().startsWith("Block 978"), "2A: the new block is not there at once");
    check(list->sliding() && next->moving(), "2A: nothing goes down");
    for (const int ms : {150, 330}) { list->hold(ms); next->hold(ms); bench::shot(&page, QString("2A-moving-%1").arg(ms)); }
    list->cell(0, 1, "Named late");
    list->beforeArrival();
    check(!list->sliding(), "2A: another arrival does not end the first");
    arrival.fill(976);
    bench::Paints paints(list->viewport());
    arrival.come(977, 1);
    bench::pass(700);
    std::cout << "2A: " << paints.count << " paintings, " << paints.mean() << " ms each, worst " << paints.worst / 1e6 << std::endl;
    check(!list->sliding() && list->arriving(), "2A: the light does not stay after the slide");
    bench::pass(1300);
    paints.reset();
    bench::pass(1000);
    check(!paints.count && !list->arriving(), "2A: at rest the list is painted again");
    arrival.come(997, 20);
    check(list->sliding(), "2A: twenty blocks at once do not go down together");
    list->hold(200);
    bench::shot(&page, "2A-twenty");
    // A pointer over the list, or a reader further down: no slide.
    QHoverEvent enter(QEvent::HoverEnter, QPointF(20, 20), QPointF(20, 20), QPointF(-1, -1));
    QCoreApplication::sendEvent(list->viewport(), &enter);
    check(!list->sliding(), "2A: the rows move under the pointer");
    list->verticalScrollBar()->setValue(3);
    list->beforeArrival(); arrival.fill(998); list->arrive(1);
    check(!list->sliding(), "2A: the rows move under a reader further down");
    bench::Quiet::on = true;
    list->verticalScrollBar()->setValue(0);
    arrival.come(999, 1);
    check(!list->arriving() && !next->moving(), "2A without animations: something moves");
    bench::Quiet::on = false;
}

// 41A: a figure rolls to its value, a pot takes in or pays out; no level stays. 42A: the point climbs to its merit.
void cards()
{
    QWidget page;
    page.setObjectName("page");
    page.setStyleSheet("#page{background:#04161b;}QFrame#pgn-explorer-fact{background:#061b22;border:1px solid #17434d;border-radius:8px;}");
    page.resize(660, 190);
    ExplorerFact tip(&page), pot(&page);
    tip.setGeometry(10, 10, 200, 70);
    pot.setGeometry(230, 10, 200, 70);
    ExplorerLine height("976", true, &tip), coins("212.40 tPGN", true, &pot);
    for (auto* line : {&height, &coins}) { line->setGeometry(14, 24, 170, 30); line->setStyleSheet(FactValueStyle); }
    MeritScale scale(&page);
    scale.setGeometry(10, 100, 640, 74);
    scale.present(28, 29.541, 31.02);
    page.show();
    bench::pass(60);
    const auto empty = bench::shot(&pot);
    pot.fill(.6, QColor("#ffd700"));
    bench::pass(60);
    bench::Paints paints(&pot), climbs(&scale);
    const auto before = bench::shot(&pot);
    check(before != empty, "41A: the level of a pot does not show at rest");
    changeFact(height, "977", QColor("#ffd700"));
    changeFact(coins, "0.00 tPGN", QColor("#ffd700"));
    pot.fill(0, QColor("#ffd700"));
    pot.pour(false, QColor("#ffd700"));
    scale.climb();
    check(height.moving() && pot.moving() && scale.moving(), "41A, 42A: nothing moves");
    height.hold(160); coins.hold(160); pot.hold(260); scale.hold(500);
    bench::shot(&page, "41A-paying");
    changeFact(coins, "212.40 tPGN", QColor("#ffd700"));
    pot.fill(.6, QColor("#ffd700"));
    pot.pour(true, QColor("#ffd700"));
    height.hold(900); coins.hold(250); pot.hold(330); scale.hold(1000);
    bench::shot(&page, "41A-taking-in");
    height.changed("976", QColor("#ffd700"));
    pot.pour(true, QColor("#ffd700"));
    coins.changed("0.00 tPGN", QColor("#ffd700"));
    scale.climb();
    paints.reset();
    climbs.reset();
    bench::pass(1900);
    std::cout << "41A: " << paints.count << " paintings, " << paints.mean() << " ms each; 42A: " << climbs.count << ", " << climbs.mean() << " ms each" << std::endl;
    check(!height.moving() && !pot.moving() && !scale.moving() && bench::shot(&pot) == before, "41A: the pot does not come back to its level");
    bench::shot(&page, "42A-end");
    paints.reset();
    climbs.reset();
    bench::pass(1000);
    check(!paints.count && !climbs.count, "41A, 42A: at rest they are painted again");
    bench::Quiet::on = true;
    height.changed("976", QColor("#ffd700"));
    pot.pour(true, QColor("#ffd700"));
    scale.climb();
    check(!height.moving() && !pot.moving() && !scale.moving(), "41A, 42A without animations: something moves");
    bench::Quiet::on = false;
}

// The ranking of the miners, the list of the records, and a chart: a new block changes them, nobody asked.
void rankings()
{
    pgn::ui::ExplorerTable table("ranking", {"#", "Miner", "Golds"});
    QList<QPair<QString, int>> miners;
    for (int i = 0; i < 9; ++i) miners << qMakePair(QString("Miner %1").arg(QChar('A' + i)), 90 - 8 * i);
    const auto fill = [&] { table.setRowCount(int(miners.size())); for (int r = 0; r < miners.size(); ++r) { table.cell(r, 0, QString::number(r + 1), true); table.cell(r, 1, miners[r].first); table.cell(r, 2, QString::number(miners[r].second), true); } };
    table.setStyleSheet("QTableWidget{background:#061b22;alternate-background-color:#0a2830;color:#e8fffb;}");
    fill();
    pgn::ui::screens::RowMoves moves(&table, [&](int row) { return row < miners.size() ? miners[row].first : QString(); });
    table.resize(620, 340);
    table.show();
    bench::pass(60);
    moves.before();
    moves.after({}, Qt::yellow);
    check(!moves.moving(), "miners: the same ranking moves");
    const auto rise = [&](int from, int to) { moves.before(); auto one = miners.takeAt(from); one.second += 20; miners.insert(to, one); fill(); moves.after({one.first}, QColor("#ffd700")); };
    rise(5, 2);
    check(moves.moving() && table.item(2, 1)->text() == "Miner F", "miners: the ranking is not exact at once");
    moves.hold(200);
    bench::shot(&table, "45-miners-200");
    rise(7, 6);
    bench::Paints paints(&moves);
    bench::pass(2000);
    std::cout << "miners: " << paints.count << " paintings, " << paints.mean() << " ms each, worst " << paints.worst / 1e6 << " ms" << std::endl;
    check(!moves.moving() && !moves.isVisible(), "miners: the movement does not end");
    bench::Quiet::on = true;
    rise(4, 1);
    check(!moves.moving(), "miners: something moves without animations");
    bench::Quiet::on = false;

    using Chart = pgn::ui::ExplorerChart;
    Chart chart;
    const auto series = [](int blocks) { Chart::Series s; s.name = "Merit"; s.floorName = "Difficulty"; s.shape = Chart::Shape::Dots; s.fromZero = false; s.text = [](double v) { return QString::number(v, 'f', 1); };
        for (int i = 0; i < blocks; ++i) { Chart::Point p; p.height = i + 1; p.time = 1766500000 + i * 1200; p.value = 22.5 + (i * 7919 % 100) / 22.; p.floor = 22.4; s.points << p; } return s; };
    chart.resize(900, 300);
    chart.show();
    chart.present(series(40));
    bench::pass(60);
    check(!chart.moving(), "chart: the first picture moves");
    chart.present(series(40));
    check(!chart.moving(), "chart: the same blocks move");
    chart.present(series(41));
    check(chart.moving(), "chart: a new block does not move the time");
    chart.hold(250);
    bench::shot(&chart, "25-chart-250");
    chart.present(series(42));
    bench::Paints drawn(&chart);
    bench::pass(1600);
    std::cout << "chart: " << drawn.count << " paintings, " << drawn.mean() << " ms each" << std::endl;
    const auto end = bench::shot(&chart, "25-chart-end");
    Chart plain;
    plain.resize(chart.size());
    plain.show();
    plain.present(series(42));
    check(!chart.moving() && bench::shot(&plain) == end, "chart: the last image is not the plain one");
    drawn.reset();
    bench::pass(1000);
    check(!drawn.count, "chart: at rest it is painted again");
    auto other = series(43);
    other.name = "Coins paid";
    chart.present(other);
    check(!chart.moving(), "chart: another chart slides in");
}
}  // namespace

int main(int argc, char** argv)
{
    QApplication app(argc, argv);
    app.setStyle(new bench::Quiet);
    assembly();
    threeColumns();
    arrival();
    cards();
    rankings();
    std::cout << (bench::failed ? "FAILED" : "PASS") << " explorer motion" << std::endl;
    return bench::failed != 0;
}
