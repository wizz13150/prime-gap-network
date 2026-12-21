#pragma once
#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QRegularExpression>
#include <QVariant>

namespace pgn::ui {
// Neither a matching proof nor a publication determines the payment colour.
struct TicketRosettePreview {
    int received{},published{};
    int size()const{return received+published;}
    QVariantList cells()const{
        if(!size())return {};
        return {received,published};
    }
    QString description()const{
        if(!size())return {};
        return QString("%1 proofs matching known reports · %2 received, %3 published in the latest block\n"
                       "Matching a report does not determine the payee or confirm payment.")
            .arg(size()).arg(received).arg(published);
    }
};

inline TicketRosettePreview ticketRosettePreview(const QJsonObject& page,const QJsonObject& lease,
                                                 const QJsonObject& audit,const QJsonObject& local){
    const auto id=lease.value("request"),physical=lease.contains("ticket_request")?lease.value("ticket_request"):id;
    const auto owner=lease.value("miner_script"),root=lease.value("report_root");
    const auto genesis=page.value("genesis"),head=page.value("bestblockhash");
    static const QRegularExpression hex("\\A[0-9a-f]{64}\\z"),decimal("\\A[1-9][0-9]{0,38}\\z");
    const auto hash=[](const QJsonValue& value){return hex.match(value.toString()).hasMatch()&&value.toString()!=QString(64,'0');};
    if(!hash(id)||!hash(physical)||!hash(root)||!hash(genesis)||!hash(head)||owner.toString().isEmpty())return {};
    QJsonObject report;
    for(const auto& item:page.value("reports").toArray()){
        const auto row=item.toObject();
        if(row.value("request_id")!=id)continue;
        if(!report.isEmpty()||row.value("report_root")!=root||row.value("miner_script")!=owner||
           (row.contains("ticket_request")&&row.value("ticket_request")!=physical))return {};
        report=row;
    }
    if(report.isEmpty())return {};
    const auto preview=report.value("rosette_preview").toObject();
    const bool submitted=report.value("source")=="gateway_pending"&&lease.value("source")=="gateway_pending"
                         &&report.value("scientific_accepted")==false;
    if(!submitted&&(report.value("scientific_accepted")!=true||audit.value("audited")!=true||
                    report.value("height")!=lease.value("settlement_height")))return {};
    if(!audit.isEmpty()&&(audit.value("request_id")!=id||
        (audit.contains("report_root")&&audit.value("report_root")!=root)||
        (audit.contains("miner_script")&&audit.value("miner_script")!=owner)))return {};
    const auto details=submitted?preview.value("details_root"):audit.value("details_root");
    if(!hash(details))return {};
    const auto start=lease.value("start").toString(),end=lease.value("end").toString();
    if((start!="0"&&!decimal.match(start).hasMatch())||!decimal.match(end).hasMatch())return {};
    const auto prefix=physical.toString()+":"+owner.toString()+":"+start+":"+end+":"+details.toString()+":";
    const bool current=local.value("head")==head&&local.value("genesis")==genesis;
    const auto paid=current?local.value("paid").toObject():QJsonObject{};
    const auto posted=current&&!submitted?local.value("published").toObject():QJsonObject{};
    // Prefer a locally observed block over a gateway indication, never sum peers.
    QHash<QString,bool> found;
    if(preview.value("genesis")==genesis&&preview.value("head")==head&&preview.value("request")==physical&&
       preview.value("details_root")==details&&preview.value("miner_script")==owner&&preview.value("report_root")==root&&
       preview.value("ticket_number")==lease.value("ticket_number")&&preview.value("start")==start&&preview.value("end")==end){
        const auto rows=preview.value("pairs").toArray();
        const auto less=[](const QString& a,const QString& b){return a.size()!=b.size()?a.size()<b.size():a<b;};
        if(rows.size()<=128)for(const auto& item:rows){
            const auto pair=item.toArray();
            if(pair.size()!=2){found.clear();break;}
            const auto lower=pair.at(0).toString(),gap=pair.at(1).toString();
            if(!decimal.match(lower).hasMatch()||!decimal.match(gap).hasMatch()||
               less(lower,start)||!less(lower,end)||less(lower,"3")||less("4294967296",gap)){
                found.clear();break;
            }
            found.insert(prefix+lower+":"+gap,false);
        }
    }
    for(auto it=posted.begin();it!=posted.end();++it)
        if(it.key().startsWith(prefix)&&it.value().toBool())found.insert(it.key(),true);
    TicketRosettePreview out;
    for(auto it=found.begin();it!=found.end();++it){
        if(paid.contains(it.key().mid(prefix.size())))continue;
        if(it.value())++out.published;else ++out.received;
    }
    return out;
}
}
