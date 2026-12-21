#include "ui/ticket_rosette_preview.h"
#include <cstdio>
#include <stdexcept>

int main(){
    using pgn::ui::ticketRosettePreview;
    const auto check=[](bool ok,const char* why){if(!ok)throw std::runtime_error(why);};
    const QString genesis(64,'1'),head(64,'2'),id(64,'3'),physical(64,'4'),root(64,'5'),science(64,'6');
    const QString owner="0014"+QString(40,'a'),key=physical+":"+owner+":1000:2000:"+science+":1011:250";
    QJsonObject page{{"genesis",genesis},{"bestblockhash",head}};
    QJsonObject lease{{"request",id},{"ticket_request",physical},{"miner_script",owner},{"report_root",root},
                      {"ticket_number","1"},{"start","1000"},{"end","2000"},{"settlement_height",41}};
    QJsonObject audit{{"request_id",id},{"report_root",root},{"miner_script",owner},{"audited",true},{"details_root",science}};
    QJsonObject report{{"request_id",id},{"ticket_request",physical},{"miner_script",owner},{"report_root",root},
                       {"scientific_accepted",true},{"height",41}};
    QJsonObject local{{"genesis",genesis},{"head",head}};
    const QJsonArray received{"1011","250"};
    const QJsonObject valid{{"genesis",genesis},{"head",head},{"request",physical},{"miner_script",owner},
                            {"report_root",root},{"details_root",science},{"ticket_number","1"},
                            {"start","1000"},{"end","2000"},{"pairs",QJsonArray{received,received}}};
    const auto project=[&](QJsonObject extra){
        auto row=report;
        if(!extra.isEmpty())row["rosette_preview"]=extra;
        page["reports"]=QJsonArray{row};
        return ticketRosettePreview(page,lease,audit,local);
    };
    check(project({}).cells().isEmpty(),"old gateway");
    auto p=project(valid);
    check(p.size()==1&&p.received==1&&p.published==0,"duplicate receipt");
    for(const auto& name:valid.keys()){
        auto bad=valid;
        bad[name]=QString(64,'7');
        check(!project(bad).size(),"invalid owner, range, generation, chain or pairs");
    }
    auto bad=valid;
    bad["pairs"]=QJsonArray{received,QJsonArray{"2000","250"}};
    check(!project(bad).size(),"invalid interval");
    QJsonArray many;
    for(int i=0;i<129;++i)many.append(received);
    bad["pairs"]=many;
    check(!project(bad).size(),"size cap");
    auto published=valid;
    published["pairs"]=QJsonArray{received,QJsonArray{"1011","250",0,true}};
    check(!project(published).size(),"gateway cannot assert publication");
    local["published"]=QJsonObject{{key,true}};
    p=project(valid);
    check(p.size()==1&&p.published==1&&project({}).size()==1,"local block over receipt");
    auto mixed=valid;
    mixed["pairs"]=QJsonArray{received,QJsonArray{"1053","210"}};
    p=project(mixed);
    check(p.size()==2&&p.published==1&&p.received==1,"one received and one published");
    page["bestblockhash"]=QString(64,'8');
    check(!project(valid).size(),"same-height reorganisation");
    page["bestblockhash"]=head;
    local["paid"]=QJsonObject{{"1011:250",true}};
    check(!project(valid).size(),"payment over both sources");
    local["head"]=QString(64,'9');
    check(project(valid).size()==1,"stale local payment is not evidence");
    audit={};
    check(!project(valid).size(),"missing accepted audit");
    lease["source"]="gateway_pending";
    report["source"]="gateway_pending";
    report["scientific_accepted"]=false;
    check(project(valid).size()==1&&!project(published).size(),"pending report only shows received");
    std::puts("tab 02: receipt, publication, payment, reorg and legacy OK");
}
