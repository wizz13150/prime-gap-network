#include "science/mining_scope_archive.h"
#include <QCoreApplication>
#include <QTemporaryDir>
#include <iostream>
#include <stdexcept>
using pgn::science::MiningScopeArchive;
static int checks;
void require(bool value){++checks;if(!value)throw std::runtime_error("check "+std::to_string(checks));}
QJsonObject frame(int sequence,int positions,int n,double target=32,int minimum=954){
 QJsonObject stats{{"count_total",n},{"at_or_above_target",0},{"statistics_target",target},{"threshold_counts",QJsonObject{{QString::number(minimum),n},{"1000",n}}},{"merit_band_counts",QJsonObject{{"21",n}}}};
 QJsonObject row{{"gap",1000},{"lower_prime",QString::number(100000+sequence)},{"upper_prime",QString::number(101000+sequence)},{"merit","21.1"}};
 return {{"stream_id","source"},{"ticket_id",QString(63,'0')+QString::number(sequence)},{"positions",QString::number(positions)},{"local_sequence",sequence},{"target_merit",target},{"scopes",QJsonObject{{"ticket",QJsonObject{{"statistics",stats},{"best",QJsonArray{row}},{"recent",QJsonArray{row}}}}}}};
}
qint64 total(const MiningScopeArchive& a){return a.scope().value("statistics").toObject().value("count_total").toVariant().toLongLong();}
int main(int argc,char** argv){QCoreApplication app(argc,argv);QTemporaryDir dir;require(dir.isValid());const auto file=dir.path()+"/archive.json";
 {MiningScopeArchive a(file);require(a.observe(frame(1,10,3)));require(a.observe(frame(1,10,3)));require(total(a)==3);require(a.observe(frame(1,20,7)));require(total(a)==7);require(a.observe(frame(2,10,2)));require(total(a)==9);require(a.scope().value("ticket_count").toString()=="2");a.flush();MiningScopeArchive locked(file);require(!locked.error().isEmpty());require(QFileInfo(file).size()<32768);}
 {MiningScopeArchive a(file);require(a.error().isEmpty());require(total(a)==9);require(a.observe(frame(2,10,2)));require(total(a)==9);require(a.observe(frame(3,10,1,29,960)));require(total(a)==10);require(a.scope().value("statistics").toObject().value("mixed_targets").toBool());require(!a.scope().value("statistics").toObject().value("threshold_counts").toObject().contains("954"));require(!a.observe(frame(1,10,3)));require(total(a)==10);require(a.observe(frame(3,20,4,29,960)));require(total(a)==13);require(a.error().isEmpty());auto invalid=frame(4,30,3);auto scopes=invalid.value("scopes").toObject(),ticket=scopes.value("ticket").toObject(),stats=ticket.value("statistics").toObject();stats.insert("count_total",-1);ticket.insert("statistics",stats);scopes.insert("ticket",ticket);invalid.insert("scopes",scopes);require(!a.observe(invalid));require(total(a)==13);require(a.observe(frame(3,20,4,29,960)));require(total(a)==13);}
 {QFile out(dir.path()+"/large.json");require(out.open(QIODevice::WriteOnly));out.write(QByteArray(2*1024*1024+1,' '));out.close();MiningScopeArchive a(out.fileName());require(!a.error().isEmpty());require(!a.observe(frame(1,1,1)));require(QFileInfo(out).size()==2*1024*1024+1);}
 {MiningScopeArchive a;auto f=frame(1,0,3);f.insert("tests","30");f.insert("compute_epoch","p1");f.insert("compute_time_ns","0");require(a.observe(f));f=frame(1,100,10);f.insert("tests","100");f.insert("compute_epoch","p1");f.insert("compute_time_ns","10000000000");f.insert("phase","Report ready");auto sc=f.value("scopes").toObject(),t=sc.value("ticket").toObject(),st=t.value("statistics").toObject();st.insert("at_or_above_target",2);st.insert("merit_band_counts",QJsonObject{{"21",8}});t.insert("statistics",st);sc.insert("ticket",t);f.insert("scopes",sc);require(a.observe(f));require(a.scope().value("active_time_ns").toString()=="10000000000");require(a.scope().value("observed_golds").toString()=="2");require(a.scope().value("completed_tickets").toString()=="1");require(a.scope().value("positions").toString()=="100");f.insert("compute_epoch","p2");f.insert("compute_time_ns","0");require(a.observe(f));f.insert("compute_time_ns","1000000000");require(a.observe(f));require(a.scope().value("active_time_ns").toString()=="11000000000");require(a.scope().value("observed_golds").toString()=="2");}
 {
  const auto path=dir.path()+"/search-only.json";MiningScopeArchive a(path);
  auto search=frame(1,10,3);search.insert("work_role","search");require(a.observe(search));a.flush();
  QFile beforeFile(path);require(beforeFile.open(QIODevice::ReadOnly));const auto beforeBytes=beforeFile.readAll();beforeFile.close();const auto before=a.scope();
  auto audit=frame(99,10000,999);audit.insert("work_role","audit");audit.insert("phase","Report ready");audit.insert("ticket_id","other-miner-audit");
  require(!a.observe(audit));require(a.scope()==before&&a.error().isEmpty());a.flush();
  QFile afterFile(path);require(afterFile.open(QIODevice::ReadOnly));require(afterFile.readAll()==beforeBytes);afterFile.close();
  auto future=frame(2,10,7);future.insert("work_role","unrecognized");require(!a.observe(future));require(a.scope()==before&&!a.error().isEmpty());
  search=frame(2,10,2);search.insert("work_role","search");require(a.observe(search));require(a.error().isEmpty()&&total(a)==5&&a.scope().value("ticket_count").toString()=="2");
 }
 {
  const auto path=dir.path()+"/measured-search.json";
  const auto sample=[](int ticket,int positions,quint64 ns,const QString& epoch,bool done,double target=27.5){
   auto value=frame(ticket,positions,5,target);value.insert("work_role","search");value.insert("compute_time_ns",QString::number(ns));value.insert("compute_epoch",epoch);
   auto scopes=value.value("scopes").toObject(),data=scopes.value("ticket").toObject(),stats=data.value("statistics").toObject();
   stats.insert("at_or_above_target",1);stats.insert("merit_band_counts",QJsonObject{});stats.insert("merit_band_counts",QJsonObject{{"21",4}});
   stats.insert("rosette_counts",QJsonObject{{"gold",1},{"silver",1},{"bronze",1},{"rust",1},{"ordinary",1}});
   data.insert("statistics",stats);scopes.insert("ticket",data);value.insert("scopes",scopes);
   if(done){value.insert("phase","Report ready");if(epoch!="after-restart")value.insert("completed_search_timing",QJsonObject{{"schema","PGN_COMPLETE_SEARCH_TIMING_V1"},{"ticket_id",value.value("ticket_id")},{"active_time_ns",QString::number(ns)}});}return value;
  };
  {
   MiningScopeArchive a(path);require(a.observe(sample(1,0,0,"epoch1",false)));
   require(a.observe(sample(1,100,30'000'000'000ULL,"epoch1",true)));
   require(a.currentScope().value("completed_timed_tickets")=="1");require(a.currentScope().value("completed_compute_time_ns")=="30000000000");
   require(a.observe(sample(1,100,50'000'000'000ULL,"epoch1",true)));
   require(a.currentScope().value("completed_compute_time_ns")=="30000000000");
   require(a.observe(sample(1,100,50'000'000'000ULL,"epoch1",true)));
   require(a.scope().value("completed_timed_tickets")=="1");a.flush();
  }
  {
   MiningScopeArchive a(path);require(a.error().isEmpty());require(a.currentScope().value("completed_compute_time_ns")=="30000000000");
   require(a.observe(sample(2,0,0,"epoch2",false,29.3)));require(a.observe(sample(2,100,10'000'000'000ULL,"epoch2",true,29.3)));
   const auto all=a.scope();require(all.value("completed_timed_tickets")=="2");require(all.value("completed_compute_time_ns")=="40000000000");
   const auto stats=all.value("statistics").toObject();require(stats.value("mixed_targets").toBool());
   const auto medals=stats.value("rosette_counts").toObject();for(const auto* key:{"gold","silver","bronze","rust","ordinary"})require(medals.value(key)=="2");
   auto invalid=sample(2,100,11'000'000'000ULL,"epoch2",true,29.3);auto scopes=invalid.value("scopes").toObject(),data=scopes.value("ticket").toObject(),bad=data.value("statistics").toObject();
   auto wrong=bad.value("rosette_counts").toObject();wrong.insert("silver",99);bad.insert("rosette_counts",wrong);data.insert("statistics",bad);scopes.insert("ticket",data);invalid.insert("scopes",scopes);
   require(!a.observe(invalid));require(a.scope()==all);
  }
  {
   MiningScopeArchive a;require(a.observe(sample(1,50,3'000'000'000ULL,"partial",false)));require(a.observe(sample(1,100,10'000'000'000ULL,"partial",true)));
   require(a.scope().value("completed_timed_tickets")=="1");require(a.scope().value("completed_compute_time_ns")=="10000000000");
  }
  {
   MiningScopeArchive a;require(a.observe(sample(1,0,0,"before-restart",false)));require(a.observe(sample(1,50,5'000'000'000ULL,"before-restart",false)));
   require(a.observe(sample(1,100,1'000'000'000ULL,"after-restart",true)));require(a.scope().value("completed_timed_tickets")=="0");
  }
  {
   MiningScopeArchive a;require(a.observe(frame(1,10,5)));require(a.observe(sample(2,0,0,"new-version",false)));
   require(a.scope().value("statistics").toObject().value("rosette_counts").isNull());
  }
 }
 // More Golds than the 100 rows of the lists (Robert, 23 Dec 2026): the counter is shown, not the length of the list.
 for(const int golds:{40,150}){
  MiningScopeArchive a({},false,true);
  for(int i=1;i<=golds;++i){
   auto f=frame(i,10,1);f.insert("ticket_id",QString::number(i).rightJustified(64,'0'));auto scopes=f.value("scopes").toObject();auto ticket=scopes.value("ticket").toObject();
   auto stats=ticket.value("statistics").toObject();stats.insert("at_or_above_target",1);stats.insert("merit_band_counts",QJsonObject{});
   auto row=ticket.value("best").toArray().first().toObject();row.insert("merit","32.5");row.insert("target_merit",32.0);
   ticket.insert("statistics",stats);ticket.insert("best",QJsonArray{row});ticket.insert("recent",QJsonArray{row});scopes.insert("ticket",ticket);f.insert("scopes",scopes);require(a.observe(f));
  }
  const auto seen=a.scope();require(seen.value("statistics").toObject().value("at_or_above_target").toVariant().toInt()==golds);
  require(seen.contains("distinct_gold_discoveries")==(golds<100));
 }
 // A full list whose last row is no Gold proves nothing by itself: near a smaller prime a shorter gap can be one, and
 // targets that changed say nothing of the rows left out. A last row too short for any Gold still gives the exact count.
 for(const int kind:{0,1,2}){
  MiningScopeArchive a({},false,true);const int gap=kind==2?1000:1330;
  for(int i=1;i<=150;++i){
   const double target=kind==1&&i>100?27.:28.5;auto f=frame(i,10,1,target);f.insert("ticket_id",QString::number(i).rightJustified(64,'0'));auto scopes=f.value("scopes").toObject();auto ticket=scopes.value("ticket").toObject();
   const bool gold=i<=40;
   auto stats=ticket.value("statistics").toObject();stats.insert("statistics_target",target);stats.insert("at_or_above_target",gold?1:0);stats.insert("merit_band_counts",gold?QJsonObject{}:QJsonObject{{"21",1}});
   auto row=ticket.value("best").toArray().first().toObject();row.insert("lower_prime",QString("1480000000000000%1").arg(i,5,10,QChar('0')));
   row.insert("gap",gold?1400:gap);row.insert("merit",gold?"30.1":"28.4");row.insert("target_merit",target);
   ticket.insert("statistics",stats);ticket.insert("best",QJsonArray{row});ticket.insert("recent",QJsonArray{row});scopes.insert("ticket",ticket);f.insert("scopes",scopes);require(a.observe(f));
  }
  const auto seen=a.scope();require(seen.value("best").toArray().size()==100);
  require(seen.contains("distinct_gold_discoveries")==(kind==2));
  if(kind==2)require(seen.value("distinct_gold_discoveries")=="40");
 }
 // Two cards mine at once (26 Dec 2026): each goes on where it was when it is looked at again, and all time counts both.
 {
  QTemporaryDir folder;const auto file=folder.filePath("two-cards.json");
  const auto of=[](const char* card,const char* stream,int ticket,int sequence,int positions,int count){
   auto f=frame(ticket,positions,count);f.insert("source_device",card);f.insert("stream_id",stream);f.insert("local_sequence",sequence);return f;};
  const auto total=[](const MiningScopeArchive& a){return a.scope().value("statistics").toObject().value("count_total").toVariant().toInt();};
  {
   MiningScopeArchive a(file);
   require(a.observe(of("GPU-a","a1",1,1,10,3)));require(a.observe(of("GPU-b","b1",2,1,20,5)));require(total(a)==8);
   require(!a.retiredSource("a1")&&a.observe(of("GPU-a","a1",1,2,30,4)));require(total(a)==9);
   require(a.currentSource(of("GPU-a","a1",1,2,30,4))&&!a.currentSource(of("GPU-b","b1",2,1,20,5)));
   require(a.observe(of("GPU-b","b1",2,2,40,6)));require(total(a)==10);
   require(a.currentScope().value("observed_positions")=="20");
  }
  {  // Horizon opened again: the same tickets go on, nothing counts twice.
   MiningScopeArchive a(file);require(total(a)==10);
   require(a.observe(of("GPU-a","a2",1,1,50,7)));require(total(a)==13&&a.retiredSource("a1")&&!a.retiredSource("b1"));
   require(!a.observe(of("GPU-a","a1",1,3,60,8)));require(total(a)==13);
   require(a.observe(of("GPU-b","b2",3,1,1,1)));require(total(a)==14);
  }
  // More cards than places: the oldest enters all time, none is lost.
  MiningScopeArchive many;for(int i=1;i<=20;++i){
   auto f=of(qPrintable(QString("GPU-%1").arg(i)),qPrintable(QString("s%1").arg(i)),1,1,10,2);f.insert("ticket_id",QString::number(i).rightJustified(64,'0'));require(many.observe(f));
  }
  require(total(many)==40);
 }
 {  // A file of the versions before: its ticket goes on with its card, whichever card speaks first.
  QTemporaryDir folder;const auto file=folder.filePath("before.json");
  const auto total=[](const MiningScopeArchive& a){return a.scope().value("statistics").toObject().value("count_total").toVariant().toInt();};
  {MiningScopeArchive a(file);require(a.observe(frame(1,10,3)));}
  MiningScopeArchive a(file);auto other=frame(2,10,5),same=frame(1,20,4);
  other.insert("source_device","GPU-b");other.insert("stream_id","b");same.insert("source_device","GPU-a");same.insert("stream_id","a");
  require(a.observe(other));require(total(a)==8);require(a.observe(same));require(total(a)==9&&a.retiredSource("source"));
 }
 std::cout<<"PASS "<<checks<<" compact archive checks\n";
}
