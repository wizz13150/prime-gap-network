// Public inert fixtures only. No Core, wallet keys, GPU, or disk exhaustion.
#include "wallet/core_runtime.h"
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QJsonDocument>
#include <QSemaphore>
#include <QTemporaryDir>
#include <QThread>
#include <QTimer>
#include <atomic>
#include <iostream>
#include <memory>
#include <stdexcept>
#ifdef Q_OS_WIN
#include <windows.h>
#endif
namespace {
unsigned assertions{};
void need(bool value,const char* message){++assertions;if(!value)throw std::runtime_error(message);}
void write(const QString& path,const QByteArray& bytes,bool append=false){
 QDir().mkpath(QFileInfo(path).absolutePath());QFile file(path);
 need(file.open(append?QIODevice::WriteOnly|QIODevice::Append:QIODevice::WriteOnly|QIODevice::Truncate)&&file.write(bytes)==bytes.size(),"fixture write failed");
}
QByteArray read(const QString& path){QFile file(path);need(file.open(QIODevice::ReadOnly),"fixture read failed");return file.readAll();}
void settle(int milliseconds){QEventLoop loop;QTimer::singleShot(milliseconds,&loop,&QEventLoop::quit);loop.exec();}
using Policy=pgn::wallet::CoreRecoveryPolicy;
void policyCases(){
 static_assert(Policy::NativeFloor==50*1024*1024);
 static_assert(Policy::NativePeriodicFloor==100*1024*1024);
 static_assert(Policy::ResumeWater>Policy::LowWater);
 Policy p;const auto generation=p.explicitStart();
 need(p.diskExit(true,true,0),"known owned disk failure did not arm");
 need(!p.probe(5000,true,true,true,Policy::ResumeWater),"one high sample started Core");
 need(!p.probe(5000,true,true,true,Policy::ResumeWater),"duplicate sample counted");
 need(!p.probe(10000,false,true,true,Policy::ResumeWater),"unknown probe started Core");
 need(!p.probe(15000,true,true,true,-1),"unknown byte count started Core");
 need(!p.probe(20000,true,true,true,Policy::ResumeWater),"lost sample failed to reset high streak");
 need(!p.probe(25000,true,true,true,Policy::LowWater+1),"middle band started Core");
 need(!p.probe(30000,true,true,false,Policy::ResumeWater),"live/unknown owner started Core");
 need(!p.probe(35000,true,true,true,Policy::ResumeWater),"first stable sample started Core");
 need(!p.probe(40000,true,true,true,Policy::ResumeWater),"second stable sample started Core");
 need(p.probe(45000,true,true,true,Policy::ResumeWater)&&p.starts()==1,"third stable high sample did not authorize exactly one attempt");
 need(!p.probe(50000,true,true,true,Policy::ResumeWater),"launching state issued another attempt");
 p.suppress();need(!p.permits(generation)&&!p.diskExit(true,true,50000),"STOP did not revoke generation");
 need(!p.probe(60000,true,true,true,Policy::ResumeWater),"STOP was automatically reversed");
 for(const bool disk:{false,true}){
  Policy rejected;rejected.explicitStart();
  need(!rejected.diskExit(disk,false,0),"changed context armed recovery");
 }
 Policy unknown;unknown.explicitStart();need(!unknown.diskExit(false,true,0),"unknown crash armed recovery");
 need(unknown.crashExit(true,true,0)&&unknown.waiting(),"a node that vanished did not arm its own restart");
 Policy asked;asked.explicitStart();asked.suppress();need(!asked.crashExit(true,true,0),"a stop asked for was started again");
 Policy mount;mount.explicitStart();mount.diskExit(true,true,0);
 need(!mount.probe(5000,true,false,true,Policy::ResumeWater)&&mount.state()==Policy::State::Attention,"changed mount was not rejected");
 Policy budget;budget.explicitStart();qint64 now=0;
 for(unsigned attempt=0;attempt<Policy::MaximumStarts;++attempt){
  need(budget.diskExit(true,true,now),"known subsequent disk failure did not arm within budget");
  bool started=false;
  for(int n=0;n<15&&!started;++n){now+=5000;started=budget.probe(now,true,true,true,Policy::ResumeWater);}
  need(started&&budget.starts()==attempt+1,"bounded backoff did not make one attempt");
  budget.ready(now);now+=1000;
 }
 need(!budget.diskExit(true,true,now)&&budget.state()==Policy::State::Attention,"start budget did not stop a disk-full flap");
 Policy stable;stable.explicitStart();stable.diskExit(true,true,0);
 for(int n=1;n<=3;++n)stable.probe(n*5000,true,true,true,Policy::ResumeWater);
 stable.ready(20000);stable.ready(20000+Policy::StableReadyResetMs);
 need(stable.starts()==0,"stable healthy Core did not reset incident budget");
}
void evidenceCases(){
 const auto missing=pgn::wallet::coreRefusedDataDirectory;
 need(missing("startup\nError: Specified data directory \"D:/PGN data\" does not exist.\r\n"),"owned data directory refusal was lost");
 need(!missing("Cached text: Error: Specified data directory \"D:/PGN data\" does not exist.\n"),"quoted startup error was taken as a refusal");
 need(!missing("Error: Specified data directory \"D:/PGN data\""),"incomplete startup error was taken as a refusal");
 using Evidence=pgn::wallet::CoreFaultEvidence;
 using Database=pgn::wallet::CoreDatabaseFailure;
 const std::string corruption="2026-11-19T17:55:57Z [error] Fatal LevelDB error: Corruption: CURRENT points to a non-existent file\n";
 const std::string shutdown="2026-11-19T17:55:57Z Shutdown done\n";
 Evidence chain;
 chain.feed(corruption);
 chain.feed("2026-11-19T17:55:57Z Error opening coins database.\n");
 need(chain.databaseFailure()==Database::None,"A live or unconfirmed process was diagnosed as a completed database failure");
 chain.feed(shutdown,true);
 need(chain.databaseFailure()==Database::Chainstate&&!chain.knownDiskFull(),"Chainstate corruption was lost or treated as disk exhaustion");
 Evidence index;
 index.feed(corruption+"Error opening block database.\n"+shutdown,true);
 need(index.databaseFailure()==Database::BlockIndex,"Block index corruption was not classified");
 index.invalidate();
 need(index.databaseFailure()==Database::None,"Unbound or rotated log still supplied database evidence");
 Evidence timeout;
 timeout.feed("Core RPC read failed (4): Operation timed out\n"+shutdown,true);
 need(timeout.databaseFailure()==Database::None,"An RPC timeout was diagnosed as database corruption");
 Evidence healthy;
 healthy.feed(corruption+"Error opening coins database.\nBlock index and chainstate loaded\n"+shutdown,true);
 need(healthy.databaseFailure()==Database::None,"A successfully opened database retained a stale failure diagnosis");
 const std::string fatal="2026-11-11T20:25:14Z [error] Shutting down due to lack of disk space!\n";
 const std::string done="2026-11-11T20:25:16Z Shutdown done\n";
 Evidence split;split.feed(fatal.substr(0,31));split.feed(fatal.substr(31));
 need(!split.knownDiskFull(),"disk marker without clean shutdown accepted");split.feed(done,true);
 need(split.knownDiskFull(),"exact current Core disk/full shutdown witness rejected");
 Evidence vanished;vanished.feed("2026-12-24T09:12:00Z UpdateTip: new best\n",true);need(vanished.crashed(),"a log that stops short is not read as a crash");
 Evidence ended;ended.feed(done,true);need(!ended.crashed(),"a clean stop was read as a crash");
 Evidence cause;cause.feed(fatal,true);need(!cause.crashed(),"a known cause was read as a crash");
 Evidence quoted;quoted.feed("peer said: "+fatal+done,true);need(!quoted.knownDiskFull(),"quoted external log text became a cause");
 Evidence crashed;crashed.feed(fatal+"2026-11-11T20:25:15Z [error] A fatal internal error occurred, see debug.log for details: Corrupt database\n"+done,true);
 need(!crashed.knownDiskFull(),"structural fatal was hidden by an earlier disk marker");
 Evidence invalid;invalid.feed(fatal+done);invalid.invalidate();need(!invalid.knownDiskFull(),"rotated/truncated evidence remained usable");
 Evidence wrongOrder;wrongOrder.feed(done+fatal,true);need(!wrongOrder.knownDiskFull(),"old shutdown text completed a later cause");
 Evidence nativeFatal;nativeFatal.feed("[error] A fatal internal error occurred, see debug.log for details: Disk space is too low!\n"+done,true);
 need(nativeFatal.knownDiskFull(),"native validation DiskFull fatal witness rejected");
 // Exact lines of the 18 Dec 2026 22:50:33 startup (Core 1.0.29 on a 1.0.28 branch).
 const std::string recheck="2026-12-18T22:50:33Z [error] Native recheck at height 232: Gold proof\n"
  "2026-12-18T22:50:33Z [error] Native PGN database recheck held: native reconnect proof/history rejected\n";
 const std::string corrupted="2026-12-18T22:50:33Z Corrupted block database detected.\nPlease restart with -reindex or -reindex-chainstate to recover.\n";
 const std::string recheckDone="2026-12-18T22:50:33Z Shutdown in progress...\n2026-12-18T22:50:33Z Shutdown done\n";
 Evidence refused;refused.feed(recheck+corrupted);
 need(!refused.nativeRecheckRejected(),"recheck refusal accepted before Shutdown done");
 refused.feed(recheckDone,true);
 need(refused.nativeRecheckRejected()&&refused.databaseFailure()==Database::None&&!refused.knownDiskFull(),"exact recheck refusal was not recognized");
 Evidence noRecheck;noRecheck.feed(corrupted+recheckDone,true);
 need(!noRecheck.nativeRecheckRejected(),"Corrupted block database without the native recheck line was accepted");
 Evidence quotedRecheck;quotedRecheck.feed("peer said: "+recheck+"peer said: "+corrupted+recheckDone,true);
 need(!quotedRecheck.nativeRecheckRejected(),"quoted recheck text became a cause");
 Evidence leveldb;leveldb.feed(corruption+recheck+corrupted+recheckDone,true);
 need(!leveldb.nativeRecheckRejected(),"LevelDB corruption was taken as a recheck refusal");
 Evidence loaded;loaded.feed(recheck+corrupted+"2026-12-18T22:50:34Z Block index and chainstate loaded\n"+recheckDone,true);
 need(!loaded.nativeRecheckRejected(),"loaded chainstate kept a stale recheck refusal");
 Evidence fatalRecheck;fatalRecheck.feed(recheck+corrupted+"2026-12-18T22:50:33Z [error] A fatal internal error occurred, see debug.log for details: x\n"+recheckDone,true);
 need(!fatalRecheck.nativeRecheckRejected(),"another fatal error was hidden by a recheck refusal");
 Evidence lost;lost.feed(recheck+corrupted+recheckDone,true);lost.invalidate();
 need(!lost.nativeRecheckRejected(),"rotated log still supplied a recheck refusal");
}
}

