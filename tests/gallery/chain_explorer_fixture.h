#pragma once

#include "ui/explorer_life.h"
#include "ui/explorer_widgets.h"
#include <QVBoxLayout>

namespace gallery::explorer_fixture {
using pgn::ui::BlockLife;
using pgn::ui::BlockLifeView;
using pgn::ui::ExplorerLine;
using pgn::ui::ExplorerNextBlock;
using pgn::ui::ExplorerTable;

inline constexpr auto FactValueStyle = "font:600 20px 'Cascadia Mono','Consolas',monospace;color:#e8fffb;";

inline const QStringList Names{"Alex", "Robert", "Mart"};
inline void dress(BlockLifeView& v)
{
    v.name = [](const QString& script) { return Names.value(script.toInt(), "Miner " + script); };
    v.money = [](qint64 coins) { return QString::number(coins / 1e8, 'f', 3) + " tPGN"; };
    v.exact = v.money;
}
inline BlockLife sealed(int tickets = 6)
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
inline BlockLife built(int crowd = 0)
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
inline BlockLife liveChanges()
{
    auto next = built();
    next.tickets[3].stage = "pending_audits";                                                                       // 4127 handed in
    next.tickets[5].stage = "audits_committed"; next.tickets[5].passed = 1; next.tickets[5].auditors = QStringList{"0"};  // 4125 first audit
    next.tickets[6].stage = "audits_passed"; next.tickets[6].passed = 2; next.tickets[6].auditors = QStringList{"2", "0"};  // 4122 ready
    next.tickets.append({"4134", "1", "assigned", 0, {}, {}});
    return next;
}

inline void changeFact(ExplorerLine& line, const QString& value, const QColor& color)
{
    const auto previous = line.text();
    line.setText(value);
    line.changed(previous, color);
}

struct ArrivalFixture {
    ExplorerNextBlock* next = new ExplorerNextBlock;
    ExplorerTable* list = new ExplorerTable("list", {"Block", "Found by", "Merit"}, 34);

    explicit ArrivalFixture(QWidget& page)
    {
        auto* column = new QVBoxLayout(&page);
        column->addWidget(next);
        column->addWidget(list, 1);
    }

    void fill(int top) const
    {
        list->setRowCount(20);
        for (int i = 0; i < 20; ++i) {
            list->cell(i, 0, QString::number(top - i));
            list->cell(i, 1, Names[(top - i) % 3]);
            list->cell(i, 2, QString::number(28 + ((top - i) * 37 % 100) / 50., 'f', 2));
        }
    }

    void come(int top, int rows) const
    {
        list->beforeArrival();
        fill(top);
        list->arrive(rows);
        next->present(QString("Block %1").arg(top + 1), "5 searching");
    }
};

}  // namespace gallery::explorer_fixture
