#include "ui/compute_lease_presentation.h"
#include <QCoreApplication>
#include <QJsonArray>
#include <iostream>
#include <stdexcept>
int main(int argc,char** argv){
    QCoreApplication app(argc,argv);using namespace pgn::ui;int checks=0;
    const auto require=[&](bool yes){++checks;if(!yes)throw std::runtime_error("lease display check "+std::to_string(checks));};
    require(computeLeaseDeadlineText({{"deadline",432}})=="Ledger record 432");
    const QJsonObject timed{{"deadline_clock","median_chain_time"},{"deadline_time",1793520000}};
    require(computeLeaseDeadlineText(timed,QTimeZone(3600))=="2026-11-01 09:00");
    require(computeLeaseDeadlineText(timed,QTimeZone(-18000))=="2026-11-01 03:00");
    require(computeLeaseDeadlineHeading(timed).contains("local"));
    auto historical=timed;historical.insert("report_root","retained");require(computeLeaseDeadlineHeading(historical)=="Original compute lease (historical)");
    require(computeLeaseDeadlineText({{"deadline_clock","median_chain_time"},{"deadline",432}})=="Unavailable");
    require(computeLeaseDeadlineText({{"deadline_clock","unknown"},{"deadline",432}})=="Unavailable");
    require(computeLeaseDeadlineHeading({{"deadline_clock","unknown"}})=="Compute lease deadline");
    require(computeLeaseDeadlineText({{"deadline_clock",QJsonValue{}},{"deadline",432}})=="Unavailable");
    // One deadline E per ticket, one hour after its issue on the issuer's clock, with or without a report.
    const QJsonObject hour{{"deadline_clock","issuer_time"},{"compute_deadline_source","issuer_hour"},
                           {"issued_time",1793520000-3600},{"deadline_time",1793520000}};
    require(computeLeaseDeadlineHeading(hour)=="Ticket expires at (local)");
    require(computeLeaseDeadlineText(hour,QTimeZone(3600))=="2026-11-01 09:00");
    require(computeLeaseDeadlineHeading({{"deadline_clock","issuer_time"},{"compute_deadline_source","chain_signed"}})=="Compute lease ends at (local)");
    // The report arrives: the column and the details show the same E.
    auto reportedHour=hour;reportedHour.insert("report_root","retained");reportedHour.insert("audit_deadline_time",1793520000);
    require(computeLeaseDeadlineHeading(reportedHour)=="Ticket expires at (local)");
    // Alex, 10 Dec 2026: Expires shows E = issue + 1 h and nothing else, whatever the state.
    require(ticketExpiryText(timed,QTimeZone(3600))=="—");  // no issue time: no invented time
    // Alex, 11 Dec 2026: with no issue time, a settled ticket says "Settled" again (as before Beta 90), never a time.
    require(ticketExpiryText({{"settlement_height",90}},QTimeZone(3600))=="Settled");
    require(ticketExpiryText(hour,QTimeZone(3600))=="2026-11-01 09:00");
    require(ticketExpiryText(reportedHour,QTimeZone(3600))=="2026-11-01 09:00");
    require(ticketExpiryText(reportedHour,QTimeZone(3600),true)=="2026-11-01 09:00");
    auto states=reportedHour;states.insert("ticket_in_block",true);states.insert("ticket_closed",true);states.insert("settlement_height",90);
    require(ticketExpiryText(states,QTimeZone(3600))=="Settled");
    require(ticketDeadlineDetailText(states,QTimeZone(3600))==ticketExpiryText(states,QTimeZone(3600)));
    require(ticketHour(reportedHour)==1793520000);
    // Without the issuer hour, the issue time plus one hour; a relay deadline never shows.
    const QJsonObject issuedOnly{{"issued_time",1793520000-3600},{"report_root","retained"},{"audit_deadline_time",1793520000+540}};
    require(ticketExpiryText(issuedOnly,QTimeZone(3600))=="2026-11-01 09:00");
    require(ticketExpiryText({{"report_root","retained"},{"audit_deadline_time",1793520000}},QTimeZone(3600))=="—");
    // Two hours for a ticket issued at the change or later, one hour before it (Alex, 23 Dec 2026).
    using pgn::wallet::reservedSeconds;
    require(reservedSeconds(1793520000,1793520000)==7200&&reservedSeconds(1793519999,1793520000)==3600&&reservedSeconds(1793520000,0)==3600);
    for(const auto& invalid:QJsonArray{QJsonValue{},QJsonValue(true),QJsonValue("432"),QJsonValue(-1),QJsonValue(0),QJsonValue(1.5)})require(computeLeaseDeadlineText({{"deadline",invalid}})=="Unavailable");
    // The Issued cell (Robert, 8 December 2026): the issuer's time, else a real ledger record, never invented.
    const QJsonObject issuedAt{{"issued_time",1793520000},{"settlement_height",90}};
    const auto clock=ticketIssuedPresentation(issuedAt,{{"commitment_height",80}},QTimeZone(3600));
    require(clock.text=="2026-11-01 09:00"&&clock.heading=="Issued (local)"&&clock.tooltip.contains("09:00:00"));
    require(ticketIssuedPresentation({{"issued",12}}).text=="Ledger record 12");
    const QJsonObject settled{{"state","audits_passed"},{"settlement_height",90}};
    const auto committed=ticketIssuedPresentation(settled,{{"commitment_height",80},{"height",90}});
    require(committed.text=="—"&&committed.heading=="Issued by ledger record"&&committed.tooltip.contains("committed"));
    const auto onlySettled=ticketIssuedPresentation(settled,{{"height",90}});
    require(onlySettled.text=="—"&&onlySettled.tooltip.contains("settled"));
    // Alex, 9 December 2026: on the issuer-free chain the cell shows the bounding record's block time, read from the chain.
    require(ticketIssuedBoundRecord(settled,{{"commitment_height",80}})==80&&ticketIssuedBoundRecord(settled)==90);
    require(ticketIssuedBoundRecord(issuedAt)==-1&&ticketIssuedBoundRecord({{"issued",12}})==-1&&ticketIssuedBoundRecord({})==-1);
    const auto blockTimed=ticketIssuedPresentation(settled,{{"commitment_height",80}},QTimeZone(3600),{{80,1793520000},{90,1793523600}});
    require(blockTimed.text=="—"&&blockTimed.heading=="Issued by (block time, local)"&&blockTimed.tooltip.contains("ledger record 80")&&blockTimed.tooltip.contains("committed"));
    require(ticketIssuedPresentation(settled,{{"commitment_height",80}},QTimeZone(3600),{{90,1793523600}}).text=="—");
    require(ticketIssuedPresentation(settled,{},QTimeZone(3600),{{90,1793523600}}).text=="—");
    require(ticketIssuedPresentation(settled,{},QTimeZone(3600),{{90,0}}).text=="—");
    require(ticketIssuedPresentation({{"state","assigned"}}).text=="Unavailable");
    require(ticketIssuedPresentation({{"settlement_height","90"}}).text=="Unavailable");
    require(ticketIssuedPresentation({{"issued_time",0},{"settlement_height",0}}).text=="Unavailable");
    std::cout<<"PASS "<<checks<<" legacy/time deadline display checks: explicit clocks, local offsets, historical retention, absent/unknown/invalid fields never become zero or another clock\n";
}
