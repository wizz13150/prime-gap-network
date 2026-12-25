"""Exercise production Gold-only atlas projection/serialization and Qt lookups offline.

The ledger, its qualification, attribution, funding and header literals are test
inputs. Actual source supplies both RPC orderings, per-bin coverage arithmetic,
the geometry validator, legend and lookup by ticket number.
"""
import json
from pathlib import Path
import subprocess
import tempfile

import incident_native as native

RPC = native.CORE/"rpc/pgn_native.cpp"

SOURCE = r"""
#include "wallet/ticket_atlas_snapshot.h"
#include "wallet/public_work_snapshot.h"
#include "ui/ticket_atlas_view.h"
#include <QApplication>
#include <pgn/ticket_atlas_projection.h>
#include <map>
#include <optional>
#include <iostream>
using namespace pgn::core;
using namespace pgn::wallet;

struct uint256 {
    int rank;
    auto operator<=>(const uint256&) const = default;
    std::string GetHex()const{return QString::number(rank,16).rightJustified(64,'0').toStdString();}
};
using CScript=std::string;
struct NativeReportAudit{
    struct {Integer start,length;} range;
    struct {struct {uint256 request,root;} commitment;} report;
    std::string owner_reveal;
    CScript owner;
    struct Job{int passed_height;};
    std::optional<Job> jobs[2];
};
using Ledger=std::map<uint256,NativeReportAudit>;
using NativeAuditLedger=Ledger;
bool NativeAuditReportQualified(const Ledger&,const NativeReportAudit& r){return r.jobs[0]&&r.jobs[1];}
auto HexStr(const std::string& value){return value;}
auto AuditSha(const Bytes&){return std::string{};}
template<class T>std::optional<std::string> DisclosedPublicAttribution(const std::string&,
    const std::string&,T){return {};}
#include <univalue.h>
QJsonObject object(const UniValue& v){
    return QJsonDocument::fromJson(QByteArray::fromStdString(v.write())).object();
}
constexpr int RPC_MISC_ERROR=-1;
auto JSONRPCError(int,const char* message){return std::runtime_error(message);}
struct {uint256 hashGenesisBlock{10};auto GetConsensus()const{return *this;}} manager;
struct {int nHeight=503;uint256 GetBlockHash()const{return {nHeight};}} tip;
const Integer origin("150000000000000000000");
struct {Integer width{"250000000000000"};} definition;
const Integer limit=origin+2000*definition.width;
@OVERLAPS@
UniValue encode(const Ledger* ledger,const Integer& start,const Integer& end,int bins){
@ATLAS@
}
@OLD@
QJsonObject byRequest(const Ledger* ledger,QString id){
    struct Param{std::string text;auto get_str()const{return text;}};
    struct {Param params[4];} request;
    request.params[3].text=id.toStdString();bool exact=true;
@WORK@
    if(rows.empty())return {};
    const auto& row=*rows[0];const auto& commitment=row.report.commitment;
    @KEY@
    const Integer n=(row.range.start-origin)/definition.width+1;
    const auto requestHex=QString::fromStdString(commitment.request.GetHex());
    const auto owner=QString::fromStdString(row.owner),root=QString::fromStdString(commitment.root.GetHex());
    const auto height=settledHeight(row);
    const QJsonObject lease{{"request",requestHex},{"miner_script",owner},{"report_root",root},
                            {"ticket_number",QString::fromStdString(n.str())},{"settlement_height",height}};
    report.pushKV("miner_script",HexStr(row.owner));report.pushKV("report_root",commitment.root.GetHex());
    report.pushKV("height",height);
    auto audit=object(report);audit["audited"]=true;
    QJsonObject view{{"state",QJsonObject{{"leases",QJsonArray{lease}}}},
                     {"reports",QJsonArray{object(report)}},{"audits",QJsonArray{audit}}};
    if(!bindNativeTicketRows(view,id))throw std::runtime_error("native detail identity");
    return view["state"].toObject()["leases"].toArray().first().toObject();
}
QJsonObject project(const QJsonObject& input){
    Ledger storage;auto ledger=&storage;
    auto domain=[](int n)->Integer{return origin+(n-1)*definition.width;};
    for(auto raw:input["rows"].toArray()){
        const auto args=raw.toArray();
        auto& row=storage[uint256{args[0].toInt()}];
        row.report.commitment.request=uint256{args[1].toInt()};
        row.report.commitment.root=uint256{args[0].toInt()+1000000};
        row.owner=args[2].toString().toStdString();
        int n=args[3].toInt(),height=args[4].toInt();
        row.range.start=domain(n);row.range.length=definition.width;
        if(args.size()>5){
            row.range.start+=Integer(args[5].toString().toStdString());
            row.range.length=Integer(args[6].toString().toStdString());
        }
        for(auto& job:row.jobs)job.emplace(height);
    }
    const auto number=input.value("ticket").toInt();
    const Integer start=number?domain(number):origin,end=number?domain(number+1):limit;
    const int bins=number?1:input.value("bins").toInt(256);
    const auto encoder=input["old"].toBool()?legacy:encode;
    const auto wire=encoder(ledger,start,end,bins);
    auto value=object(wire);
    auto rawRows=value.value("details").toArray();
    if(input["remove_link"].toBool()){
        auto row=rawRows.first().toObject();
        row.remove("audit_request");
        rawRows.replace(0,row);
        value.insert("details",rawRows);
    }
    if(input.contains("replace")){
        auto row=rawRows.first().toObject();
        auto changes=input.value("replace").toObject();
        for(auto k:changes.keys())row[k]=changes[k];
        rawRows.replace(0,row);
        value.insert("details",rawRows);
    }
    auto invalid=validateTicketAtlas(value,value["genesis"].toString(),
        number?value["start"].toString():QString{},number?value["end"].toString():QString{},bins);
    const auto legend=@LEGEND@;
    QJsonObject result{{"atlas",value},{"invalid",invalid},{"legend",legend}};
    result["bytes"]=qint64(wire.write().size());
    if(!invalid.isEmpty())return result;
    {
        auto raw=value;
        @DISPLAY@
        result["shown"]=value.value("details");
        value=raw;
    }
    if(number){
        bool selecting=false;
        QJsonArray selections;
        int selection_reads=0;
        pgn::ui::TicketAtlasView atlas([&](QString a,QString b,int count,auto done){
            if(selecting){
                ++selection_reads;
                if(a!=value["start"]||b!=value["end"]||count!=1)throw std::runtime_error("selection bounds");
                done(value,{});
            }else{
                done(object(encoder(ledger,a.isEmpty()?origin:atlasInteger(a),b.isEmpty()?limit:atlasInteger(b),count)),{});
            }
        });
        atlas.inspect=[&](const QString& id,const QString& ticket){
            selections.append(QJsonObject{{"request",id},{"ticket_number",ticket}});
        };
        atlas.prepareStartup();
        selecting=true;
        atlas.embeddedCommand({{"action","ticket"},{"ticket_number",QString::number(number)}});
        result["selections"]=selections;
        result["selection_reads"]=selection_reads;
        readTicketNumberFromAtlas(QString::number(number),value,
          [&](QString a,QString b,int count,TicketAtlasReply done){
              if(a!=value["start"]||b!=value["end"]||count!=1)throw std::runtime_error("bounds");
              done(value,{});
          },[&](QString id,TicketAtlasReply done){
              auto hit=byRequest(ledger,id);
              if(input.contains("spoof"))hit[input.value("spoof").toString()]="ff";
              QJsonObject data{{"genesis",value["genesis"]},{"height",value["height"]},
                               {"bestblockhash",value["bestblockhash"]},{"leases",QJsonArray{hit}}};
              done(data,{});
          },[&](QJsonObject data,QString error){
              result["lookup_error"]=error;
              if(!data.value("leases").toArray().isEmpty())result["lookup"]=data["leases"].toArray().first();
          },[&](QJsonObject data){result["summary"]=data["leases"].toArray().first();});
    }
    return result;
}
int main(int argc,char** argv){
    QApplication app(argc,argv);
    std::string line;
    while(std::getline(std::cin,line)){
        auto input=QJsonDocument::fromJson(QByteArray::fromStdString(line)).object();
        QJsonObject result;
        try{result=project(input);}catch(const std::runtime_error& error){result["rpc_error"]=error.what();}
        std::cout<<QJsonDocument(result).toJson(QJsonDocument::Compact).toStdString()<<std::endl;
    }
}
"""