namespace pgn::wallet {
struct CoreRuntimeRecoveryTest {
 struct Fixture {
  QTemporaryDir temporary;QString root,runtime,data,debug;CoreProfile profile;QByteArray receipt;
  explicit Fixture(QString genesis=QString(64,'b')){
   need(temporary.isValid(),"temporary fixture unavailable");root=temporary.path();runtime=root+"/data/testnet/ui-runtime";data=root+"/data/testnet/QA";
   QDir().mkpath(runtime);QDir().mkpath(data+"/testnet/blocks");debug=data+"/testnet/debug.log";write(debug,{});
   QFile executable(QCoreApplication::applicationFilePath());need(executable.open(QIODevice::ReadOnly),"cannot read inert test executable");
   QCryptographicHash hash(QCryptographicHash::Sha256);need(hash.addData(&executable),"cannot hash inert executable");
   const QJsonObject object{{"schema","pgn-core-deployment-2"},{"product","PGN Core"},{"chain","test"},{"frontend","daemon"},{"wallet","QA"},
    {"executable",QCoreApplication::applicationFilePath()},{"executable_sha256",QString::fromLatin1(hash.result().toHex())},
    {"genesis_hash",genesis},{"data_directory",data},{"rpc_port",30101},{"peer_port",30102}};
   profile=CoreProfile::fromJson(object);need(profile.validate(root).isEmpty(),"public fixture profile invalid");
   receipt=QJsonDocument(object).toJson(QJsonDocument::Compact);write(runtime+"/wallet-core.json",receipt);
   write(data+"/public-chain-marker","PUBLIC INERT CHAIN MARKER");
  }
 };
 static void logAndStorage(){
  Fixture f;CoreRuntime core(f.root,nullptr,true,f.runtime);core.profile_=f.profile;
  core.captureRecoveryBinding();need(core.recoveryBindingValid_,"standard local blocks/data layout not bound");
  auto sample=CoreRuntime::readRecoveryStorage(f.profile,f.runtime);
  need(sample.ready&&sample.layoutKnown&&core.recoveryBindingMatches(sample),"fresh local volume sample invalid");
  auto changed=sample;changed.blocksDevice+="other";need(!core.recoveryBindingMatches(changed),"wrong blocks volume accepted");
  changed=sample;changed.dataId+="replaced";need(!core.recoveryBindingMatches(changed),"changed data mount accepted");
  write(f.debug,"2026-11-11T20:25:14Z [error] Shutting down due to lack of disk space!\n2026-11-11T20:25:16Z Shutdown done\n",true);
  core.readRecoveryLog(true);need(core.faultEvidence_.knownDiskFull(),"fresh owned file witness not consumed");
  core.captureRecoveryBinding();core.readRecoveryLog(true);need(!core.faultEvidence_.knownDiskFull(),"old log marker reused after reattach baseline");
  write(f.debug,{});core.readRecoveryLog(true);need(!core.faultEvidence_.usable(),"truncated owned log not invalidated");
  core.captureRecoveryBinding();const auto replacement=f.debug+".new";write(replacement,"different file identity\n");
  need(QFile::rename(f.debug,f.debug+".old")&&QFile::rename(replacement,f.debug),"private log rotation failed");
  core.readRecoveryLog(true);need(!core.faultEvidence_.usable(),"rotated owned log not invalidated");
  write(f.data+"/pgn.conf","blocksdir=D:/unverified-custom-blocks\n");
  need(!CoreRuntime::readRecoveryStorage(f.profile,f.runtime).layoutKnown,"custom blocks volume was guessed");
  need(QFile::remove(f.data+"/pgn.conf"),"cannot remove private config fixture");
  write(f.data+"/pgn.conf","includeconf=unexamined.conf\n");
  need(!CoreRuntime::readRecoveryStorage(f.profile,f.runtime).layoutKnown,"indirect config was guessed");
  need(QFile::remove(f.data+"/pgn.conf"),"cannot remove private config fixture");
  write(f.data+"/testnet/settings.json","{\"blocksdir\":\"D:/unverified\"}");
  need(!CoreRuntime::readRecoveryStorage(f.profile,f.runtime).layoutKnown,"settings override was ignored");
  need(read(f.data+"/public-chain-marker")=="PUBLIC INERT CHAIN MARKER","recovery probe changed synthetic chain data");
 }
 static void firstOwnedLog(){
  Fixture f;CoreRuntime core(f.root,nullptr,true,f.runtime);core.profile_=f.profile;
  need(QFile::remove(f.debug),"cannot remove private log fixture");
  core.launching_=true;core.captureRecoveryBinding();
  write(f.debug,"2026-11-11T20:25:14Z [error] Shutting down due to lack of disk space!\n2026-11-11T20:25:16Z Shutdown done\n");
  core.readRecoveryLog(true);need(core.faultEvidence_.knownDiskFull(),"first owned run log was not bound");
  core.launching_=false;need(QFile::remove(f.debug),"cannot reset private log fixture");core.captureRecoveryBinding();
  write(f.debug,"2026-11-11T20:25:14Z [error] Shutting down due to lack of disk space!\n2026-11-11T20:25:16Z Shutdown done\n");
  core.readRecoveryLog(true);need(!core.faultEvidence_.knownDiskFull(),"unowned missing log was adopted");
 }
#ifdef Q_OS_WIN
 // The node dies without a word: started again if it had answered, left with its reason if it never did.
 static void vanishedNodeStartsAgain(bool served){
  Fixture f;
  CoreRuntime core(f.root,nullptr,true,f.runtime);
  CoreProfilePreparation prepared;
  prepared.profile=f.profile;prepared.digest=f.profile.executableSha256;
  core.preparationForTest_=[prepared]{return prepared;};
  write(f.data+"/inert-memory-once","1");write(f.data+"/inert-crash","1");
  auto until=[](const auto& observed,const char* reason){
   QElapsedTimer timer;timer.start();
   while(timer.elapsed()<8000&&!observed())settle(40);
   need(observed(),reason);
  };
  core.launch();
  until([&]{return core.processId()>0&&QFileInfo::exists(f.data+"/inert-starts.txt");},"private Core did not start");
  core.clock_.stop();core.connected_=core.served_=served;
  // It froze first: the last question had no answer. It served all the same.
  core.inspectFailed("getblockchaininfo",{{},"Core did not answer in time"});need(!core.connected_,"a failed reading keeps the link");
  write(f.data+"/inert-exit-now","1");
  until([&]{return !core.processAlive();},"private Core did not crash");
  core.recoveryClock_.stop();
  need(core.recovery_.waiting()==served,served?"a node that vanished stays stopped":"a node that never answered is started again and again");
  core.suspendRecoveryForMaintenance();
  settle(650);
 }
 static void memoryCrashRecovery(){
  Fixture f;
  CoreRuntime core(f.root,nullptr,true,f.runtime);
  CoreProfilePreparation prepared;
  prepared.profile=f.profile;prepared.digest=f.profile.executableSha256;
  core.preparationForTest_=[prepared]{return prepared;};
  write(f.data+"/inert-memory-once","1");
  auto until=[](const auto& observed,const char* reason){
   QElapsedTimer timer;timer.start();
   while(timer.elapsed()<8000&&!observed())settle(40);
   need(observed(),reason);
  };
  core.launch();
  until([&]{return core.processId()>0&&QFileInfo::exists(f.data+"/inert-starts.txt");},"private Core did not start");
  const auto first=core.processId();
  const std::unique_ptr<void,decltype(&CloseHandle)> witness(
      OpenProcess(SYNCHRONIZE|PROCESS_QUERY_LIMITED_INFORMATION,FALSE,DWORD(first)),&CloseHandle);
  need(bool(witness),"could not hold a handle to the original Core process");
  write(f.data+"/inert-exit-now","1");
  until([&]{return core.recovery_.state()==CoreRecoveryPolicy::State::WaitingMemory;},
        "owned Windows fail-fast exit did not arm memory recovery");
  core.recoveryClock_.stop();
  const auto sample=CoreRuntime::readRecoveryStorage(f.profile,f.runtime);
  need(core.processId()==0,"terminated Core is still active in the runtime");
  need(WaitForSingleObject(witness.get(),0)==WAIT_OBJECT_0,"original Core process did not exit");
  need(core.departedOwnerAbsent(),"memory recovery rejected the signaled original process");
  need(core.recoveryBindingMatches(sample),"memory recovery lost the approved profile or storage identity");
  const auto next=core.recoveryTime_.elapsed()+6000;
  need(!core.recovery_.probe(next,true,true,true,sample.available,false),"low memory permitted restart");
  need(!core.recovery_.probe(next+5000,true,true,true,sample.available,true),"first sample restarted Core");
  need(!core.recovery_.probe(next+10000,true,true,true,sample.available,true),"second sample restarted Core");
  need(core.recovery_.probe(next+15000,true,true,true,sample.available,true),"third sample did not authorize retry");
  core.begin(true,true);
  until([&]{return read(f.data+"/inert-starts.txt").count("INERT CHILD STARTED")==2;},
        "approved private Core did not restart");
  need(core.processId()>0&&core.processId()!=first&&read(f.runtime+"/wallet-core.json")==f.receipt&&
       read(f.data+"/public-chain-marker")=="PUBLIC INERT CHAIN MARKER",
       "recovery changed saved data or reused departed owner");
  core.suspendRecoveryForMaintenance();
  settle(650);
 }
 // The number of the departed Core may already belong to another program: this
 // proves the Core is gone. The same program still running proves the contrary.
 static void recycledNumber(){
  Fixture f;CoreRuntime core(f.root,nullptr,true,f.runtime);core.profile_=f.profile;
  const auto self=QCoreApplication::applicationPid();
#ifdef Q_OS_WIN
  FILETIME made{},ended{},kernel{},user{};need(GetProcessTimes(GetCurrentProcess(),&made,&ended,&kernel,&user),"cannot read own creation time");
  const auto birth=QString::number((quint64(made.dwHighDateTime)<<32)|made.dwLowDateTime);
  const auto saved=[&](const QString& value){core.departedOwner_=coreOwnershipBinding(core.profile_,self,value);
   write(f.runtime+"/wallet-owned.json",QJsonDocument(core.departedOwner_).toJson(QJsonDocument::Compact));};
  saved("1");need(core.departedOwnerAbsent(),"a number given to another program was taken for the old Core");
  saved(birth);need(!core.departedOwnerAbsent(),"a Core still running was taken for a departed one");
#endif
  // A profile that cannot be read for a moment is asked again, never given up.
  core.captureRecoveryBinding();core.recovery_.explicitStart();need(core.recovery_.diskExit(true,true,0),"disk stop did not arm");
  need(QFile::rename(f.runtime+"/wallet-core.json",f.runtime+"/away.json"),"cannot hide the private profile");
  settle(20);core.recoveryTick();need(core.recovery_.waiting(),"one failed reading gave the restart up for good");
  need(QFile::rename(f.runtime+"/away.json",f.runtime+"/wallet-core.json"),"cannot bring the private profile back");
  write(f.runtime+"/wallet-core.json",f.receipt+" ");
  core.departedOwner_=coreOwnershipBinding(core.profile_,2147483646,"1");
  write(f.runtime+"/wallet-owned.json",QJsonDocument(core.departedOwner_).toJson(QJsonDocument::Compact));
  settle(20);core.recoveryTick();need(core.recovery_.state()==CoreRecoveryPolicy::State::Attention,"a changed profile was restarted");
 }
 // A disk that fills, then has room again (ALEX, 23 Dec 2026): Core stops cleanly with
 // code 0 and Horizon alone starts it again, on its own clock.
 static void diskFullRecovery(){
  Fixture f;
  CoreRuntime core(f.root,nullptr,true,f.runtime);
  CoreProfilePreparation prepared;
  prepared.profile=f.profile;prepared.digest=f.profile.executableSha256;
  core.preparationForTest_=[prepared]{return prepared;};
  write(f.data+"/inert-disk-once","1");
  QStringList said;core.onStatus=[&](const QString& text){said<<text;};
  const auto until=[&](int limit,const auto& observed,const char* reason){
   QElapsedTimer timer;timer.start();
   while(timer.elapsed()<limit&&!observed())settle(40);
   if(!observed())std::cerr<<"state "<<int(core.recovery_.state())<<" last: "<<said.mid(std::max(0,int(said.size())-4)).join(" | ").toStdString()<<"\n";
   need(observed(),reason);
  };
  core.launch();
  until(8000,[&]{return core.processId()>0&&QFileInfo::exists(f.data+"/inert-starts.txt");},"private Core did not start");
  const auto first=core.processId();
  write(f.data+"/inert-exit-now","1");
  until(9000,[&]{return core.recovery_.state()==CoreRecoveryPolicy::State::WaitingDisk;},"a clean stop for lack of space did not arm the restart");
  until(40000,[&]{return read(f.data+"/inert-starts.txt").count("INERT CHILD STARTED")==2;},"Core was not started again once the disk had room");
  need(core.processId()>0&&core.processId()!=first,"the restarted Core is not followed");
  core.suspendRecoveryForMaintenance();
  settle(650);
 }
 // Fake Core: every start writes the exact 1.0.29 recheck refusal and exits 1.
 static QStringList recheckStarts(const Fixture& f){
  QFile file(f.data+"/inert-args.txt");if(!file.open(QIODevice::ReadOnly))return {};
  return QString::fromUtf8(file.readAll()).split('\n',Qt::SkipEmptyParts);
 }
 static QByteArray oldRunLog(int fillerBytes){
  QByteArray old("2026-12-18T20:00:00Z PGN Core version previous run\n");
  while(old.size()<fillerBytes)old+="2026-12-18T20:00:01Z previous run filler line for the shrink fixture\n";
  return old+"2026-12-18T20:00:02Z [error] Native recheck at height 232: Gold proof\n"
   "2026-12-18T20:00:02Z Corrupted block database detected.\n2026-12-18T20:00:02Z Shutdown done\n";
 }
 // Core shrinks a debug.log above 11 MB in place at startup: same file, shorter than the noted offset.
 static void shrunkLog(){
  const auto stamp=[]{return QDateTime::currentDateTimeUtc().toString("yyyy-MM-ddTHH:mm:ss").toLatin1()+"Z ";};
  const auto shrink=[](const Fixture& f,const QByteArray& run){
   const auto before=read(f.debug);
   write(f.debug,before.right(2000)+"\n\n\n\n\n"+run); // Truncate: same file identity, as fopen "w"
   need(QFileInfo(f.debug).size()<before.size(),"fixture log was not shortened");
  };
  const auto refusal=[&]{return stamp()+"[error] Native recheck at height 232: Gold proof\n"+stamp()+"Corrupted block database detected.\n"
   "Please restart with -reindex or -reindex-chainstate to recover.\n"+stamp()+"Shutdown done\n";};
  {
   Fixture f;CoreRuntime core(f.root,nullptr,true,f.runtime);core.profile_=f.profile;
   write(f.debug,oldRunLog(120000));core.captureRecoveryBinding();
   shrink(f,stamp()+"PGN Core version this run\n"+refusal());
   core.readRecoveryLog(true);
   need(core.faultEvidence_.usable()&&core.faultEvidence_.nativeRecheckRejected(),"shrunk log with this run's three lines was not read");
  }
  {
   Fixture f;CoreRuntime core(f.root,nullptr,true,f.runtime);core.profile_=f.profile;
   write(f.debug,oldRunLog(120000));core.captureRecoveryBinding();
   shrink(f,{}); // header of this run not written yet: the newest header is the previous run's
   core.readRecoveryLog(true);
   need(!core.faultEvidence_.nativeRecheckRejected(),"previous run's lines were read after a shrink");
  }
  {
   Fixture f;CoreRuntime core(f.root,nullptr,true,f.runtime);core.profile_=f.profile;
   write(f.debug,oldRunLog(120000));core.captureRecoveryBinding();
   shrink(f,stamp()+"PGN Core version this run\n"+stamp()+"Block index and chainstate loaded\n");
   core.readRecoveryLog(true);
   need(core.faultEvidence_.usable()&&!core.faultEvidence_.nativeRecheckRejected(),"old refusal before this run's header was counted");
  }
  {
   Fixture f;CoreRuntime core(f.root,nullptr,true,f.runtime);core.profile_=f.profile;
   write(f.debug,oldRunLog(120000));core.captureRecoveryBinding();
   shrink(f,"peer said: "+stamp()+"PGN Core version quoted\n"+refusal());
   core.readRecoveryLog(true);
   need(!core.faultEvidence_.nativeRecheckRejected(),"quoted version header was taken as this run's start");
  }
 }
 // (b) A Core that stops for any other reason never gets -reindex-chainstate (Gold genesis).
 static void otherStopsNeverRebuild(){
  for(const char* scenario:{"disk","leveldb","leveldb-recheck","normal","recheck-crash","recheck-fatal"}){
   Fixture f(QString(GoldTenthsCheckpoint.genesis));
   CoreProfilePreparation prepared;prepared.profile=f.profile;prepared.digest=f.profile.executableSha256;
   write(f.data+"/inert-recheck-fail",scenario);
   {
    CoreRuntime core(f.root,nullptr,true,f.runtime);core.preparationForTest_=[prepared]{return prepared;};
    core.launch();
    QElapsedTimer timer;timer.start();
    while(timer.elapsed()<10000&&recheckStarts(f).isEmpty())settle(50);
    settle(6000); // well past exit detection (1 s) and any immediate restart
    core.suspendRecoveryForMaintenance(); // end any armed disk recovery before the fixture goes away
    settle(300);
   }
   const auto starts=recheckStarts(f);
   need(!starts.isEmpty(),(std::string("fake Core did not start for ")+scenario).c_str());
   for(const auto& start:starts)need(!start.contains("-reindex"),(std::string("another stop started Core with -reindex*: ")+scenario).c_str());
   need(starts.size()==1,(std::string("another stop restarted Core at once: ")+scenario).c_str());
   need(!QFileInfo::exists(f.runtime+"/"+CoreRuntime::RecheckRebuildMarker),(std::string("another stop used the one-time rebuild: ")+scenario).c_str());
   need(read(f.runtime+"/wallet-core.json")==f.receipt,"another stop changed the profile");
  }
 }
 static void recheckRebuild(bool gold,bool shrink=false){
  Fixture f(gold?QString(GoldTenthsCheckpoint.genesis):QString(64,'b'));
  CoreProfilePreparation prepared;prepared.profile=f.profile;prepared.digest=f.profile.executableSha256;
  write(f.data+"/inert-recheck-fail","1");
  if(shrink){write(f.debug,oldRunLog(120000));write(f.data+"/inert-recheck-shrink","1");}
  const auto marker=f.runtime+"/"+CoreRuntime::RecheckRebuildMarker;
  auto waitStarts=[&](int wanted,int quietMs){
   QElapsedTimer timer;timer.start();
   while(timer.elapsed()<10000&&recheckStarts(f).size()<wanted)settle(50);
   settle(quietMs); // longer than detection (1 s clock) and restart
  };
  {
   CoreRuntime core(f.root,nullptr,true,f.runtime);core.preparationForTest_=[prepared]{return prepared;};
   core.launch();
   waitStarts(gold?2:1,4000);
   const auto starts=recheckStarts(f);
   if(!gold){
    need(starts.size()==1&&!QFileInfo::exists(marker),"another genesis was restarted after a recheck refusal");
    need(read(f.runtime+"/wallet-core.json")==f.receipt,"refusal on another genesis changed the profile");
    return;
   }
   need(starts.size()==2,"recheck refusal did not give exactly one restart (no loop)");
   need(!starts[0].contains("-reindex-chainstate")&&starts[1].contains("-reindex-chainstate"),"restart did not carry -reindex-chainstate exactly once");
   need(!starts[1].contains("-reindex ")&&!starts[1].endsWith("-reindex")&&!starts[1].contains("-checklevel"),"restart used -reindex or -checklevel");
   need(QFileInfo::exists(marker)&&core.processId()==0,"one-time marker missing or Core still owned");
   need(read(f.runtime+"/wallet-core.json")==f.receipt,"one-time rebuild was written into wallet-core.json");
   need(read(f.runtime+"/core-repair.log").contains("-reindex-chainstate"),"repair was not journaled");
  }
  if(shrink)return;
  {
   // Next Horizon start, same Core executable: the marker forbids a second rebuild.
   CoreRuntime core(f.root,nullptr,true,f.runtime);core.preparationForTest_=[prepared]{return prepared;};
   core.launch();
   waitStarts(3,4000);
   const auto starts=recheckStarts(f);
   need(starts.size()==3&&!starts[2].contains("-reindex-chainstate"),"marker did not stop a second rebuild on the next Horizon start");
  }
  {
   // A different Core build gets its own single attempt.
   auto other=prepared;other.profile.executableSha256=QString(64,'c');
   CoreRuntime core(f.root,nullptr,true,f.runtime);core.profile_=other.profile;
   need(!core.recheckRebuildAlreadyTried(),"another Core executable inherited the marker");
   core.profile_=f.profile;need(core.recheckRebuildAlreadyTried(),"marker lost for the same executable");
  }
  need(read(f.data+"/public-chain-marker")=="PUBLIC INERT CHAIN MARKER","rebuild path changed synthetic chain data");
 }
#endif
 static void cancelledHash(bool maintenance,bool automatic){
  Fixture f;CoreRuntime core(f.root,nullptr,true,f.runtime);QSemaphore entered,release;std::atomic<unsigned> calls{};
  CoreProfilePreparation prepared;prepared.profile=f.profile;prepared.digest=f.profile.executableSha256;
  core.preparationForTest_=[&]{++calls;entered.release();release.acquire();return prepared;};
  QByteArray beforeOwner;
  if(automatic){
   core.profile_=f.profile;core.captureRecoveryBinding();
   core.departedOwner_=coreOwnershipBinding(f.profile,999999999,"PUBLIC_ABSENT_OWNER");
   beforeOwner=QJsonDocument(core.departedOwner_).toJson(QJsonDocument::Compact);write(f.runtime+"/wallet-owned.json",beforeOwner);
   core.recovery_.explicitStart();core.recovery_.diskExit(true,true,0);
   for(int n=1;n<=3;++n)core.recovery_.probe(n*5000,true,true,true,CoreRecoveryPolicy::ResumeWater);
   core.begin(true,true);
  }else core.launch();
  need(entered.tryAcquire(1,3000),"private hash task did not enter");
  if(maintenance)core.suspendRecoveryForMaintenance();else core.stop();
  const auto token=core.recovery_.generation();core.launch();
  need(calls==1&&core.recovery_.generation()==token,"overlapping preparation was started");
  release.release();QEventLoop wait;QTimer timeout;timeout.setSingleShot(true);timeout.start(5000);
  QObject::connect(&timeout,&QTimer::timeout,&wait,&QEventLoop::quit);
  QObject::connect(&core.verifier_,&QFutureWatcher<CoreProfilePreparation>::finished,&wait,&QEventLoop::quit);
  if(core.verifier_.isRunning()||core.launching_)wait.exec();settle(200);
  need(!core.verifier_.isRunning()&&!core.launching_&&core.processId()==0&&!core.orphanedStart_,"cancelled preparation reached a child launch");
  need(!QFileInfo::exists(f.runtime+"/wallet-launch-intent.json"),"cancelled hash wrote a launch intent");
  need(!QFileInfo::exists(f.data+"/inert-starts.txt"),"STOP/update did not fence startDetached");
  need(read(f.runtime+"/wallet-core.json")==f.receipt,"cancelled hash rewrote approved profile");
  if(automatic)need(read(f.runtime+"/wallet-owned.json")==beforeOwner,"cancelled recovery wrote ownership");
  else need(!QFileInfo::exists(f.runtime+"/wallet-owned.json"),"cancelled initial hash wrote ownership");
  need(read(f.data+"/public-chain-marker")=="PUBLIC INERT CHAIN MARKER","cancelled preparation changed synthetic chain data");
 }
};
}

