// The Mining band names this person's miners on the network today (GA, 9 Dec 2026).
#include "ui/mining_own_miners.h"

#include <iostream>

namespace {
int failed = 0;
void check(bool ok, const QString& what)
{
    if (!ok) { ++failed; std::cout << "FAIL " << what.toStdString() << std::endl; }
}
pgn::social::Miner miner(const QString& name, const char* golds, const char* tickets, const QDateTime& last)
{
    pgn::social::Miner m;
    m.name = name;
    if (golds) m.acceptedGold.value = QString::fromLatin1(golds);
    if (tickets) m.ticketsValidated.value = QString::fromLatin1(tickets);
    if (last.isValid()) m.lastActivity.value = last;
    return m;
}
}

int main()
{
    using namespace pgn::ui;
    const auto now = QDateTime::fromString("2026-12-09T08:30:00Z", Qt::ISODate);
    const auto none = ownMinersText({}, now);
    check(none.contains("No validated ticket of yours") && none.contains("Link your computers"), "No own miner says how to link one: " + none);

    const auto wizz = ownMinersText({miner(QString::fromUtf8("Wizz · 0014ee5f…9a7198"), "12", "40", now.addSecs(-240))}, now);
    check(wizz == "Your miner on the network today: Wizz · 12 Golds, 40 tickets validated, active 4 min ago", wizz);

    const auto one = ownMinersText({miner("", "1", nullptr, {})}, now);
    check(one == "Your miner on the network today: Unnamed miner · 1 Gold", one);

    const auto twins = ownMinersText({miner(QString::fromUtf8("Wizz · 0014ee5f…9a7198"), "12", "40", {}), miner(QString::fromUtf8("Wizz · 0014aaaa…bbbbbb"), "3", "9", {})}, now);
    check(twins.contains(QString::fromUtf8("Wizz · 0014ee5f…9a7198 · 12 Golds")) && twins.contains(QString::fromUtf8("Wizz · 0014aaaa…bbbbbb · 3 Golds")), "Two of his miners of one name keep their key: " + twins);
    check(ownMinerActivity(now.addSecs(30), now) == "active just now", "A clock a little ahead reads 'just now'");
    check(ownMinerActivity(now.addSecs(-7200), now) == "active 2 h ago", "Hours");
    check(ownMinerActivity(now.addSecs(-3 * 86400), now) == "active 3 d ago", "Days");

    QVector<pgn::social::Miner> six;
    for (int i = 0; i < 6; ++i) six.append(miner(QString("M%1").arg(i), nullptr, nullptr, {}));
    const auto many = ownMinersText(six, now);
    check(many.contains("M3") && !many.contains("M4") && many.endsWith("2 more"), "At most four names, then a count: " + many);

    std::cout << (failed ? "FAILED mining own miners" : "PASS mining own miners") << std::endl;
    return failed ? 1 : 0;
}