def projection(path):
    rpc = path.read_text(encoding="utf-8-sig")
    atlas = rpc[rpc.index("RPCMethod getpgnticketatlas()"):]
    begin = atlas.index("TicketAtlasProjection projection(")
    gold = "if(manager.m_options.pgn_candidate_bootstrap_budget->gold_only){"
    only = atlas.index(gold,begin)
    code = atlas[begin:only]+atlas[only+len(gold):atlas.index("\n   }else{",only)]
    amounts = atlas.index("const auto amounts=",only)
    finish = atlas.index('return out;',atlas.index('Atlas byte budget exceeded',amounts))
    code += "\n"+atlas[amounts:finish+len("return out;")]
    return code


def source(path=RPC,client=native.ROOT,legacy=None):
    rpc = path.read_text(encoding="utf-8-sig")
    code = projection(path)
    old = "auto legacy = encode;"
    if legacy:
        old = "UniValue legacy(const Ledger* ledger,const Integer& start,const Integer& end,int bins){\n"+projection(legacy)+"\n}"
    first = rpc.index("const auto settledHeight=",rpc.index("RPCMethod getpgnworkview()"))
    row_list = rpc.index("std::vector<const NativeReportAudit*> rows;",first)
    work = rpc[first:rpc.index("\n",first)]+"\n"+rpc[row_list:rpc.index("UniValue leases{",row_list)]
    key = rpc[rpc.index("const auto ticket_key=tickets.find(&row)",first):rpc.index('report.pushKV("ticket",',first)]
    ui = (client/"src/ui/ticket_atlas_view.h").read_text(encoding="utf-8-sig")
    display = ui.split('if(!error.isEmpty()){',1)[1].split('guard->snapshot_=value;',1)[0].rsplit("else{",1)[1]
    legend = ui.split('guard->status_->setText(QString("%1 tickets in view',1)[1].split(';\n',1)[0]
    legend = 'QString("%1 tickets in view'+legend[:-1]
    overlap = ui[ui.index("static QString overlaps("):ui.index("void fetch(){",ui.index("static QString overlaps("))]
    template = SOURCE.replace("@DISPLAY@",display).replace("@OLD@",old)
    return template.replace("@ATLAS@",code).replace("@WORK@",work).replace("@KEY@",key).replace("@OVERLAPS@",overlap).replace("@LEGEND@",legend)


def run(cases,path=RPC,client=native.ROOT,legacy=None):
    with tempfile.TemporaryDirectory() as d:
        folder = Path(d)
        cpp = folder/"atlas.cpp"
        cpp.write_text(source(path,client,legacy),encoding="utf-8")
        uv = native.CORE/"univalue"
        units = [uv/"lib"/name for name in ("univalue.cpp","univalue_get.cpp","univalue_read.cpp","univalue_write.cpp")]
        exe,env = native.build(cpp,folder,extra=units,includes=[client/"src",uv/"include"])
        data = b"".join(json.dumps(case).encode()+b"\n" for case in cases)
        answer = subprocess.check_output([exe],cwd=folder,env=env,input=data,timeout=60)
        return [json.loads(line) for line in answer.splitlines()]
