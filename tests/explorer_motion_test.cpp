// The movements of the Block Explorer. Argument: a folder for the pictures.
#include "ui/explorer_life.h"
#include "screen_bench.h"

#include <QMouseEvent>

using namespace pgn::ui;
using bench::check;

namespace {
const QStringList Names{"Alex", "Robert", "Mart"};
void dress(BlockLifeView& v)
{
    v.name = [](const QString& script) { return Names.value(script.toInt(), "Miner " + script); };
    v.money = [](qint64 coins) { return QString::number(coins / 1e8, 'f', 3) + " tPGN"; };
    v.exact = v.money;
}
BlockLife sealed(int tickets = 6)
{
    BlockLife l;
    l.height = 977;
    l.hash = "aa";
    l.finder = "1";
    l.merit = 28.541;
    const int owners[]{0, 1, 0, 2, 1, 0};
    for (int i = 0; i < tickets; ++i) l.tickets.append({QString::number(4121 + i), QString::number(owners[i % 6]), "audits_passed", 2, {QString::number((i + 1) % 3), QString::number((i + 2) % 3)}, {}});
    const auto pay = [](const char* who, qint64 coins, int gold, int silver, int bronze, int rust) { BlockLife::Payee p; p.owner = who; p.coins = coins; p.golds = gold; p.rosettes[0] = silver; p.rosettes[1] = bronze; p.rosettes[2] = rust; return p; };
    l.payees = {pay("1", 17100000000, 1, 0, 0, 0), pay("0", 4275000000, 0, 1, 1, 2), pay("2", 2124900000, 0, 0, 1, 3)};
    l.inscribed[0] = 1; l.inscribed[1] = 1; l.inscribed[2] = 2;
    return l;
}
BlockLife built(int crowd = 0)
{
    BlockLife l;
    l.live = true;
    l.height = 978;
    const QVector<std::array<const char*, 3>> rows{{"4133", "1", "assigned"}, {"4131", "1", "assigned"}, {"4129", "0", "assigned"}, {"4127", "0", "assigned"}, {"4126", "2", "pending_audits"}, {"4125", "2", "audits_assigned"}, {"4122", "1", "audits_committed"}, {"4121", "0", "audits_passed"}, {"4120", "0", "audits_passed"}, {"4119", "1", "audits_passed"}, {"4118", "2", "audits_passed"}};
    for (const auto& r : rows) l.tickets.append({r[0], r[1], r[2], BlockLifeView::rank(r[2]) == 5 ? 2 : BlockLifeView::rank(r[2]) == 4 ? 1 : 0, BlockLifeView::rank(r[2]) == 5 ? QStringList{"1", "2"} : BlockLifeView::rank(r[2]) == 4 ? QStringList{"2"} : QStringList{}, {}});
    for (int i = 0; i < crowd; ++i) l.tickets.append({QString::number(5000 + i), QString::number(i % 3), i % 3 ? "assigned" : "audits_assigned", 0, {}, {}});
    BlockLife::Payee gold;
    gold.waiting = true;
    gold.golds = 1;
    gold.coins = 17100000000;
    l.payees = {gold};
    return l;
}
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
    check(v.observe(built()).isEmpty() && !v.moving(), "4A: the same answer moves something");
    auto next = built();
    next.tickets[3].stage = "pending_audits";                                                                       // 4127 handed in
    next.tickets[5].stage = "audits_committed"; next.tickets[5].passed = 1; next.tickets[5].auditors = QStringList{"0"};  // 4125 first audit
    next.tickets[6].stage = "audits_passed"; next.tickets[6].passed = 2; next.tickets[6].auditors = QStringList{"2", "0"};  // 4122 ready
    next.tickets.append({"4134", "1", "assigned", 0, {}, {}});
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
    auto crowd = built(500);
    for (int i = 0; i < 20; ++i) crowd.tickets[11 + 3 * i + 1].stage = "pending_audits";
    v.observe(crowd);
    v.holdNews(300);
    bench::shot(&v, "4A-500-moving");
    std::cout << "4A, 500 tickets: " << v.paintNs() / 1e6 << " ms a painting" << std::endl;
}
}  // namespace

int main(int argc, char** argv)
{
    QApplication app(argc, argv);
    app.setStyle(new bench::Quiet);
    assembly();
    threeColumns();
    std::cout << (bench::failed ? "FAILED" : "PASS") << " explorer motion" << std::endl;
    return bench::failed != 0;
}
