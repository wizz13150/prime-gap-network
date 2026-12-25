#pragma once

#include "ui/network_work_view.h"
#include <QPushButton>
#include <QTimer>

namespace gallery::work_fixture {
using pgn::ui::NetworkWorkView;

enum Step { Searching, Reported, Checking, OneDone, Passed };
struct Ticket { int number; Step step; };
struct Node {
    QList<Ticket> tickets;  // newest first
    int confirmed{40};
    QString tip = QString(64, 'b');
    QHash<QString, QList<int>> waiting;
    QHash<QString, QList<int>> paid;
    QJsonObject page() const
    {
        QJsonArray leases, reports, audits;
        for (int i = 0; i < tickets.size(); ++i) {
            const auto& one = tickets[i];
            const auto id = QString::number(one.number, 16).rightJustified(64, '0');
            const auto start = QString("1500%1000000000000000").arg(one.number, 2, 10, QChar('0'));
            QJsonObject lease{{"request", id}, {"ticket_number", QString::number(one.number)}, {"start", start}, {"end", start.left(6) + "2" + start.mid(7)},
                              {"state", one.step == Searching ? "assigned" : "reported"}, {"issued", one.number}, {"issued_time", 1796500000 + 60 * order(one.number)},
                              {"miner_script", "0014" + QString(40, '7')}, {"started", true}, {"start_status", "begun"}};
            if (one.step != Searching) {
                lease.insert("report_root", QString(64, 'c'));
                reports.append(QJsonObject{{"request_id", id}, {"report_root", QString(64, 'c')}, {"block", QString(64, 'd')}, {"height", 120}});
                const auto job = [](int slot, const char* state) { return QJsonObject{{"slot", slot}, {"attempt", 0}, {"state", state}}; };
                const QJsonArray jobs = one.step == Reported ? QJsonArray{} : one.step == Checking ? QJsonArray{job(0, "assigned"), job(1, "assigned")}
                    : one.step == OneDone ? QJsonArray{job(0, "committed"), job(1, "assigned")} : QJsonArray{job(0, "passed"), job(1, "passed")};
                audits.append(QJsonObject{{"request_id", id}, {"jobs", jobs}, {"audited", one.step == Passed}});
                if (one.step == Passed) { lease.insert("audited", true); lease.insert("settlement_height", 121); }
            }
            leases.append(lease);
        }
        const QString genesis(64, 'a'), best = tip;
        const auto end = [this](int more) { return "150" + QString::number(confirmed + more).rightJustified(4, '0') + "00000000000000"; };
        return {{"leases", leases}, {"reports", reports}, {"audits", audits}, {"genesis", genesis}, {"bestblockhash", best}, {"height", 150}, {"active_lease_count", tickets.size()},
                {"scientific_coverage", QJsonObject{{"genesis", genesis}, {"bestblockhash", best}, {"height", 150}, {"origin", "150000000000000000000"}, {"range_width", "100000000000000"},
                    {"contiguous_end", end(0)}, {"first_missing_index", QString::number(confirmed)}, {"first_missing_end", end(1)},
                    {"validated_ranges", confirmed + 6}, {"last_validated_end", end(9)}}}};
    }
    // Tickets are drawn at random: their hour does not follow their number.
    static int order(int number) { return number < 50 ? number : number == 61 ? 70 : number == 58 ? 80 : 90; }
};
inline Node startingWorkPage()
{
    Node node;
    for (const auto step : {Searching, Searching, Reported, Checking, Checking, OneDone, Passed, Passed}) node.tickets.append({47 - int(node.tickets.size()), step});
    for (int n = 39; n > 5; --n) node.tickets.append({n, Passed});
    node.waiting = {{"44", {1, 0, 2, 0}}, {"43", {0, 1, 0, 3}}};
    return node;
}

template<class NodePtr>
auto pageReader(NodePtr node)
{
    return [node](int, NetworkWorkView::Result done) { done(node->page(), {}); };
}

inline void noDetail(const QString&, NetworkWorkView::Result done)
{
    done({}, "none");
}

template<class NodePtr>
void bindRewards(NetworkWorkView& view, NodePtr node)
{
    view.readTicketRewards = [node](const QString& number) {
        NetworkWorkView::TicketRewards out;
        out.counts = node->paid.value(number, {0, 0, 0, 0});
        return out;
    };
    view.readWaitingRosettes = [&view, node](const QJsonArray&, std::function<void(QHash<QString, QList<int>>)> done) {
        QTimer::singleShot(0, &view, [node, done] { done(node->waiting); });
    };
}

inline void refreshWorkPage(NetworkWorkView& view)
{
    for (auto* button : view.findChildren<QPushButton*>()) if (button->text() == "Refresh") button->click();
}

inline void advanceWorkStages(Node& node)
{
    node.tickets[0].step = Reported;
    node.tickets[2].step = Checking;
    node.tickets[5].step = Passed;
}

}  // namespace gallery::work_fixture
