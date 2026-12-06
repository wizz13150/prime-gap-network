#pragma once
#include <QJsonArray>
#include <QJsonObject>
#include <QString>
#include <optional>

namespace pgn::ui {
struct AuditBacklogCounts { qint64 reports; qint64 pendingSlots; };
inline std::optional<AuditBacklogCounts> auditBacklogCounts(const QJsonObject& backlog){
    const auto integer=[](const QJsonValue& value){
        const auto n=value.toInteger(-1);
        return value.isDouble()&&n>=0&&n<=9007199254740991LL;
    };
    const auto checked=backlog.value("checked"),unsettled=backlog.value("unsettled");
    const auto pending=backlog.value("pending_audits");
    if(backlog.value("scope")!="gateway_signed_reports"||backlog.value("complete")!=true
       ||!integer(checked)||!integer(unsettled)||!integer(pending)
       ||unsettled.toInteger()>checked.toInteger()||pending.toInteger()!=2*unsettled.toInteger())
        return {};
    return AuditBacklogCounts{unsettled.toInteger(),pending.toInteger()};
}
inline QJsonArray auditAnimationRows(const QJsonObject& view){
    auto rows=view.value("audits").toArray();
    for(const auto& row:view.value("live_audits").toObject().value("rows").toArray())rows.append(row);
    return rows;
}
inline qint64 auditAnimationLiveJobs(const QJsonObject& view){
    qint64 count=0;
    for(const auto& row:view.value("live_audits").toObject().value("rows").toArray())
        for(const auto& slot:row.toObject().value("jobs").toArray()){
            const auto job=slot.toObject();
            const auto state=job.value("state");
            count+=state=="committed"||(state=="assigned"&&!job.value("expired").toBool());
        }
    return count;
}
inline QString auditActivityHeadline(const QJsonObject& view){
    if(view.contains("live_audits")||view.contains("gateway_audit_backlog")){
        const auto counts=auditBacklogCounts(view.value("gateway_audit_backlog").toObject());
        // The backlog covers every reachable node; the live rows are the sample of one node.
        const auto occupied=view.value("gateway_audit_backlog").toObject().value("occupied_audits").toInteger(-1);
        const auto assigned=counts&&occupied>=0?occupied:view.contains("live_audits")?auditAnimationLiveJobs(view):-1;
        return QString("Audit slots pending · %1 · %2 reports awaiting audits%3%4")
            .arg(counts?QString::number(counts->pendingSlots):QString("—"),
                 counts?QString::number(counts->reports):QString("—"))
            .arg(assigned>=0?QString(" · %1 assigned or committed").arg(assigned):QString{})
            .arg(view.value("live_audits").toObject().value("truncated").toBool()?" · bounded visual sample":"");
    }
    const auto totals=view.value("totals").toObject();
    return QString("%1 assigned/committed audit slots · %2 reports%3")
        .arg(totals.value("active_jobs").toInteger()).arg(totals.value("active_reports").toInteger())
        .arg(view.value("truncated").toBool()?" · bounded visual sample":"");
}
inline QString auditActivityExplanation(const QJsonObject& view){
    if(view.contains("live_audits")||view.contains("gateway_audit_backlog"))
        return "Pending includes both slots for each seeded report still awaiting its complete audit receipt. "
               "Assigned or committed slots are shown separately for the displayed sample. "
               "Verified off-chain audit results appear as passed. A Gold block confirms the ticket on-chain.";
    return "Network-wide confirmed audit slots: assigned and not expired, or answer committed. "
        "Pending slots additionally include slots awaiting an auditor or the next-block seed. "
        "Each report requires two slots. Assignment does not prove that computation is running. "
        "The ticket table counts tickets; the atlas groups their stages. Technical ledger record: "+
        QString::number(view.value("state").toObject().value("height").toInteger())+". Snapshot: "+
        view.value("state").toObject().value("bestblockhash").toString();
}
}
