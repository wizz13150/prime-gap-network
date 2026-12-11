#pragma once
#include <QDateTime>
#include <QHash>
#include <QJsonObject>
#include <QTimeZone>
namespace pgn::ui {
inline QString computeLeaseDeadlineText(const QJsonObject& lease,const QTimeZone& zone=QTimeZone::systemTimeZone()){
    const auto clockValue=lease.value("deadline_clock");
    if(lease.contains("deadline_clock")&&!clockValue.isString())return "Unavailable";
    const auto clock=lease.contains("deadline_clock")?clockValue.toString():QString("ledger_height");
    if(clock=="ledger_height"){
        const auto value=lease.value("deadline");const auto height=value.toInteger(-1);
        return value.isDouble()&&height>0?QString("Ledger record %1").arg(height):QString("Unavailable");
    }
    if(clock=="median_chain_time"||clock=="issuer_time"){
        const auto value=lease.value("deadline_time");const auto seconds=value.toInteger(-1);
        if(!value.isDouble()||seconds<=0)return "Unavailable";
        const auto date=QDateTime::fromSecsSinceEpoch(seconds,zone);
        return date.isValid()?date.toString("yyyy-MM-dd HH:mm"):QString("Unavailable");
    }
    return "Unavailable";
}
// A ticket has one deadline E, one hour after its issue on its issuer's clock
// (compute_deadline_source "issuer_hour"), with or without a report: a report never moves it.
// The signed 24-hour lease stays unchanged. At E, a report whose two audits passed no longer
// expires: it only waits for the next Gold block to settle it. A ticket already in a block keeps
// auditing its other Golds after E: it shows "In a block" instead of a time. Only its miner can file the final
// receipt; a day after E without it, the issuer closes the ticket ("Closed"): its block stays in the chain.
// The seconds of a reported ticket's deadline. E, when the issuer gave it, wins over any other value:
// a node that did not issue the ticket may still hold a deadline counted from the report's arrival.
inline qint64 reportedTicketDeadline(const QJsonObject& lease){
    if(lease.value("compute_deadline_source")=="issuer_hour"&&lease.value("deadline_clock")=="issuer_time")
        if(const auto hour=lease.value("deadline_time").toInteger();hour>0)return hour;
    auto seconds=lease.value("audit_deadline_time").toInteger();
    if(seconds<=0)seconds=lease.value("report_deadline_time").toInteger();
    return seconds;
}
inline QString ticketExpiryText(const QJsonObject& lease,const QTimeZone& zone=QTimeZone::systemTimeZone(),bool audited=false){
    if(!lease.contains("report_root"))return computeLeaseDeadlineText(lease,zone);
    if(lease.contains("settlement_height"))return "Settled";
    if(audited)return "Waiting for block";
    if(lease.value("ticket_closed").toBool())return "Closed";
    if(lease.value("ticket_in_block").toBool())return "In a block";
    const auto seconds=reportedTicketDeadline(lease);
    if(seconds<=0)return "Unavailable";
    return QDateTime::fromSecsSinceEpoch(seconds,zone).toString("yyyy-MM-dd HH:mm");
}
// The details show the same deadline as the Expires column: E, or "In a block" once E is past for a
// ticket that already gave a block and keeps auditing its other Golds.
inline QString ticketDeadlineDetailText(const QJsonObject& lease,const QTimeZone& zone=QTimeZone::systemTimeZone()){
    if(lease.contains("settlement_height"))return computeLeaseDeadlineText(lease,zone);
    if(lease.value("ticket_closed").toBool())return "Closed";
    if(lease.value("ticket_in_block").toBool())return "In a block";
    return computeLeaseDeadlineText(lease,zone);
}
inline QString computeLeaseIssuedText(const QJsonObject& lease,const QTimeZone& zone=QTimeZone::systemTimeZone()){
    const auto timestamp=lease.value("issued_time").toInteger();
    if(timestamp>0)return QDateTime::fromSecsSinceEpoch(timestamp,zone).toString("yyyy-MM-dd HH:mm");
    return lease.contains("issued")?QString::number(lease.value("issued").toInteger()):QStringLiteral("—");
}
// The Issued cell of a ticket and its line in the details. The issuer's clock time when the page has it.
// Only the issuer keeps that time: when no issuer gave it, a confirmed ticket shows the ledger record by
// which it was issued at the latest (where its report was committed, else where it settled), never an
// invented time.
struct TicketIssuedPresentation { QString heading, text, tooltip; };
// The ledger record that bounds a ticket's issue when no issuer gave its time: where its report was
// committed, else where it settled. -1 when neither is known.
inline qint64 ticketIssuedBoundRecord(const QJsonObject& lease,const QJsonObject& report={}){
    if(lease.value("issued_time").toInteger()>0||lease.value("issued").isDouble())return -1;
    const auto record=[](const QJsonObject& row,const char* name){
        const auto value=row.value(QLatin1String(name));
        return value.isDouble()?value.toInteger(-1):qint64(-1);
    };
    const auto committed=record(report,"commitment_height");
    if(committed>0)return committed;
    const auto settled=record(lease,"settlement_height");
    return settled>0?settled:-1;
}
// blockTimes: header times (UTC seconds) of ledger records already read from the verified chain.
inline TicketIssuedPresentation ticketIssuedPresentation(const QJsonObject& lease,const QJsonObject& report={},
                                                         const QTimeZone& zone=QTimeZone::systemTimeZone(),
                                                         const QHash<qint64,qint64>& blockTimes={}){
    if(const auto timestamp=lease.value("issued_time").toInteger();timestamp>0){
        const auto date=QDateTime::fromSecsSinceEpoch(timestamp,zone);
        return {QStringLiteral("Issued (local)"),date.toString("yyyy-MM-dd HH:mm"),
                "Issued "+date.toString("yyyy-MM-dd HH:mm:ss")+" on its issuer's clock"};
    }
    const auto record=[](const QJsonObject& row,const char* name){
        const auto value=row.value(QLatin1String(name));
        return value.isDouble()?value.toInteger(-1):qint64(-1);
    };
    if(const auto height=record(lease,"issued");height>=0)
        return {QStringLiteral("Issued at ledger record"),QStringLiteral("Ledger record %1").arg(height),
                QStringLiteral("Issued at ledger record %1").arg(height)};
    qint64 bound=record(report,"commitment_height");
    auto where=QStringLiteral("its report was committed");
    if(bound<=0){bound=record(lease,"settlement_height");where=QStringLiteral("it settled");}
    if(bound>0&&blockTimes.value(bound,-1)>0){
        const auto date=QDateTime::fromSecsSinceEpoch(blockTimes.value(bound),zone);
        return {QStringLiteral("Issued by (block time, local)"),date.toString("yyyy-MM-dd HH:mm"),
                QStringLiteral("Issued by %1 at the latest: the time of ledger record %2, where %3.\n"
                               "Only an issuer keeps the exact issue time, and no issuer gave it on this chain.")
                    .arg(date.toString("yyyy-MM-dd HH:mm:ss")).arg(bound).arg(where)};
    }
    if(bound>0)
        return {QStringLiteral("Issued by ledger record"),QStringLiteral("By record %1").arg(bound),
                QStringLiteral("Its issue time is not on this page: only its issuer keeps it, and no issuer gave it.\n"
                               "It was issued by ledger record %1 at the latest, where %2.").arg(bound).arg(where)};
    return {QStringLiteral("Issued"),QStringLiteral("Unavailable"),
            QStringLiteral("No issue time or ledger record is known for this ticket on this page")};
}
inline QString computeLeaseDeadlineHeading(const QJsonObject& lease){
    if(lease.value("deadline_clock")=="issuer_time"&&lease.value("compute_deadline_source")=="issuer_hour")
        return "Ticket expires at (local)";
    if(lease.contains("report_root"))return "Original compute lease (historical)";
    if(lease.value("deadline_clock")=="median_chain_time")return "Compute lease ends at chain time (local)";
    if(lease.value("deadline_clock")=="issuer_time")return "Compute lease ends at (local)";
    if(!lease.contains("deadline_clock")||lease.value("deadline_clock")=="ledger_height")return "Compute lease ends at ledger record";
    return "Compute lease deadline";
}
}
