#pragma once
// Tab 02: the rosettes a ticket found and is not paid yet, whoever mined it (Alex, 22 Dec 2026: every row shows its
// rosettes). This node keeps them until a Gold block carries them; they are read here from its own file, read only.
// The colour is the one the Rewards table would give: one, two or three merits below the Gold target of the report.
#include "ui/block_rewards.h"
#include "ui/reward_sqlite.h"
#include <QFileInfo>
#include <QHash>
#include <QList>
#include <QSet>
#include <optional>

namespace pgn::ui::rewards {
struct WaitingTicket {
    QString number,request,start,end;  // request: the ticket's own, in display order
    qint64 target{-1};                 // merit_target_q16 of its report, or today's while no block carries it
    std::optional<Report> report;      // once settled: a near miss must then prove its place in it
    QSet<QString> paid;                // "lower:gap" of what the chain already paid to this ticket
};
inline QString pairKey(const QString& lower,quint64 gap){return lower+":"+QString::number(gap);}
inline std::optional<Kind> rosetteColour(quint64 gap,const QString& lower,qint64 target){
    if(target<=0)return {};
    const double scaled=double(gap)*65536.0/detail::lnDecimal(lower);
    if(!(scaled<target))return {};
    if(scaled>=target-65536)return Kind::Silver;
    if(scaled>=target-2*65536)return Kind::Bronze;
    if(scaled>=target-3*65536)return Kind::Rust;
    return {};
}
// One kept entry is one claim of a coinbase, without the header and the count that stand before the first one.
inline std::optional<detail::Claim> waitingClaim(const QByteArray& entry){
    try{const auto claims=detail::rosetteClaims(science::published_gaps_detail::NearMissV2+QByteArray(1,char(1))+entry);
        if(claims.size()==1)return claims.first();}catch(const std::exception&){}
    return {};
}
// {Gold, Silver, Bronze, Rust} waiting, by ticket number; Gold stays 0, a Gold is never waiting. Nothing when the file
// cannot be read now: the caller keeps what it shows.
inline std::optional<QHash<QString,QList<int>>> waitingRosettes(const QString& file,const QString& genesis,const QVector<WaitingTicket>& tickets){
    if(!QFileInfo::exists(file))return {};
    sqlite3* raw{};
    const bool opened=sqlite3_open_v2(file.toUtf8().constData(),&raw,SQLITE_OPEN_READONLY|SQLITE_OPEN_NOMUTEX,nullptr)==SQLITE_OK;
    const auto close=[](sqlite3* db){sqlite3_close_v2(db);};const std::unique_ptr<sqlite3,decltype(close)> owner(raw,close);
    if(!opened)return {};
    sqlite3_busy_timeout(raw,200);
    const SqlBase db(raw);QHash<QString,QList<int>> out;
    // claims: judged and waiting; reserve: carried by a recent block, paid by the next Gold; early: before the audits.
    SqlQuery claims(db),reserve(db),early(db);
    const QString byTicket(" WHERE genesis=? AND substr(entry,1,32)=?");
    if(!claims.prepare("SELECT entry FROM compact_gold_rosette_claims"+byTicket)||!reserve.prepare("SELECT entry FROM compact_gold_rosette_reserve"+byTicket))return {};
    // That last table has no index by ticket: it is read once for all the rows, not once for each.
    QHash<QString,QVector<QByteArray>> handedOver;QSet<QString> asked;for(const auto& ticket:tickets)asked.insert(ticket.request);
    if(early.prepare("SELECT request,entry FROM compact_gold_rosette_early WHERE genesis=?")){
        early.bindValue(0,genesis);if(!early.exec())return {};
        while(early.next())if(const auto request=early.value(0).toString();asked.contains(request))handedOver[request].append(early.value(1).toByteArray());
        early.finish();}
    using boost::multiprecision::cpp_int;
    for(const auto& ticket:tickets){
        auto wire=QByteArray::fromHex(ticket.request.toLatin1());if(wire.size()!=32||ticket.start.isEmpty()||ticket.end.isEmpty())continue;
        std::reverse(wire.begin(),wire.end());
        QList<int> counts{0,0,0,0};QSet<QString> seen=ticket.paid;const cpp_int start(ticket.start.toStdString()),end(ticket.end.toStdString());
        const auto count=[&](const QByteArray& entry){
            const auto claim=waitingClaim(entry);if(!claim)return;
            const auto key=pairKey(claim->lower,claim->gap);if(seen.contains(key))return;
            const cpp_int lower(claim->lower.toStdString());if(lower<start||lower>=end)return;
            if(ticket.report&&!detail::inReport(*claim,*ticket.report))return;
            const auto colour=rosetteColour(claim->gap,claim->lower,ticket.target);if(!colour)return;
            seen.insert(key);++counts[*colour==Kind::Silver?1:*colour==Kind::Bronze?2:3];};
        for(auto* query:{&claims,&reserve}){
            query->bindValue(0,genesis);query->bindValue(1,wire);if(!query->exec())return {};
            while(query->next())count(query->value(0).toByteArray());
            query->finish();
        }
        for(const auto& entry:handedOver.value(ticket.request))count(entry);
        if(counts!=QList<int>{0,0,0,0})out.insert(ticket.number,counts);
    }
    return out;
}
}
