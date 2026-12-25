#include "ui/mining_session_summary.h"
#include "ui/audit_activity_presentation.h"
#include <QApplication>
#include <QImage>
#include <QStandardPaths>
#include <iostream>
#include <limits>
#include <source_location>
#include <stdexcept>
int main(int argc,char** argv){
 QApplication app(argc,argv);QStandardPaths::setTestModeEnabled(true);int checks=0;const auto need=[&](bool b,std::source_location where=std::source_location::current()){++checks;if(!b)throw std::runtime_error("network summary check "+std::to_string(checks)+" at line "+std::to_string(where.line()));};
 try{
  const QString genesis(64,'a'),hash(64,'b');
  QJsonObject point{{"hash",hash},{"height",42},{"time",1000000},{"window_seconds",600},{"reported_positions","600000000000000"},{"audited_positions","10000"},{"merit_target_q16",29*65536}};
  QJsonObject metrics{{"schema","PGN_NETWORK_METRICS_V1"},{"genesis",genesis},{"bestblockhash",hash},{"height",42},{"median_time_past",1000000},
   {"rate_scope","reported_search_positions_per_chain_second_excludes_audits"},{"audit_validation_scope","historical_reports_qualified_at_snapshot_tip"},
   {"audit_enabled_operators",3},{"reporting_operators_in_window",2},{"audit_queue",QJsonObject{{"awaiting",4},{"awaiting_seed",1},{"assigned",2},{"committed",2}}},{"points",QJsonArray{point}}};
  using pgn::ui::networkMiningCoreSummary;const auto ready=networkMiningCoreSummary(metrics,genesis);need(ready.value("available").toBool());const auto rows=ready.value("rows").toArray();need(rows.size()==5);need(rows[0].toObject().value("label")=="All-time miners"&&rows[0].toObject().value("value")=="—");need(rows[1].toObject().value("value")=="2");need(rows[2].toObject().value("label")=="Network power"&&rows[2].toObject().value("value")=="no reading");need(rows[3].toObject().value("value")=="29.0");need(rows[4].toObject().value("value")=="4");need(rows[4].toObject().value("label")=="Audits available");
  {
   auto m=metrics;
   const auto row=[&]{return networkMiningCoreSummary(m,genesis).value("rows").toArray()[4].toObject();};
   m.insert("gateway_audit_backlog",QJsonValue::Null);
   need(row().value("label")=="Reports pending");
   need(row().value("value")=="—");
   QJsonObject backlog{{"scope","gateway_signed_reports"},{"checked",80},{"unsettled",71},{"pending_audits",142},{"complete",true}};
   m.insert("gateway_audit_backlog",backlog);need(row().value("value")=="71");
   const QJsonObject activity{{"gateway_audit_backlog",backlog},{"live_audits",QJsonObject{}}};
   need(pgn::ui::auditActivityHeadline(activity)=="Reports pending · 71 · — audits available · 0 in progress");
   const auto reportRow=networkMiningCoreSummary(m,genesis).value("rows").toArray().last().toObject();
   need(reportRow.value("label")=="Audits available"&&reportRow.value("value")=="—");
   {
    // Available is what the nodes say, never twice the reports.
    auto open=m,counted=backlog;counted.insert("available_audits",17);counted.insert("occupied_audits",125);open.insert("gateway_audit_backlog",counted);
    need(networkMiningCoreSummary(open,genesis).value("rows").toArray().last().toObject().value("value")=="17");
    need(pgn::ui::auditActivityHeadline({{"gateway_audit_backlog",counted}})=="Reports pending · 71 · 17 audits available · 125 in progress");
    counted.insert("available_audits",143);open.insert("gateway_audit_backlog",counted);
    need(networkMiningCoreSummary(open,genesis).value("rows").toArray().last().toObject().value("value")=="—");
   }
   need(pgn::ui::auditActivityHeadline({{"gateway_audit_backlog",QJsonValue::Null}})=="Reports pending · — · — audits available");
   backlog.insert("checked",100);backlog.insert("unsettled",95);backlog.insert("complete",false);
   m.insert("gateway_audit_backlog",backlog);need(row().value("value")=="—");
   backlog.insert("checked",119);backlog.insert("unsettled",106);backlog.insert("complete",true);backlog.insert("pending_audits",212);
   m.insert("gateway_audit_backlog",backlog);need(row().value("value")=="106");
   backlog.insert("pending_audits",213);m.insert("gateway_audit_backlog",backlog);need(row().value("value")=="—");
   const auto miningRows=[&]{return networkMiningCoreSummary(m,genesis).value("rows").toArray();};
   need(miningRows()[1].toObject().value("value")=="—");
   need(miningRows()[2].toObject().value("value")=="no reading");
   QJsonObject observed{{"scope","gateway_signed_search_reports"},{"coverage_seconds",60},{"window_seconds",600},
       {"reports",4},{"reporting_miners",2},{"reported_positions","180000000000000"}};
   m.insert("gateway_recent_search",observed);
   need(miningRows()[1].toObject().value("value")=="2");
   need(miningRows()[2].toObject().value("value")=="no reading");
   need(networkMiningCoreSummary(m,genesis).value("window_seconds")==600);
   observed.insert("reporting_miners",5);
   m.insert("gateway_recent_search",observed);
   need(miningRows()[1].toObject().value("value")=="—");
   need(miningRows()[2].toObject().value("value")=="no reading");
   m.remove("gateway_recent_search");
   backlog.insert("pending_audits",212);
   observed.insert("reporting_miners",2);
   backlog.insert("gateway_recent_search",observed);
   m.insert("gateway_audit_backlog",backlog);
   const auto gatewayRows=miningRows();
   need(gatewayRows[1].toObject().value("value")=="2");
   need(gatewayRows[2].toObject().value("value")=="no reading");
   need(gatewayRows[4].toObject().value("value")=="106");
  }
  {auto m=metrics;m.insert("audit_queue",QJsonObject{{"awaiting",1},{"awaiting_seed",0},{"assigned",2},{"committed",1}});const auto pending=networkMiningCoreSummary(m,genesis).value("rows").toArray()[4].toObject();need(pending.value("value")=="1");
   const QJsonObject activity{{"totals",QJsonObject{{"active_jobs",3},{"active_reports",2}}},{"state",QJsonObject{{"height",42},{"bestblockhash",hash}}}};
   const auto text=pgn::ui::auditActivityHeadline(activity);need(text.contains("3 assigned/committed audit slots")&&text.contains("2 reports")&&!text.contains("block 42"));need(!text.contains("currently being processed"));need(pgn::ui::auditActivityExplanation(activity).contains(hash)&&pgn::ui::auditActivityExplanation(activity).contains("Technical ledger record: 42"));}
  {auto m=metrics,p=point;p.insert("reported_positions","600000000000001");p.insert("merit_target_q16",29*65536+137);m.insert("points",QJsonArray{p});const auto r=networkMiningCoreSummary(m,genesis).value("rows").toArray();need(r[3].toObject().value("value")=="29.0021");need(m.value("points").toArray()[0].toObject().value("reported_positions")=="600000000000001");}
  need(networkMiningCoreSummary(metrics,genesis,90000).value("available").toBool());need(!networkMiningCoreSummary(metrics,genesis,90001).value("available").toBool());need(!networkMiningCoreSummary(metrics,genesis,-1).value("available").toBool());need(!networkMiningCoreSummary(metrics,QString(64,'c')).value("available").toBool());need(!networkMiningCoreSummary(metrics,{}).value("available").toBool());
  const auto bad=[&](QJsonObject value){need(!networkMiningCoreSummary(value,genesis).value("available").toBool());};
  for(const auto& key:{"schema","bestblockhash","rate_scope","audit_validation_scope"}){auto m=metrics;m.insert(key,"wrong");bad(m);}
  for(const auto& key:{"height","median_time_past","audit_enabled_operators","reporting_operators_in_window"}){auto m=metrics;m.insert(key,-1);bad(m);m.insert(key,1.5);bad(m);}
  for(const auto& key:{"height","time","hash"}){auto m=metrics,p=point;p.insert(key,QJsonValue{});m.insert("points",QJsonArray{p});bad(m);}
  for(const auto& key:{"reported_positions","audited_positions"}){auto m=metrics,p=point;p.insert(key,"01");m.insert("points",QJsonArray{p});bad(m);}
  {auto m=metrics,p=point;p.insert("audited_positions","600000000000001");m.insert("points",QJsonArray{p});bad(m);}
  for(const auto& key:{"window_seconds","merit_target_q16"}){auto m=metrics,p=point;p.insert(key,0);m.insert("points",QJsonArray{p});bad(m);}
  {auto m=metrics,q=m.value("audit_queue").toObject();q.insert("assigned",.5);m.insert("audit_queue",q);bad(m);}
  {auto m=metrics;QJsonArray points;for(int i=0;i<257;++i)points.append(point);m.insert("points",points);bad(m);}
  pgn::ui::MiningSessionSummary widget;widget.resize(300,560);QJsonObject context{{"genesis",genesis},{"source_stale",true},{"phase","Paused"}};widget.present({}, {},context);widget.presentNetworkMetrics(metrics,genesis);widget.show();app.processEvents();QImage image(widget.size(),QImage::Format_ARGB32);widget.render(&image);need(widget.property("pgn_network_summary_available").toBool());
  context.insert("phase","Starting");widget.present({}, {},context);widget.render(&image);need(widget.property("pgn_network_summary_available").toBool());
  context.insert("genesis",QString(64,'c'));widget.present({}, {},context);widget.render(&image);need(!widget.property("pgn_network_summary_available").toBool());
  context.insert("genesis",genesis);widget.present({}, {},context);widget.presentNetworkMetrics({},genesis);widget.render(&image);need(!widget.property("pgn_network_summary_available").toBool());
  widget.presentNetworkMetrics(metrics,genesis);widget.render(&image);need(widget.property("pgn_network_summary_available").toBool());
  context.remove("genesis");widget.present({}, {},context);widget.render(&image);need(widget.property("pgn_network_summary_available").toBool());
  std::cout<<"PASS "<<checks<<" coherent Core summary checks; paused/stale mining independent, own freshness clock, wrong chain/tip/count/volume/error refused; no RPC or mining\n";return 0;
 }catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
}
