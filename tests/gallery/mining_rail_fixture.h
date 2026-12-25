#pragma once

#include "ui/mining_results_view.h"
#include "ui/mining_ticket_progress.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QVBoxLayout>

namespace gallery::fixtures {

struct MiningRail {
    pgn::ui::MiningTicketProgress* rail;
    QWidget* results;

    void present(const QJsonObject& packet) const
    {
        pgn::ui::presentMiningTicketData(results, packet);
        rail->present(packet);
    }
};

inline MiningRail miningRail(QWidget& page, QWidget* canvas, QVBoxLayout& box, const QString& root)
{
    auto* rail = new pgn::ui::MiningTicketProgress(&page);
    auto* results = pgn::ui::createMiningResultsView(root, &page);
    box.addWidget(rail);
    box.addWidget(results, 1);
    rail->bindSourceCanvas(canvas);
    rail->bindResultsView(results);
    return {rail, results};
}

inline const QString railTicket(64, 'a'), railRequest(64, 'f');

inline QJsonObject auditReference(int slot, const QString& id)
{
    return {{"request", QString(64, slot ? '2' : '1')}, {"audit_id", id}, {"slot", slot},
            {"attempt", 0}, {"commitment", QString(64, '7')}};
}

inline QJsonObject railPair(int gap, const char* merit, int at)
{
    const auto lower = QString("1606964616570799%1").arg(10001 + 2 * at);
    return {{"gap", gap}, {"merit", merit}, {"lower_prime", lower}, {"upper_prime", lower}};
}

inline QJsonArray railBest()
{
    QJsonArray best;
    for (int i = 0; i < 40; ++i)
        best.append(railPair(1290 - 6 * i, i < 3 ? "28.1" : i < 8 ? "27.2" : "25.9", 100 + i));
    return best;
}

inline QJsonObject railPacket(const QJsonArray& best, const QJsonArray& recent, int positions)
{
    const QJsonObject statistics{{"count_total", 40}, {"merit_band_counts", QJsonObject{{"26", 5}}}};
    const QJsonObject scope{{"statistics", statistics}, {"best", best}, {"recent", recent}};
    const QJsonObject cycle{{"schema", "PGN_MINING_CYCLE_VIEW_V1"}, {"request_id", railRequest}, {"ticket_number", "4127"},
        {"search_positions", "1800"}, {"active_index", 2},
        {"audits", QJsonArray{QJsonObject{{"state", "committed"}, {"positions", "500"}, {"audit_ref", auditReference(0, QString(64, '3'))}},
                              QJsonObject{{"state", "committed"}, {"positions", "500"}, {"audit_ref", auditReference(1, QString(64, '4'))}}}}};
    return {{"schema", "PGN_HORIZON_MINING_VIEW_V1"}, {"ticket_id", railTicket}, {"request_id", railRequest},
            {"title", "Ticket 4127"}, {"bits", 68}, {"minimum_gap", 954}, {"genesis", QString(64, '9')},
            {"start", "160696461657079910000"}, {"end", "160696461657079990000"}, {"target_merit", 28.3},
            {"phase", "Searching"}, {"work_role", "search"}, {"source_device", "GPU-fixture"}, {"positions_total", "1800"},
            {"positions", QString::number(positions)}, {"speed_rate", 1e12}, {"eta_rate", 10.},
            {"scopes", QJsonObject{{"ticket", scope}}}, {"audit_service", QJsonObject{{"cycle", cycle}}}};
}

inline QJsonObject railVerdicts(const char* first, const char* second)
{
    QJsonArray rows;
    for (int slot = 0; slot < 2; ++slot) {
        const QJsonObject job{{"slot", slot}, {"attempt", 0}, {"commitment", QString(64, '7')}, {"state", slot ? second : first}};
        rows.append(QJsonObject{{"request_id", QString(64, slot ? '2' : '1')}, {"jobs", QJsonArray{job}}});
    }
    return {{"audits", rows}};
}

inline QJsonObject railReport(const QString& id, int stage)
{
    QJsonObject state;
    if (stage >= 1) state.insert("reports", QJsonArray{QJsonObject{{"request_id", id}, {"block", QString(64, 'd')}, {"report_root", QString(64, 'e')}}});
    if (stage >= 2) state.insert("audits", QJsonArray{QJsonObject{{"request_id", id}, {"audited", true}, {"details_root", QString(64, '9')}}});
    return state;
}

}  // namespace gallery::fixtures