int main(int argc,char** argv){
 QCoreApplication application(argc,argv);
 for(int n=1;n<argc;++n){const QString value=QString::fromLocal8Bit(argv[n]);if(value.startsWith("-datadir=")){
  const auto data=value.mid(9);
  write(data+"/inert-starts.txt","INERT CHILD STARTED\n",true);
#ifdef Q_OS_WIN
  if(QFileInfo::exists(data+"/inert-recheck-fail")){
   QStringList args;for(int k=1;k<argc;++k)args.append(QString::fromLocal8Bit(argv[k]));
   write(data+"/inert-args.txt",(args.join(' ')+"\n").toUtf8(),true);
   if(QFileInfo::exists(data+"/inert-recheck-shrink")){
    // Like ShrinkDebugFile: rewrite the same file with its tail, then this run's header.
    const auto log=data+"/testnet/debug.log";const auto tail=read(log).right(2000);
    write(log,tail+"\n\n\n\n\n"+QDateTime::currentDateTimeUtc().toString("yyyy-MM-ddTHH:mm:ss").toLatin1()+"Z PGN Core version inert\n");
   }
   // Scenario in the marker: "1" = the exact recheck refusal; others = other stops (none may rebuild).
   const auto scenario=QString::fromLatin1(read(data+"/inert-recheck-fail")).trimmed();
   QTimer::singleShot(300,&application,[data,scenario]{
    const QByteArray recheck="2026-12-18T22:50:33Z [error] Native recheck at height 232: Gold proof\n"
     "2026-12-18T22:50:33Z [error] Native PGN database recheck held: native reconnect proof/history rejected\n"
     "2026-12-18T22:50:33Z Corrupted block database detected.\n"
     "Please restart with -reindex or -reindex-chainstate to recover.\n";
    const QByteArray done="2026-12-18T22:50:33Z Shutdown done\n";
    QByteArray text;UINT code=1;
    if(scenario=="disk")text="2026-12-18T23:42:34Z [error] Shutting down due to lack of disk space!\n"
     "2026-12-18T23:42:35Z [error] A fatal internal error occurred, see debug.log for details: Disk space is too low!\n"+done;
    else if(scenario=="leveldb")text="2026-12-18T22:50:33Z [error] Fatal LevelDB error: Corruption: block checksum mismatch\n"
     "2026-12-18T22:50:33Z Error opening block database.\n"+done;
    else if(scenario=="leveldb-recheck")text="2026-12-18T22:50:33Z [error] Fatal LevelDB error: Corruption: block checksum mismatch\n"+recheck+done;
    else if(scenario=="normal"){text="2026-12-18T22:50:33Z Shutdown: In progress...\n"+done;code=0;}
    else if(scenario=="recheck-crash")text=recheck;               // no "Shutdown done"
    else if(scenario=="recheck-fatal")text=recheck+"2026-12-18T22:50:33Z [error] A fatal internal error occurred, see debug.log for details: x\n"+done;
    else text=recheck+done;
    write(data+"/testnet/debug.log",text,true);
    ExitProcess(code);
   });
   return application.exec();
  }
  if(QFileInfo::exists(data+"/inert-disk-once")){
   need(QFile::remove(data+"/inert-disk-once"),"cannot consume private exit marker");
   QTimer gate;
   gate.setInterval(30);
   QObject::connect(&gate,&QTimer::timeout,&application,[data]{
    if(!QFileInfo::exists(data+"/inert-exit-now"))return;
    write(data+"/testnet/debug.log","2026-12-23T09:40:19Z [error] Shutting down due to lack of disk space!\n"
     "2026-12-23T09:40:20Z Shutdown in progress...\n2026-12-23T09:40:25Z scheduler thread exit\n2026-12-23T09:40:28Z Shutdown done\n",true);
    ExitProcess(0);
   });
   gate.start();
   QTimer::singleShot(12000,&application,&QCoreApplication::quit);
   return application.exec();
  }
  if(QFileInfo::exists(data+"/inert-memory-once")){
   need(QFile::remove(data+"/inert-memory-once"),"cannot consume private exit marker");
   QTimer gate;
   gate.setInterval(30);
   QObject::connect(&gate,&QTimer::timeout,&application,[data]{
    if(!QFileInfo::exists(data+"/inert-exit-now"))return;
    if(QFileInfo::exists(data+"/inert-crash"))ExitProcess(0xC0000005u);
    write(data+"/testnet/debug.log","2026-11-20T20:18:40Z [error] Out of memory. Terminating.\n",true);
    ExitProcess(0xC0000409u);
   });
   gate.start();
   QTimer::singleShot(8000,&application,&QCoreApplication::quit);
   return application.exec();
  }
#endif
  QTimer::singleShot(500,&application,&QCoreApplication::quit);
  return application.exec();
 }}
 try{
  policyCases();evidenceCases();pgn::wallet::CoreRuntimeRecoveryTest::logAndStorage();pgn::wallet::CoreRuntimeRecoveryTest::firstOwnedLog();
#ifdef Q_OS_WIN
  pgn::wallet::CoreRuntimeRecoveryTest::shrunkLog();
  pgn::wallet::CoreRuntimeRecoveryTest::recheckRebuild(true);
  pgn::wallet::CoreRuntimeRecoveryTest::recheckRebuild(true,true);
  pgn::wallet::CoreRuntimeRecoveryTest::recheckRebuild(false);
  pgn::wallet::CoreRuntimeRecoveryTest::otherStopsNeverRebuild();
  pgn::wallet::CoreRuntimeRecoveryTest::memoryCrashRecovery();
  pgn::wallet::CoreRuntimeRecoveryTest::vanishedNodeStartsAgain(true);
  pgn::wallet::CoreRuntimeRecoveryTest::vanishedNodeStartsAgain(false);
  pgn::wallet::CoreRuntimeRecoveryTest::recycledNumber();
  pgn::wallet::CoreRuntimeRecoveryTest::diskFullRecovery();
#endif
  for(bool maintenance:{false,true})for(bool automatic:{false,true})pgn::wallet::CoreRuntimeRecoveryTest::cancelledHash(maintenance,automatic);
  std::cout<<"PASS "<<assertions<<" recovery assertions; private clocks/space/owner/log/hash fixtures, no Core/GPU/disk-fill\n";
 }catch(const std::exception& error){std::cerr<<"FAIL: "<<error.what()<<"\n";return 1;}
}
