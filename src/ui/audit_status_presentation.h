#pragma once
#include <algorithm>
#include <QColor>
#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QStringList>
#include <QIcon>
#include <QPainter>
#include <QTableWidgetItem>
#include <QTreeWidgetItem>
#include <QLabel>
#include <QSet>

namespace pgn::ui {
struct AuditStatusPresentation {QString text,tooltip;QColor color;};

inline AuditStatusPresentation auditStatusPresentation(const QString& state){
    if(state.isEmpty()||state=="awaiting")return {"Awaiting auditor","This audit remains pending until an eligible auditor is assigned.",QColor("#e6bd64")};
    if(state=="assigned")return {"Assigned","An auditor holds this assignment. Assignment alone does not prove that computation is running.",QColor("#ba9aee")};
    // Alex, 10 Dec 2026: orange waits, violet (hollow dot) is assigned, blue (filled dot) is done, green is in a block.
    if(state=="committed")return {"Answer committed","The auditor committed its answer; reveal and comparison are still required.",QColor("#70badb")};
    if(state=="passed")return {"Counts match","The revealed sampling counts match. Exact gap proof and monetary acceptance remain separate checks.",QColor("#63dfb3")};
    if(state=="failed")return {"Mismatch","The revealed sampling counts disagree. This report must not be presented as validated.",QColor("#f37b7e")};
    if(state=="expired")return {"Assignment expired","The reservation expired; no successful audit is inferred.",auditStatusPresentation("awaiting").color};
    return {"Unknown state","Unrecognized audit state: "+state,QColor("#99aeb8")};
}

// Ticket stages aggregate audit jobs. A search assignment is distinct from
// an assigned audit; assigned and committed audit slots share the atlas lane.
inline AuditStatusPresentation ticketStagePresentation(const QString& state){
    // Alex, 23 Dec 2026: grey while the ticket is only reserved, turquoise once its range is being computed.
    if(state=="reserved")return {"Reserved","This ticket is reserved. The computation of its range has not begun.",QColor("#9aacb4")};
    if(state=="assigned")return {"Searching","The range of this ticket is being computed. Its report has not been handed back yet.",QColor("#2fd6d0")};
    auto result=auditStatusPresentation(state=="pending_audits"?"awaiting":state=="audits_assigned"?"assigned":state=="audits_passed"?"passed":state=="audit_failed"?"failed":"unknown");
    if(state=="pending_audits")result.text="Awaiting audits";
    if(state=="audits_assigned")result.text="Audits assigned";
    if(state=="audits_passed")result.text="Assigned audits passed";
    if(state=="audit_failed")result.text="Audit failed";
    return result;
}
// The engine holds this finished ticket's report and no audit is drawn yet: its audits are available, orange
// (Alex, 16 Dec 2026: a finished ticket is orange, then violet, blue, green).
inline AuditStatusPresentation stagedReportPresentation(){
    auto result=ticketStagePresentation("pending_audits");
    result.tooltip="The ticket is finished: its audits are available to the next miners.";
    return result;
}
// The seven stages of the ticket table, in order, with the colour their rows carry.
struct TicketStageLegendEntry{QString key,text;QColor color;};
inline QList<TicketStageLegendEntry> ticketStageLegend(){
    const auto color=[](const char* state){return ticketStagePresentation(state).color;};
    return {{"reserved","Reserved",color("reserved")},{"assigned","Searching",color("assigned")},{"pending_audits","Awaiting audits",color("pending_audits")},{"audits_assigned","Audits assigned",color("audits_assigned")},
            {"audits_committed","Audits committed",auditStatusPresentation("committed").color},{"audits_passed","Passed",color("audits_passed")},{"audit_failed","Failed",color("audit_failed")}};
}

// THE mapping from an audit report to its ticket stage. The ticket table and
// the ticket atlas rail (Qt and embedded renderers) both colour a ticket from
// this key, so the two can never disagree. Empty means "unknown state".
// Match the native atlas: a passed slot keeps an unqualified report in Checking,
// while expired assignments return to Pending.
inline QString ticketStageForReport(const QJsonObject& report){
    bool assigned=false,unknown=false;
    for(const auto& entry:report.value("jobs").toArray()){
        const auto job=entry.toObject();const auto state=job.value("state").toString();
        if(state=="failed")return "audit_failed";
        assigned|=state=="passed"||state=="committed"||(state=="assigned"&&!job.value("expired").toBool());
        unknown|=state!="assigned"&&state!="committed"&&state!="passed";
    }
    if(unknown)return {};
    if(report.value("audited")==true)return "audits_passed";
    return assigned?"audits_assigned":"pending_audits";
}
// The stage a table row shows. Empty: no stage can be stated (status unavailable).
inline QString ticketStageForTicket(const QString& summary,const QJsonObject& audit,bool audited,bool submitted){
    if(!summary.isEmpty()&&summary!="audits_passed")return summary;
    if(!audit.isEmpty())return ticketStageForReport(audit);
    if(audited||summary=="audits_passed")return "audits_passed";
    if(submitted)return {};
    return "assigned";
}

inline AuditStatusPresentation auditReportPresentation(const QJsonObject& report){
    const auto stage=ticketStageForReport(report);
    int committed=0;
    for(const auto& entry:report.value("jobs").toArray()){
        const auto job=entry.toObject();committed+=job.value("state")=="committed"&&!job.value("expired").toBool();
    }
    AuditStatusPresentation result;
    if(stage.isEmpty())return auditStatusPresentation("unknown");
    if(stage=="audit_failed"){result=auditStatusPresentation("failed");result.text="Audit failed";} // The word of the legend.
    else if(stage=="audits_passed"){result=auditStatusPresentation("passed");result.text="Assigned audits passed";}
    else if(committed&&stage=="audits_assigned"){
        // Filled live, one audit after the other: "1/2" then "2/2", in blue until the block turns it green.
        result=auditStatusPresentation("committed");result.text=QString("Audits %1/2 committed").arg(std::min(committed,2));
        return result;
    }
    else if(stage=="audits_assigned"){result=auditStatusPresentation("assigned");result.text="Audits assigned";}
    else{result=auditStatusPresentation("awaiting");result.text="Awaiting audits";}
    result.color=ticketStagePresentation(stage).color;
    return result;
}

inline AuditStatusPresentation ticketAuditPresentation(const QString& summary, const QJsonObject& audit,
                                                       bool audited, bool submitted){
    const auto stage=ticketStageForTicket(summary,audit,audited,submitted);
    if(!summary.isEmpty()&&summary!="audits_passed")return ticketStagePresentation(stage);
    if(!audit.isEmpty())return auditReportPresentation(audit);
    if(stage=="audits_passed")return auditReportPresentation(QJsonObject{{"audited",true}});
    if(stage.isEmpty())return {"Status unavailable","Audit state has not been loaded; no waiting verdict is inferred",QColor("#9aacb4")};
    return ticketStagePresentation(stage);
}

// "started" of a lease: false while the ticket is only reserved, its hour once the computation of its range has begun. A
// node that does not know says nothing: a reservation is certain, a computation is not, so the ticket stays Reserved.
inline bool rangeBegun(const QJsonObject& lease){
    const auto started=lease.value("started");
    return started==QJsonValue(true)||started.toDouble()>0||(started.isString()&&!started.toString().isEmpty());
}
// A ticket that its miner still holds without a report.
inline bool openTicket(const QJsonObject& lease){
    const auto state=lease.value("state").toString();
    return (state.isEmpty()||state=="assigned")&&!lease.contains("report_root")&&!lease.value("report_staged").toBool();
}
// The tickets that their miner is most likely computing, deduced from the tickets that miner holds without a report. A
// card holds the ticket it computes and, at most, the next one, which it asks for once the first has begun: the oldest
// open ticket of a miner is the one it computes, and so is its only one, unless that miner stopped. Nobody said so: the
// tooltip tells it as a deduction (deducedSearchingPresentation). With several cards the node may name the place of
// each ticket (worker: the card's number, or that number plus 32 for the next ticket): the same then holds for each card.
// leases: every open ticket the node knows (wholeOpenList); on a part of them an older one could be missing. The same range
// may be held by two miners: a ticket is named by its request and its miner.
inline QString heldTicket(const QJsonObject& lease){return lease.value("request").toString()+'|'+lease.value("miner_script").toString();}
// The card that holds a ticket: its miner, and the card's number when the node names it.
inline QString heldBy(const QJsonObject& lease){
    return lease.value("miner_script").toString()+(lease.value("worker").isDouble()?":"+QString::number(lease.value("worker").toInt()%32):QString{});
}
inline QSet<QString> computingTickets(const QJsonArray& leases){
    struct Card{qint64 issued{};QString ticket;int open{};bool tie{},unknown{};};
    QHash<QString,Card> cards;
    for(const auto& entry:leases){
        const auto lease=entry.toObject();
        if(!openTicket(lease)||lease.value("request").toString().isEmpty())continue;
        const auto issued=lease.value("issued_time").toInteger();
        auto& card=cards[heldBy(lease)];
        ++card.open;card.unknown|=issued<=0;
        if(card.open==1||issued<card.issued){card.issued=issued;card.ticket=heldTicket(lease);card.tie=false;}
        else if(issued==card.issued)card.tie=true;
    }
    QSet<QString> result;
    // Without an order between two tickets of a card, nothing is told of either.
    for(const auto& card:cards)if(card.open==1||(!card.unknown&&!card.tie))result.insert(card.ticket);
    return result;
}
// The first rows of the work are the open tickets: they are all here once one finished ticket shows, or once every row the
// node counts is here. A node that does not count its rows proves nothing.
inline bool wholeOpenList(const QJsonArray& leases,qint64 total){
    if(total<0)return false;
    return leases.size()>=total||std::any_of(leases.cbegin(),leases.cend(),[](const QJsonValue& lease){return !openTicket(lease.toObject());});
}
// Turquoise by deduction (computingTickets). When the miner or this computer says that the range has begun, the plain
// sentence of ticketStagePresentation("assigned") stays.
inline AuditStatusPresentation deducedSearchingPresentation(){
    auto result=ticketStagePresentation("assigned");
    result.tooltip="Its miner's oldest open ticket: most likely being computed.";
    return result;
}
// known: the whole list of open tickets was read.
inline AuditStatusPresentation reservedTicketPresentation(const QJsonObject& lease,bool known=true){
    auto result=ticketStagePresentation("reserved");
    if(lease.value("started")!=QJsonValue(false))
        result.tooltip=known?"Its miner holds an older ticket, computed first. This one is next, or runs on another card of this miner."
                            :"Held by its miner. The node has not given every open ticket yet: whether this range is being computed is not known here.";
    return result;
}
// The legend entry of the very status a row shows. Empty: the status is unknown, and its row is never hidden.
// begun: true only when something shows that the computation of this range has begun (rangeBegun, or this computer).
inline QString ticketLegendKey(const QString& summary,const QJsonObject& audit,bool audited,bool submitted,bool staged,bool begun=true){
    if(staged)return "pending_audits";
    const auto stage=ticketStageForTicket(summary,audit,audited,submitted);
    if(stage=="audits_assigned"&&ticketAuditPresentation(summary,audit,audited,submitted).color==auditStatusPresentation("committed").color)
        return "audits_committed";
    return stage=="assigned"&&!begun?QStringLiteral("reserved"):stage;
}

inline QIcon auditStatusIcon(const QColor& color){
    static auto* drawn=new QHash<QRgb,QIcon>;auto& kept=(*drawn)[color.rgba()];if(!kept.isNull())return kept;
    QPixmap image(12,12);image.fill(Qt::transparent);QPainter painter(&image);
    painter.setRenderHint(QPainter::Antialiasing);painter.setPen(Qt::NoPen);painter.setBrush(color);painter.drawEllipse(QRectF(2,2,8,8));painter.end();return kept=QIcon(image);
}
inline void presentAuditStatus(QTableWidgetItem* item,const AuditStatusPresentation& status){
    item->setText(status.text);item->setForeground(status.color);item->setIcon(auditStatusIcon(status.color));item->setToolTip(status.tooltip);
}
inline void presentAuditStatus(QTreeWidgetItem* item,const AuditStatusPresentation& status){
    item->setText(1,status.text);item->setForeground(1,status.color);item->setIcon(1,auditStatusIcon(status.color));item->setToolTip(1,status.tooltip);
}
inline QLabel* auditStatusLegend(QWidget* parent){
    auto* label=new QLabel(parent);label->setObjectName("pgn-audit-status-legend");label->setWordWrap(true);
    QStringList entries;for(const auto& state:{"awaiting","assigned","committed","passed","failed"}){const auto status=auditStatusPresentation(state);entries.append(QString("<span style='color:%1'>● %2</span>").arg(status.color.name(),status.text));}label->setText(entries.join(" &nbsp; "));
    label->setToolTip("Colors describe confirmed audit states, not inferred live worker activity. Pending audit reports do not expire.");return label;
}
}
