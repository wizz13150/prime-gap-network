// Only a node that issues tickets lists the next unissued ones: the merged work page keeps that list
// even when the first node read does not issue tickets (Robert, 8 December 2026).
#include "wallet/public_work_merge.h"

#include <QCoreApplication>
#include <iostream>
#include <stdexcept>

namespace {
QJsonObject page(const QJsonValue& unissued = {})
{
    QJsonObject state{{"bestblockhash", QString(64, 'b')}, {"height", 7}, {"active_lease_count", 0}, {"leases", QJsonArray{}}};
    if (!unissued.isNull()) state.insert("next_unissued_tickets", unissued);
    return {{"state", state}, {"reports", QJsonArray{}}, {"audits", QJsonArray{}}};
}

pgn::wallet::PublicWorkSource source(const QJsonValue& unissued = {})
{
    pgn::wallet::PublicWorkSource result;
    result.append(page(unissued));
    return result;
}

QJsonValue merged(const QList<pgn::wallet::PublicWorkSource>& sources)
{
    return pgn::wallet::PublicWorkMerge(sources).page(0, 100, {}).value("state").toObject().value("next_unissued_tickets");
}
}

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    int checks = 0;
    const auto require = [&](bool yes) { ++checks; if (!yes) throw std::runtime_error("unissued merge check " + std::to_string(checks)); };
    const QJsonArray issuer{"5", "8", "12"};
    require(merged({source(issuer)}) == QJsonValue(issuer));
    require(merged({source(), source(issuer)}) == QJsonValue(issuer));
    require(merged({source(QJsonArray{"9"}), source(issuer)}) == QJsonValue(QJsonArray{"9"}));
    require(merged({source(), source()}).isUndefined());
    std::cout << "PASS " << checks << " unissued ticket merge checks\n";
}
