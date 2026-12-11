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
    require(ticketExpiryText(timed,QTimeZone(3600))=="2026-11-01 09:00");
    auto reported=historical;require(ticketExpiryText(reported,QTimeZone(3600))=="Unavailable");
    reported.insert("report_deadline_time",1793520000+3600);require(ticketExpiryText(reported,QTimeZone(3600))=="2026-11-01 10:00");
    reported.insert("audit_deadline_time",1793520000+1800);require(ticketExpiryText(reported,QTimeZone(3600))=="2026-11-01 09:30");
    require(ticketExpiryText(reported,QTimeZone(3600),true)=="Waiting for block");
    require(ticketExpiryText(timed,QTimeZone(3600),true)=="2026-11-01 09:00");
    reported.insert("settlement_height",89);require(ticketExpiryText(reported,QTimeZone(3600))=="Settled");
    require(ticketExpiryText(reported,QTimeZone(3600),true)=="Settled");
    require(computeLeaseDeadlineText({{"deadline_clock",QJsonValue{}},{"deadline",432}})=="Unavailable");
    // One deadline E per ticket, one hour after its issue on the issuer's clock, with or without a report.
    const QJsonObject hour{{"deadline_clock","issuer_time"},{"compute_deadline_source","issuer_hour"},
                           {"issued_time",1793520000-3600},{"deadline_time",1793520000}};
    require(computeLeaseDeadlineHeading(hour)=="Ticket expires at (local)");
    require(computeLeaseDeadlineText(hour,QTimeZone(3600))=="2026-11-01 09:00");
    require(ticketExpiryText(hour,QTimeZone(3600))=="2026-11-01 09:00");
    require(computeLeaseDeadlineHeading({{"deadline_clock","issuer_time"},{"compute_deadline_source","chain_signed"}})=="Compute lease ends at (local)");
    // The report arrives: the column and the details show the same E.
    auto reportedHour=hour;reportedHour.insert("report_root","retained");reportedHour.insert("audit_deadline_time",1793520000);
    require(computeLeaseDeadlineHeading(reportedHour)=="Ticket expires at (local)");
    require(computeLeaseDeadlineText(reportedHour,QTimeZone(3600))==ticketExpiryText(hour,QTimeZone(3600)));
    require(ticketExpiryText(reportedHour,QTimeZone(3600))==ticketExpiryText(hour,QTimeZone(3600)));
    require(ticketExpiryText(reportedHour,QTimeZone(3600),true)=="Waiting for block");
    // Past E, a ticket already in a block keeps auditing its other Golds: a text, not a time.
    auto inBlock=reportedHour;inBlock.insert("ticket_in_block",true);
    require(ticketExpiryText(inBlock,QTimeZone(3600))=="In a block");
    require(ticketDeadlineDetailText(inBlock,QTimeZone(3600))=="In a block");
    require(ticketDeadlineDetailText(reportedHour,QTimeZone(3600))==ticketExpiryText(reportedHour,QTimeZone(3600)));
    require(ticketExpiryText(inBlock,QTimeZone(3600),true)=="Waiting for block");
    // A day past E without its miner's final receipt, the issuer closes it (tickets 288 and 301).
    auto closed=reportedHour;closed.insert("ticket_closed",true);
    require(ticketExpiryText(closed,QTimeZone(3600))=="Closed");
    require(ticketDeadlineDetailText(closed,QTimeZone(3600))=="Closed");
    auto settledClosed=closed;settledClosed.insert("settlement_height",90);
    require(ticketExpiryText(settledClosed,QTimeZone(3600))=="Settled");
    // A node that did not issue the ticket may still count an hour from the report's arrival (ticket 381:
    // issued 03:34, reported 03:43, shown 04:43). The issuer's E wins over it.
    auto lateRow=reportedHour;lateRow.insert("audit_deadline_time",1793520000+540);lateRow.insert("report_deadline_time",1793520000+540);
    require(ticketExpiryText(lateRow,QTimeZone(3600))=="2026-11-01 09:00");
    require(reportedTicketDeadline(lateRow)==1793520000);
    auto noHour=lateRow;noHour.remove("compute_deadline_source");
    require(ticketExpiryText(noHour,QTimeZone(3600))=="2026-11-01 09:09");
    inBlock.insert("settlement_height",90);require(ticketExpiryText(inBlock,QTimeZone(3600))=="Settled");
    for(const auto& invalid:QJsonArray{QJsonValue{},QJsonValue(true),QJsonValue("432"),QJsonValue(-1),QJsonValue(0),QJsonValue(1.5)})require(computeLeaseDeadlineText({{"deadline",invalid}})=="Unavailable");
    // The Issued cell (Robert, 8 December 2026): the issuer's time, else a real ledger record, never invented.
    const QJsonObject issuedAt{{"issued_time",1793520000},{"settlement_height",90}};
    const auto clock=ticketIssuedPresentation(issuedAt,{{"commitment_height",80}},QTimeZone(3600));
    require(clock.text=="2026-11-01 09:00"&&clock.heading=="Issued (local)"&&clock.tooltip.contains("09:00:00"));
    require(ticketIssuedPresentation({{"issued",12}}).text=="Ledger record 12");
    const QJsonObject settled{{"state","audits_passed"},{"settlement_height",90}};
    const auto committed=ticketIssuedPresentation(settled,{{"commitment_height",80},{"height",90}});
    require(committed.text=="By record 80"&&committed.heading=="Issued by ledger record"&&committed.tooltip.contains("committed"));
    const auto onlySettled=ticketIssuedPresentation(settled,{{"height",90}});
    require(onlySettled.text=="By record 90"&&onlySettled.tooltip.contains("settled"));
    // Alex, 9 December 2026: on the issuer-free chain the cell shows the bounding record's block time, read from the chain.
    require(ticketIssuedBoundRecord(settled,{{"commitment_height",80}})==80&&ticketIssuedBoundRecord(settled)==90);
    require(ticketIssuedBoundRecord(issuedAt)==-1&&ticketIssuedBoundRecord({{"issued",12}})==-1&&ticketIssuedBoundRecord({})==-1);
    const auto blockTimed=ticketIssuedPresentation(settled,{{"commitment_height",80}},QTimeZone(3600),{{80,1793520000},{90,1793523600}});
    require(blockTimed.text=="2026-11-01 09:00"&&blockTimed.heading=="Issued by (block time, local)"&&blockTimed.tooltip.contains("ledger record 80")&&blockTimed.tooltip.contains("committed"));
    require(ticketIssuedPresentation(settled,{{"commitment_height",80}},QTimeZone(3600),{{90,1793523600}}).text=="By record 80");
    require(ticketIssuedPresentation(settled,{},QTimeZone(3600),{{90,1793523600}}).text=="2026-11-01 10:00");
    require(ticketIssuedPresentation(settled,{},QTimeZone(3600),{{90,0}}).text=="By record 90");
    require(ticketIssuedPresentation({{"state","assigned"}}).text=="Unavailable");
    require(ticketIssuedPresentation({{"settlement_height","90"}}).text=="Unavailable");
    require(ticketIssuedPresentation({{"issued_time",0},{"settlement_height",0}}).text=="Unavailable");
    std::cout<<"PASS "<<checks<<" legacy/time deadline display checks: explicit clocks, local offsets, historical retention, absent/unknown/invalid fields never become zero or another clock\n";
}
