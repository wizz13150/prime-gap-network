// Fake Core RPC only: no Core, network, wallet or chain folder.
#include "wallet/refused_branch_guard.h"
#include "wallet/stranded_fork_guard.h"
#include <QCoreApplication>
#include <QFile>
#include <QTemporaryDir>
#include <iostream>
#include <stdexcept>
namespace {
using pgn::wallet::GoldTenthsCheckpoint;
using pgn::wallet::StrandedForkGuard;
unsigned assertions{};
void need(bool value,const char* message){++assertions;if(!value)throw std::runtime_error(message);}
const QString Real=GoldTenthsCheckpoint.hash;
const QString Gold=GoldTenthsCheckpoint.genesis;
const QString Fork="dc7fa27f"+QString(56,'1');
struct FakeCore {
 QString at232;          // empty: no block 232
 QString getblockhashError;
 QString invalidateError;
 QStringList calls;
 QStringList invalidated;
 QStringList reconsidered;
 bool failedAbove{};     // Core marked the network's 232 failed (a branch above 231 is "invalid")
 QString chaintipsError;
 StrandedForkGuard::Rpc rpc(){
  return [this](const QString& method,const QJsonArray& params,int timeoutMs,StrandedForkGuard::Reply reply){
   calls.append(method);
   if(method=="getblockhash"){
    need(params==QJsonArray{232}&&timeoutMs>0&&timeoutMs<=3000,"getblockhash before Ready may wait more than 3 s");
    if(!getblockhashError.isEmpty()){reply({},getblockhashError);return;}
    if(at232.isEmpty()){reply({},"Block height out of range");return;}
    reply(at232,{});return;
   }
   if(method=="invalidateblock"){
    need(params.size()==1&&timeoutMs>=60000,"wrong invalidateblock request");
    invalidated.append(params[0].toString());
    if(at232==params[0].toString())at232.clear(); // tip falls back to 231
    reply({},invalidateError);return;
   }
   if(method=="getchaintips"){
    need(params.isEmpty()&&timeoutMs>0&&timeoutMs<=3000,"getchaintips before Ready may wait more than 3 s");
    if(!chaintipsError.isEmpty()){reply({},chaintipsError);return;}
    QJsonArray tips{QJsonObject{{"height",231},{"hash",QString(64,'8')},{"branchlen",0},{"status","active"}}};
    if(failedAbove)tips.append(QJsonObject{{"height",232},{"hash",Real},{"branchlen",1},{"status","invalid"}});
    reply(tips,{});return;
   }
   if(method=="reconsiderblock"){
    need(params==QJsonArray{Real}&&timeoutMs>=60000,"reconsiderblock must name the network block 232 only");
    reconsidered.append(params[0].toString());failedAbove=false;at232=Real;
    reply({},{});return;
   }
   need(false,"unexpected RPC");
  };
 }
};
struct Run {bool done{};QStringList log;};
Run check(StrandedForkGuard& guard,const QString& genesis,qint64 height,FakeCore& core){
 Run run;
 guard.check(genesis,height,core.rpc(),[&](const QString& text){run.log.append(text);},[&]{need(!run.done,"done called twice");run.done=true;});
 need(run.done,"done was not called");
 return run;
}
void cases(){
 {  // Real chain: block 232 is the network's. No action, settled.
  QTemporaryDir dir;StrandedForkGuard guard(dir.path());FakeCore core;core.at232=Real;
  check(guard,Gold,260,core);
  need(core.calls==QStringList{"getblockhash"}&&core.invalidated.isEmpty()&&guard.settled(),"real chain was touched");
  check(guard,Gold,261,core);
  need(core.calls.size()==1,"settled guard kept asking");
  need(!QFile::exists(dir.path()+"/"+StrandedForkGuard::MarkerName),"real chain wrote a marker");
 }
 {  // Upper-case reply from Core is still the network block.
  QTemporaryDir dir;StrandedForkGuard guard(dir.path());FakeCore core;core.at232=Real.toUpper();
  check(guard,Gold,240,core);need(core.invalidated.isEmpty(),"case changed the verdict");
 }
 {  // Other genesis: not one RPC.
  QTemporaryDir dir;StrandedForkGuard guard(dir.path());FakeCore core;core.at232=Fork;
  check(guard,QString(64,'b'),300,core);
  need(core.calls.isEmpty()&&guard.settled(),"another genesis was inspected");
 }
 {  // Tip below 232, then 232 absent: nothing; later the network 232 arrives.
  QTemporaryDir dir;StrandedForkGuard guard(dir.path());FakeCore core;qint64 now=1000;
  guard.setClockForTest([&]{return now;});
  check(guard,Gold,230,core);need(core.calls.isEmpty()&&!guard.settled(),"tip below 231 was inspected");
  check(guard,Gold,231,core);need(core.calls==QStringList{"getchaintips"}&&core.reconsidered.isEmpty()&&!guard.settled(),
                                  "an ordinary node at 231 did more than read the chain tips");
  check(guard,Gold,231,core);need(core.calls.size()==1,"chain tips read again within 30 s");
  now+=StrandedForkGuard::RetryAfterErrorMs;core.calls.clear();
  check(guard,Gold,232,core);need(core.invalidated.isEmpty()&&!guard.settled(),"absent 232 caused an action");
  now+=StrandedForkGuard::RetryAfterErrorMs;
  core.getblockhashError="Core RPC read failed";check(guard,Gold,233,core);
  need(core.invalidated.isEmpty()&&!guard.settled(),"RPC error caused an action");
  now+=StrandedForkGuard::RetryAfterErrorMs;
  core.getblockhashError.clear();core.at232=Real;check(guard,Gold,233,core);need(guard.settled(),"network block not settled");
 }
 // (a) Core still loading (-28), transport cut, inspection timeout: no action,
 // done() at once, and no new read for 30 s so Ready is never held again.
 for(const QString error:{QString("Loading block index…"),QString("Core RPC read failed (2): Connection closed"),
                          QString("Core RPC inspection exceeded its total response time")}){
  QTemporaryDir dir;StrandedForkGuard guard(dir.path());FakeCore core;core.at232=Fork;core.getblockhashError=error;
  qint64 now=5000;guard.setClockForTest([&]{return now;});
  check(guard,Gold,260,core);
  need(core.calls==QStringList{"getblockhash"}&&core.invalidated.isEmpty()&&!guard.settled(),"failed read caused an action");
  for(int second=1;second<30;++second){now+=1000;check(guard,Gold,260,core);}
  need(core.calls.size()==1,"failed read was retried before 30 s (Ready held each second)");
  need(!QFile::exists(dir.path()+"/"+StrandedForkGuard::MarkerName),"failed read wrote a marker");
  now+=1000;core.getblockhashError.clear();core.at232=Real;check(guard,Gold,260,core);
  need(core.calls.size()==2&&guard.settled()&&core.invalidated.isEmpty(),"read after the pause did not settle the real chain");
 }
 {  // Fork more than 6 blocks above 232 (Core 1.0.29 started on it): one invalidateblock.
  QTemporaryDir dir;FakeCore core;core.at232=Fork;
  {
   StrandedForkGuard guard(dir.path());
   const auto run=check(guard,Gold,245,core);
   need(core.invalidated==QStringList{Fork},"fork 232 was not invalidated exactly once");
   need(run.log.size()==2&&run.log[0].contains(Fork)&&run.log[0].contains(Real),"fork action not logged clearly");
   need(guard.invalidated(Fork),"marker missing after invalidateblock");
   need(core.at232.isEmpty(),"fake tip did not fall back");
   check(guard,Gold,231,core);need(core.invalidated.size()==1,"second invalidateblock in the same run");
  }
  {  // Next Core start (new guard), Core somehow back on the same fork: never repeated.
   core.at232=Fork;StrandedForkGuard guard(dir.path());
   const auto run=check(guard,Gold,246,core);
   need(core.invalidated.size()==1&&guard.settled()&&run.log.size()==1&&run.log[0].contains("not repeated"),"invalidateblock repeated for the same hash");
  }
  {  // A different fork hash gets its own single attempt; failure is not retried.
   const QString other="ab"+QString(62,'2');core.at232=other;core.invalidateError="Block not found";
   StrandedForkGuard guard(dir.path());check(guard,Gold,250,core);
   need(core.invalidated.size()==2&&core.invalidated[1]==other,"new fork hash not handled once");
   StrandedForkGuard again(dir.path());check(again,Gold,251,core);
   need(core.invalidated.size()==2,"failed invalidateblock was retried");
  }
 }
 {  // Robert, 19 Dec 2026: back at 231, the network's 232 marked failed by Core 1.0.28: reconsidered once.
  QTemporaryDir dir;FakeCore core;core.failedAbove=true;
  {
   StrandedForkGuard guard(dir.path());
   const auto run=check(guard,Gold,231,core);
   need(core.reconsidered==QStringList{Real}&&core.invalidated.isEmpty(),"network block 232 not reconsidered exactly once");
   need(run.log.size()==2&&run.log[0].contains(Real)&&run.log[1].contains("reconsidered"),"reconsider not logged clearly");
   need(guard.reconsidered(Real)&&guard.settled(),"reconsider marker missing");
   check(guard,Gold,231,core);need(core.reconsidered.size()==1,"reconsidered twice in one run");
  }
  {  // Next Core start, still stuck somehow: never repeated; the fork marker of the same file is kept.
   core.failedAbove=true;core.calls.clear();StrandedForkGuard guard(dir.path());check(guard,Gold,231,core);
   need(core.reconsidered.size()==1&&core.calls.isEmpty()&&guard.settled(),"reconsiderblock repeated across starts");
  }
  {  // Chain tips unreadable: nothing, read again 30 s later.
   QTemporaryDir other;FakeCore failing;failing.failedAbove=true;failing.chaintipsError="Core RPC read failed";qint64 now=1000;
   StrandedForkGuard guard(other.path());guard.setClockForTest([&]{return now;});
   check(guard,Gold,231,failing);need(failing.reconsidered.isEmpty()&&!guard.settled(),"acted on an unreadable reply");
   failing.chaintipsError.clear();check(guard,Gold,231,failing);need(failing.calls.size()==1,"read again within 30 s");
   now+=StrandedForkGuard::RetryAfterErrorMs;check(guard,Gold,231,failing);need(failing.reconsidered.size()==1,"not reconsidered once readable");
  }
  {  // Fork first (invalidated), then the same file gets the reconsider entry: both kept.
   QTemporaryDir both;FakeCore forked;forked.at232=Fork;
   StrandedForkGuard guard(both.path());check(guard,Gold,237,forked);
   forked.failedAbove=true;check(guard,Gold,231,forked);
   need(forked.invalidated==QStringList{Fork}&&forked.reconsidered==QStringList{Real},"fork then reconsider not done once each");
   need(guard.invalidated(Fork)&&guard.reconsidered(Real),"one marker section lost the other");
  }
 }
 {  // Marker cannot be written: nothing is reconsidered.
  QTemporaryDir dir;StrandedForkGuard guard(dir.path()+"/missing/sub");FakeCore core;core.failedAbove=true;
  check(guard,Gold,231,core);need(core.reconsidered.isEmpty(),"reconsidered without a one-time marker");
 }
 {  // Malformed reply: nothing.
  QTemporaryDir dir;StrandedForkGuard guard(dir.path());FakeCore core;core.at232="not-a-hash";
  check(guard,Gold,240,core);need(core.invalidated.isEmpty()&&!guard.settled(),"malformed hash caused an action");
 }
 {  // Marker cannot be written: nothing is invalidated.
  QTemporaryDir dir;StrandedForkGuard guard(dir.path()+"/missing/sub");FakeCore core;core.at232=Fork;
  check(guard,Gold,240,core);need(core.invalidated.isEmpty(),"invalidated without a one-time marker");
 }
}
// A branch refused by a Core older than the 36 confirmations.
void refused(){
 using pgn::wallet::RefusedBranchGuard;
 const QString paid(64,'a'),later(64,'b'),core(64,'1'),nextCore(64,'2');
 struct Node {QJsonArray tips;QString error;QStringList calls,reconsidered;} node;
 const auto tip=[](qint64 height,const QString& hash,const char* status){return QJsonObject{{"height",height},{"hash",hash},{"status",status}};};
 const StrandedForkGuard::Rpc rpc=[&](const QString& method,const QJsonArray& params,int timeoutMs,StrandedForkGuard::Reply reply){
  node.calls.append(method);
  if(method=="getchaintips"){need(timeoutMs<=3000,"getchaintips before Ready may wait more than 3 s");reply(node.error.isEmpty()?QJsonValue(node.tips):QJsonValue(),node.error);return;}
  need(method=="reconsiderblock"&&params.size()==1&&timeoutMs>=60000,"unexpected RPC");
  node.reconsidered.append(params[0].toString());reply({},{});
 };
 const auto run=[&](RefusedBranchGuard& guard,qint64 height,const QString& genesis=Gold){
  int done=0;QStringList log;
  guard.check(genesis,height,rpc,[&](const QString& text){log.append(text);},[&]{++done;});
  need(done==1,"done not called exactly once");return log;
 };
 QTemporaryDir dir;
 {  // A computer up to date: one reading, nothing done. Its own old branches and what was refused before the change stay.
  node={{tip(1900,QString(64,'c'),"active"),tip(237,Fork,"invalid"),tip(1856,paid,"invalid"),tip(1901,later,"valid-fork")},{},{},{}};
  RefusedBranchGuard guard(dir.path(),core);run(guard,1900);run(guard,1900);
  need(node.calls==QStringList{"getchaintips"}&&guard.settled(),"a healthy Core was touched or read twice");
 }
 {  // Stuck at 1860: the highest branch that Core refuses, once.
  node={{tip(1860,QString(64,'c'),"active"),tip(1861,paid,"invalid")},{},{},{}};
  {RefusedBranchGuard guard(dir.path(),core);const auto log=run(guard,1860);
   need(node.reconsidered==QStringList{paid}&&log.size()==2&&log[0].contains(paid)&&log[1].contains("reconsidered"),"refused block not reconsidered once");}
  {RefusedBranchGuard guard(dir.path(),core);run(guard,1860);need(node.reconsidered.size()==1,"reconsidered again by the same Core");}
  node.tips.append(tip(1870,later,"invalid"));
  {RefusedBranchGuard guard(dir.path(),core);run(guard,1860);need(node.reconsidered==QStringList({paid,later}),"another refused branch was ignored");}
  {RefusedBranchGuard guard(dir.path(),nextCore);run(guard,1860);need(node.reconsidered.mid(2)==QStringList({later,paid}),"a later Core did not look again");}
 }
 {  // Computers left behind together mined past the block they refused: every refused branch once, the highest first.
  QTemporaryDir ahead;node={{tip(1890,QString(64,'c'),"active"),tip(1861,paid,"invalid"),tip(1870,later,"invalid"),tip(237,Fork,"invalid")},{},{},{}};
  RefusedBranchGuard guard(ahead.path(),core);const auto log=run(guard,1890);
  need(node.reconsidered==QStringList({later,paid})&&log.size()==4&&guard.settled(),"a refused branch below our height was left refused");
  RefusedBranchGuard again(ahead.path(),core);run(again,1890);need(node.reconsidered.size()==2,"reconsidered again below our height");
 }
 {  // Unreadable: nothing, and read again 30 s later. Another chain, or a refusal before the change: nothing.
  QTemporaryDir other;qint64 now=1000;node={{tip(1861,paid,"invalid")},"Core RPC read failed",{},{}};
  RefusedBranchGuard guard(other.path(),core);guard.setClockForTest([&]{return now;});
  run(guard,1860);need(!guard.settled()&&node.reconsidered.isEmpty(),"acted on an unreadable reply");
  node.error.clear();run(guard,1860);need(node.calls.size()==1,"read again within 30 s");
  now+=StrandedForkGuard::RetryAfterErrorMs;run(guard,1860);need(node.reconsidered.size()==1,"not reconsidered once readable");
  node={{tip(1861,paid,"invalid"),tip(1500,later,"invalid")},{},{},{}};
  RefusedBranchGuard foreign(other.path(),nextCore);run(foreign,1860,QString(64,'b'));need(node.calls.isEmpty(),"another chain was read");
  node.tips={tip(1500,later,"invalid")};
  RefusedBranchGuard early(other.path(),nextCore);run(early,1490);need(node.reconsidered.isEmpty(),"a refusal from before the change was lifted");
 }
 {  // No marker, no action.
  node={{tip(1861,paid,"invalid")},{},{},{}};RefusedBranchGuard guard(dir.path()+"/missing/sub",core);run(guard,1860);
  need(node.reconsidered.isEmpty(),"reconsidered without a one-time marker");
 }
}
}
int main(int argc,char** argv){
 QCoreApplication application(argc,argv);
 try{cases();refused();std::cout<<"PASS "<<assertions<<" stranded-fork assertions; fake Core RPC only\n";}
 catch(const std::exception& error){std::cerr<<"FAIL: "<<error.what()<<"\n";return 1;}
}
