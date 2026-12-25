#pragma once

#include "ui/mining_session_summary.h"
#include "ui/record_title.h"

#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonObject>

namespace gallery::fixtures {

struct Pair { int gap; const char* merit; int at; };

inline QList<Pair> tableBest()
{
    QList<Pair> best;
    for (int i = 0; i < 60; ++i)
        best.append({1500 - 6 * i, i < 2 ? "29.8" : i < 6 ? "28.4" : i < 12 ? "27.2" : i < 20 ? "26.3" : "25.1", 100 + i});
    return best;
}

inline QJsonObject tablePacket(const QList<Pair>& best, const QList<Pair>& recent, const QString& ticket,
                               const QString& role = "mining", int more = 0)
{
    const auto list = [](const QList<Pair>& pairs) {
        QJsonArray out;
        for (const auto& one : pairs) {
            const auto lower = QString("1606964616570799%1").arg(10001 + 2 * one.at);
            out.append(QJsonObject{{"gap", one.gap}, {"lower_prime", lower}, {"upper_prime", lower}, {"merit", one.merit}});
        }
        return out;
    };
    const QJsonObject bands{{"26", 12 + more}, {"27", 5}, {"28", 3 + more}, {"29", 1}, {"30", 1}};
    const QJsonObject statistics{{"count_total", 200 + more}, {"statistics_target", 29.0}, {"mixed_targets", false}, {"at_or_above_target", 2},
                                 {"threshold_counts", QJsonObject{{"954", 200 + more}}}, {"merit_band_counts", bands}};
    return {{"schema", "PGN_HORIZON_MINING_VIEW_V1"}, {"genesis", QString(64, 'a')}, {"ticket_id", ticket}, {"request_id", QString(64, 'c')}, {"work_role", role},
            {"title", "fixture"}, {"start", "160696461657079910000"}, {"end", "160696461657079990000"}, {"bits", 68}, {"minimum_gap", 954}, {"target_merit", 29.0},
            {"scopes", QJsonObject{{"ticket", QJsonObject{{"statistics", statistics}, {"best", list(best)}, {"recent", list(recent)}}}}}};
}

inline QJsonObject summaryScope(int ranges, int gold, int silver, int gap)
{
    const QJsonObject medals{{"gold", gold}, {"silver", silver}, {"bronze", 40}, {"rust", 72}};
    return {{"statistics", QJsonObject{{"rosette_counts", medals}}}, {"ticket_count", QString::number(ranges + 1)},
            {"completed_tickets", QString::number(ranges)}, {"positions", "120000000000"}, {"tests", "3500000"},
            {"active_time_ns", "4000000000000"}, {"best", QJsonArray{QJsonObject{{"gap", gap}}}}};
}

inline pgn::ui::RecordTitle* recordTitle(QWidget& section)
{
    auto* row = new QHBoxLayout(&section);
    auto* title = new pgn::ui::RecordTitle(&section);
    title->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    title->setArrowType(Qt::RightArrow);
    row->addWidget(title);
    row->addStretch(1);
    return title;
}

inline const QString oneRecord = "1 RECORD · gap 1322, merit 28.455";
inline const QString twoRecords = "2 RECORDS · 1322, 1410";

}  // namespace gallery::fixtures
