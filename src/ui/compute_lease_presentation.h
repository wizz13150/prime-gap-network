#pragma once
#include <QDateTime>
#include <QHash>
#include <QJsonObject>
#include <QMutex>
#include <QPair>
#include <QTimeZone>
#include "wallet/ticket_lease.h"
namespace pgn::ui {
// The zone of this computer, opened once, and again only when the clock's offset changes. Each opening, and each date
// placed in it, goes through the zone library: a page of 100 tickets opened it 200 times at every drawing and held the
// window (Alex, 22 Dec 2026).
inline QTimeZone leaseLocalZone(){
    static QMutex guard;static QTimeZone zone;static int offset=0;static bool known=false;
    const int now=QDateTime::currentDateTime().offsetFromUtc();
    const QMutexLocker lock(&guard);
    if(!known||now!=offset||!zone.isValid()){zone=QTimeZone::systemTimeZone();offset=now;known=true;}
    return zone;
}
// "yyyy-MM-dd HH:mm" of a moment in a zone, or with its seconds. Written once for each moment, then kept.
inline QString leaseDateText(qint64 seconds,const QTimeZone& zone,bool withSeconds=false){
    static QMutex guard;static QHash<QPair<QByteArray,qint64>,QPair<QString,QString>> kept;
    const auto key=qMakePair(zone.id(),seconds);
    {const QMutexLocker lock(&guard);const auto found=kept.constFind(key);if(found!=kept.cend())return withSeconds?found->second:found->first;}
    const auto date=QDateTime::fromSecsSinceEpoch(seconds,zone);
    const auto texts=qMakePair(date.toString("yyyy-MM-dd HH:mm"),date.toString("yyyy-MM-dd HH:mm:ss"));
    const QMutexLocker lock(&guard);if(kept.size()>=8192)kept.clear();kept.insert(key,texts);
    return withSeconds?texts.second:texts.first;
}
inline QString computeLeaseDeadlineText(const QJsonObject& lease,const QTimeZone& zone=leaseLocalZone()){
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
// E, the ticket's single end (Alex, 10 Dec 2026: "issued + 1 h, it cannot show anything else"; two hours since 23 Dec):
// the issuer's signed end when known, else the issue time plus reservedSeconds. 0 when neither is known: the column then shows "Settled"
// for a ticket the chain settled (as before Beta 90, Alex 11 Dec 2026: "la mention settled a disparu"), else "—",
// never another deadline.
inline qint64 ticketHour(const QJsonObject& lease){
    if(lease.value("compute_deadline_source")=="issuer_hour"&&lease.value("deadline_clock")=="issuer_time")
        if(const auto hour=lease.value("deadline_time").toInteger();hour>0)return hour;
    if(const auto issued=lease.value("issued_time").toInteger();issued>0)return issued+pgn::wallet::reservedSeconds(issued);
    return 0;
}
inline QString ticketExpiryText(const QJsonObject& lease,const QTimeZone& zone=leaseLocalZone(),bool=false){
    if(lease.contains("settlement_height"))return QStringLiteral("Settled");
    const auto hour=ticketHour(lease);
    if(hour>0)return leaseDateText(hour,zone);
    return QStringLiteral("—");
}
// The details show the same hour as the Expires column.
inline QString ticketDeadlineDetailText(const QJsonObject& lease,const QTimeZone& zone=leaseLocalZone()){
    return ticketExpiryText(lease,zone);
}
inline QString computeLeaseIssuedText(const QJsonObject& lease,const QTimeZone& zone=leaseLocalZone()){
    const auto timestamp=lease.value("issued_time").toInteger();
    if(timestamp>0)return leaseDateText(timestamp,zone);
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
                                                         const QTimeZone& zone=leaseLocalZone(),
                                                         const QHash<qint64,qint64>& blockTimes={}){
    if(const auto timestamp=lease.value("issued_time").toInteger();timestamp>0){
        return {QStringLiteral("Issued (local)"),leaseDateText(timestamp,zone),
                "Issued "+leaseDateText(timestamp,zone,true)+" on its issuer's clock"};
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
        // Never the time of a block in this column: it is not the issue time (Alex, 16 Dec 2026). The details say it.
        return {QStringLiteral("Issued by (block time, local)"),QStringLiteral("—"),
                QStringLiteral("Issued by %1 at the latest: the time of ledger record %2, where %3.\n"
                               "Its signed issue time has not reached this node yet.")
                    .arg(leaseDateText(blockTimes.value(bound),zone,true)).arg(bound).arg(where)};
    }
    if(bound>0)
        return {QStringLiteral("Issued by ledger record"),QStringLiteral("—"),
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
