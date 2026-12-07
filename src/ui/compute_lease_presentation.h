#pragma once
#include <QDateTime>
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
