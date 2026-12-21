#pragma once
#include <QJsonObject>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSet>
namespace pgn::wallet {
// Core indexes an ordinary member's lease by physical request, but the
// report and both jobs by owner-specific audit key. Give all three the
// gateway's display ID before the usual strict snapshot validation.
inline bool bindNativeTicketRows(QJsonObject& view,const QString& exact){
 auto state=view.value("state").toObject();
 auto leases=state.value("leases").toArray(),reports=view.value("reports").toArray(),audits=view.value("audits").toArray();
 if(leases.size()>100||reports.size()>100||audits.size()>100)return false;
 static const QRegularExpression hash(QStringLiteral("\\A[0-9a-f]{64}\\z"));
 const auto valid=[](const QString& id){return id!=QString(64,'0')&&hash.match(id).hasMatch();};
 QSet<QString> keys;
 for(qsizetype i=0;i<reports.size();++i){
  auto report=reports.at(i).toObject();
  if(!report.contains("ticket_request"))continue;
  const auto physical=report.value("ticket_request").toString(),key=report.value("request_id").toString();
  const auto owner=report.value("miner_script").toString(),root=report.value("report_root").toString();
  if(!valid(physical)||!valid(key)||physical==key||keys.contains(key)||owner.isEmpty()||!valid(root))return false;
  keys.insert(key);
  qsizetype li=-1,ai=-1;
  for(qsizetype j=0;j<leases.size();++j){
   const auto lease=leases.at(j).toObject();
   if(lease.value("request")!=physical||lease.value("miner_script")!=owner||lease.value("report_root")!=root)continue;
   // One ticket can settle twice, with and without its Gold (2490 at 635 and 636, 21 Dec 2026): each report keeps the
   // row of its own block, and the page stays readable.
   if(lease.contains("settlement_height")&&lease.value("settlement_height")!=report.value("height"))continue;
   if(li>=0||lease.contains("audit_request"))return false;
   li=j;
  }
  for(qsizetype j=0;j<audits.size();++j){
   if(audits.at(j).toObject().value("request_id")!=key)continue;
   if(ai>=0)return false;
   ai=j;
  }
  if(li<0||ai<0)return false;
  auto lease=leases.at(li).toObject(),audit=audits.at(ai).toObject();
  if(audit.value("ticket_request")!=physical||audit.value("audited")!=true||
     (audit.contains("miner_script")&&audit.value("miner_script")!=owner)||
     (audit.contains("report_root")&&audit.value("report_root")!=root)||
     (audit.contains("certified_owner")&&audit.value("certified_owner")!=owner)||
     (audit.contains("certified_report")&&audit.value("certified_report")!=root))return false;
  const auto display=exact==physical?physical:key;
  lease.insert("request",display);
  lease.insert("ticket_request",physical);
  report.insert("request_id",display);
  audit.insert("request_id",display);
  audit.insert("miner_script",owner);
  audit.insert("report_root",root);
  lease.insert("audit_request",key);
  report.insert("audit_request",key);
  audit.insert("audit_request",key);
  leases.replace(li,lease);
  reports.replace(i,report);
  audits.replace(ai,audit);
 }
 if(!keys.isEmpty()){
  state.insert("leases",leases);
  view.insert("state",state);
  view.insert("reports",reports);
  view.insert("audits",audits);
 }
 return true;
}
inline QString validatePublicWorkSnapshot(const QJsonObject& view,const QString& genesis,const QString& kind,int offset,int limit,const QString& request={}){
 static const QRegularExpression hash("^[0-9a-f]{64}$");
 const auto canonical=[&](const QJsonValue& v){return v.isString()&&hash.match(v.toString()).hasMatch()&&v.toString()!=QString(64,'0');};
 const auto integer=[](const QJsonValue& value,qint64 minimum,qint64 maximum){const auto n=value.toInteger(-1);return value.isDouble()&&n>=minimum&&n<=maximum&&value.toDouble()==double(n);};
 const bool series=kind=="ticket_series";
 if(kind!="tickets"&&kind!="audits"&&!series)return "Unsupported work view";
 if(view.value("schema")!="PGN_WORK_VIEW_V1"||view.value("kind")!=kind||view.value("offset").toInteger(-1)!=offset||view.value("limit").toInteger(-1)!=limit||offset<0||limit<1||limit>(series?2048:100))return "Work view identity or page bound changed";
 if((request.isEmpty()&&view.contains("request_id"))||(!request.isEmpty()&&view.value("request_id")!=request))return "Work request identity changed";
 const auto state=view.value("state").toObject();if(state.value("genesis")!=genesis||!canonical(state.value("bestblockhash"))||!integer(state.value("height"),0,2147483647))return "Work view chain anchor invalid";
 if(state.contains("ticket_page_revision")){
  const auto revision=state.value("ticket_page_revision").toString();
  if(revision.size()!=64||!hash.match(revision).hasMatch())return "Invalid ticket page revision";
  }
 if(series){
  const qint64 high=state.value("height").toInteger()-offset;
  const auto blocks=view.value("blocks");
  if(!request.isEmpty()||high<0||!blocks.isArray()||blocks.toArray().size()!=qMin<qint64>(high,limit)||
     !canonical(view.value("previous"))||(high<=limit&&view.value("previous")!=genesis))
   return "Incomplete ticket series";
  for(const auto& item:blocks.toArray()){
   const auto pair=item.toArray();
   if(pair.size()!=2||!integer(pair.at(0),1,4294967295LL)||!integer(pair.at(1),0,2147483647))
    return "Invalid ticket series point";
  }
  return {};
 }
 if(!state.value("leases").isArray()||!view.value("reports").isArray()||!view.value("audits").isArray())return "Work view arrays unavailable";
 const auto leases=state.value("leases").toArray(),reports=view.value("reports").toArray(),audits=view.value("audits").toArray();if(leases.size()>100||reports.size()>limit||audits.size()>limit)return "Work view exceeds page bounds";
 const auto accepts=[&](const QJsonValue& id){return canonical(id)&&(request.isEmpty()||id.toString()==request);};
 QSet<QString> leaseIds,reportIds,auditIds;
 for(const auto& value:leases){const auto row=value.toObject();const auto id=row.value("request");if(!accepts(id)||leaseIds.contains(id.toString()))return "Lease request identity invalid";leaseIds.insert(id.toString());}
 for(const auto& value:reports){const auto row=value.toObject();const auto id=row.value("request_id");
  const bool pending=row.value("source")=="gateway_pending";
  const bool located=pending?(!row.contains("block")&&!row.contains("height")&&row.value("scientific_accepted")==false):
      (canonical(row.value("block"))&&integer(row.value("height"),0,state.value("height").toInteger()));
  if(!accepts(id)||reportIds.contains(id.toString())||!canonical(row.value("report_root"))||!located)return "Report identity or anchor invalid";reportIds.insert(id.toString());}
 for(const auto& value:audits){const auto row=value.toObject();const auto id=row.value("request_id");if(!accepts(id)||!reportIds.contains(id.toString())||auditIds.contains(id.toString())||!row.value("jobs").isArray()||row.value("jobs").toArray().size()>2)return "Audit report binding invalid";auditIds.insert(id.toString());QSet<int> auditSlots;for(const auto& item:row.value("jobs").toArray()){const auto job=item.toObject();if(!integer(job.value("slot"),0,1)||auditSlots.contains(job.value("slot").toInt())||!integer(job.value("issued"),0,state.value("height").toInteger()))return "Audit slot or issue height invalid";auditSlots.insert(job.value("slot").toInt());}}
 if(QJsonDocument(view).toJson(QJsonDocument::Compact).size()>524288)return "Work view exceeds byte budget";
 return {};
}
}
