"""QtCore ticket view checks without a window, connection or Core process."""
import json
from pathlib import Path
import subprocess
import tempfile

import incident_native as native

SOURCE = r"""
#include "wallet/confirmed_snapshot_anchor.h"
#include "wallet/public_work_snapshot.h"
#include "wallet/ticket_atlas_snapshot.h"
#include "wallet/public_work_merge.h"
#include "ui/compute_lease_presentation.h"
#include "ui/ticket_flow_evidence.h"
#include <iostream>
#include <string>
namespace pgn::ui {
@JOINS@
}
namespace pgn::wallet {
// The RPC responses, connection and epoch are local. Use the actual snapshot
// validation, anchored read, detail lookup and ticket number search.
struct CoreRuntime {
    QJsonObject page;
    bool connected_ = true;
    struct Profile { QString genesisHash; } profile_;
    struct Epoch { bool matches(Epoch) const {return true;} };
    Epoch epoch() const {return {};}
    bool processAlive() const {return true;}
    template<class Reply> void rpc(QString method, QJsonArray params, Reply reply) {
        if(method=="getpgnworkview") reply(QJsonValue(page), QString{});
        else if(method=="getblockhash"){
            auto state=page.value("state").toObject();
            if(params.first()!=state.value("height")) throw std::runtime_error("height");
            reply(state.value("bestblockhash"),QString{});
        } else throw std::runtime_error("unexpected RPC");
    }
    void readWorkView(const QString&,int,int,const QString&,TicketAtlasReply);
    void readTicketDetails(const QString&,TicketAtlasReply);
};
@WORK@
@DETAIL@
}
using namespace pgn::wallet;
using namespace pgn::ui;
int main(){
    std::string line;
    while(std::getline(std::cin,line)){
        const auto input=QJsonDocument::fromJson(QByteArray::fromStdString(line)).object();
        QJsonObject out;
        const auto mode=input.value("mode").toString();
        if(mode=="dates"){
            QList<PublicWorkSource> sources;
            for(auto value:input.value("views").toArray()){
                PublicWorkSource source;
                source.append(value.toObject());
                sources.append(source);
            }
            PublicWorkMerge merge(sources);
            auto rows=merge.held(merge.confirmedSpan(0,100));
            for(auto i=1;i<sources.size();++i) PublicWorkSource::addDates(rows,sources[i].confirmed);
            auto page=merge.page(0,100,rows);
            for(const auto item:page.value("state").toObject().value("leases").toArray()){
                const auto lease=item.toObject();
                int committed=0;
                for(auto check:page.value("audits").toArray()){
                    if(check.toObject().value("request_id")!=lease.value("request")) continue;
                    for(auto job:check.toObject().value("jobs").toArray())
                        if(job.toObject().value("state")=="committed")++committed;
                }
                auto utc=QTimeZone::utc();
                auto issued=ticketIssuedPresentation(lease,{},utc);
                out.insert(lease.value("request").toString(),QJsonObject{
                    {"issued",lease.value("issued_time")},{"hour",ticketHour(lease)},{"committed",committed},
                    {"text",issued.text},{"expiry",ticketExpiryText(lease,utc)},
                    {"detail",ticketDeadlineDetailText(lease,utc)}});
            }
        } else {
            CoreRuntime core;
            core.page=input.value("page").toObject();
            auto state=core.page.value("state").toObject();
            core.profile_.genesisHash=state.value("genesis").toString();
            auto id=core.page.value("request_id").toString();
            int replies=0;
            auto done=[&](QJsonObject data,QString error){
                replies++;
                out.insert("error",error);
                if(!error.isEmpty())return;
                QJsonArray rows;
                for(auto x:data.value("leases").toArray()){
                    const auto lease=x.toObject();
                    QJsonObject row{{"lease",lease}};
                    for(const auto key:{"reports","audits"}){
                        QJsonArray found;
                        for(auto y:data.value(key).toArray())
                            if(workRowForLease(y.toObject(),lease))found.append(y);
                        row.insert(key,found);
                    }
                    rows.append(row);
                }
                out.insert("rows",rows);
                if(mode=="search"){
                    auto evidence=ticketFlowEvidence(id,QString("de").repeated(32),data,{});
                    out.insert("included",evidence.included);
                    out.insert("audited",evidence.audited);
                }
            };
            if(mode=="page")core.readWorkView("tickets",0,100,{},[&](QJsonObject view,QString error){
                auto data=view.value("state").toObject();
                data.insert("reports",view.value("reports"));
                data.insert("audits",view.value("audits"));
                done(data,error);
            });
            else if(mode=="direct")core.readTicketDetails(id,done);
            else if(mode=="search"){
                auto atlas=input.value("atlas").toObject();
                readTicketNumberFromAtlas("1450",state,
                    [&](QString start,QString end,int bins,TicketAtlasReply consume){
                        if(QJsonValue(start)!=atlas.value("start")||QJsonValue(end)!=atlas.value("end")||bins!=1)
                            throw std::runtime_error("atlas bounds");
                        consume(atlas,{});
                    },[&](QString key,TicketAtlasReply reply){
                        if(key!=id)throw std::runtime_error("different request");
                        core.readTicketDetails(key,reply);
                    },done,{});
            }
            if(replies!=1)return 3;
        }
        std::cout<<QJsonDocument(out).toJson(QJsonDocument::Compact).toStdString()<<std::endl;
    }
}
"""


def probe(cases):
    source = native.ROOT / "src"
    runtime = (source/"wallet/core_runtime.cpp").read_text(encoding="utf-8-sig")
    ui = (source/"ui/network_work_view.h").read_text(encoding="utf-8-sig")
    def method(name):
        start = runtime.index("void CoreRuntime::"+name+"(")
        return runtime[start:runtime.index("\n}", start)+2]
    joins = ui[ui.index("inline bool workRowForRequest"):ui.index("class NetworkWorkView final")]
    cpp = SOURCE.replace("@JOINS@",joins).replace("@WORK@",method("readWorkView"))
    cpp = cpp.replace("@DETAIL@",method("readTicketDetails"))
    with tempfile.TemporaryDirectory() as tmp:
        folder = Path(tmp)
        unit = folder/"tickets.cpp"
        unit.write_text(cpp,encoding="utf8")
        exe, env = native.build(unit,folder)
        raw = b"".join(json.dumps(case).encode()+b"\n" for case in cases)
        output = subprocess.check_output([exe],input=raw,env=env,cwd=folder,timeout=20)
        return [json.loads(row) for row in output.splitlines()]
