// Task 82, step 4: first-launch move into the Horizon home. Copy, verify, switch;
// the old places stay byte-for-byte as they were (backup, and Beta 69 after a
// rollback finds its own data). Synthetic files only: the "wallets" here are
// fake bytes, no real wallet is created, opened or read.
#include "app/horizon_migration.h"
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDirIterator>
#include <QFile>
#include <QProcess>
#include <QTemporaryDir>
#include <iostream>
#include <map>

static int checks=0;
static void need(bool ok,const char* label){if(!ok){std::cerr<<"FAIL "<<label<<"\n";std::exit(1);}++checks;}
static void put(const QString& path,const QByteArray& bytes){
 QDir().mkpath(QFileInfo(path).absolutePath());QFile file(path);
 need(file.open(QIODevice::WriteOnly)&&file.write(bytes)==bytes.size(),"fixture write");
}
static QByteArray read(const QString& path){QFile file(path);return file.open(QIODevice::ReadOnly)?file.readAll():QByteArray{};}
// Every file of a tree with its SHA-256 and time: proves "left exactly as it was".
static std::map<QString,QByteArray> manifest(const QString& root){
 std::map<QString,QByteArray> files;
 QDirIterator walk(root,QDir::Files|QDir::Hidden|QDir::System,QDirIterator::Subdirectories);
 while(walk.hasNext()){
  const auto path=walk.next();const QFileInfo info(path);
  files[QDir(root).relativeFilePath(path)]=QCryptographicHash::hash(read(path),QCryptographicHash::Sha256)+QByteArray::number(info.lastModified().toMSecsSinceEpoch());
 }
 return files;
}
static QJsonObject object(const QString& path){return QJsonDocument::fromJson(read(path)).object();}
static qint64 deadPid(){
 QProcess process;
#ifdef Q_OS_WIN
 process.start("cmd.exe",{"/c","exit","0"});
#else
 process.start("/bin/true",QStringList{});
#endif
 process.waitForFinished(10000);return process.processId()?process.processId():999999;
}

int main(int argc,char** argv){
 QCoreApplication app(argc,argv);
 QCoreApplication::setOrganizationName("PGN");QCoreApplication::setApplicationName("PGN Horizon");
 QTemporaryDir temp;need(temp.isValid(),"temporary folder");
 const auto local=QDir::cleanPath(temp.filePath("Local"));
 qputenv("PGN_HORIZON_HOME",QFile::encodeName(local+"/PGN"));
 using namespace pgn::app;
 const QString genesis("7fb1c946a860bba3202a2ff1624bc13eb957d6221a73b168dd216cd2ccdb870b");

 // ---- ALEX today: data and chain in Windows Temp, profile in the old family folder.
 const auto alex=QDir::cleanPath(temp.filePath("Temp/pgn-7fb1c946-seq67-alex"));
 const auto oldData=alex+"/application/data",oldChain=alex+"/chain";
 const auto oldProfile=horizonStateRoot()+"/wallet/testnet/"+genesis;
 put(oldData+"/.horizon-ui-"+genesis+".lock","");
 put(oldData+"/startup-role.v1","light");
 put(oldData+"/runtime/local-bookings.sqlite",QByteArray(70000,'b'));
 put(oldData+"/runtime/local-bookings.sqlite-wal",QByteArray(3000,'w'));
 put(oldData+"/runtime/gold-gateway/serve.json","{\"port\":55543}");
 put(oldData+"/light-worker/tickets/000ad75612/network-report.json","{}");
 put(oldData+"/social/"+genesis+"/profiles/selection.ini","[General]\nselected=x\n");
 QDir().mkpath(oldData+"/diagnostics/flight");
 put(oldData+"/testnet/ui-runtime/worker-stream.json",QJsonDocument(QJsonObject{{"network_arguments",QJsonArray{"--state-root",oldData+"/runtime/gold-gateway","--port","55543"}},
     {"other","C:/Elsewhere/kept"}}).toJson());
 put(oldData+"/testnet/ui-runtime/wallet-core.json",QJsonDocument(QJsonObject{{"data_directory",oldChain}}).toJson());
 put(oldChain+"/pgn.conf","testnet=1\n");
 put(oldChain+"/testnet/blocks/blk00000.dat",QByteArray(200000,'k'));
 put(oldChain+"/testnet/chainstate/000001.ldb",QByteArray(5000,'c'));
 put(oldChain+"/testnet/.cookie","__cookie__:synthetic");
 put(oldChain+"/testnet/riecoind.pid","1234");
 const QByteArray fakeWallet=QByteArray("SYNTHETIC WALLET BYTES, NOT A WALLET ")+QByteArray(4096,'\x5a');
 put(oldChain+"/testnet/wallets/pgn-gold-epoch-test/wallet.dat",fakeWallet);
 put(oldChain+"/testnet/wallets/pgn-gold-epoch-test/wallet.dat-journal","");
 const QJsonObject profile{{"schema","pgn-core-deployment-3"},{"product","PGN Core"},{"chain","test"},{"frontend","daemon"},
  {"executable",horizonStateRoot()+"/updates/7fb1c946a860bba3202a/installation/cohorts/d48a/Core/pgn-core.exe"},{"executable_sha256",QString(64,'e')},
  {"genesis_hash",genesis},{"rpc_port",55541},{"peer_port",55542},{"peers",QJsonArray{"wizz.example:443"}},{"wallet","pgn-gold-epoch-test"},
  {"data_directory",oldChain},{"approved_data_directory",oldChain},{"data_directory_origin","user_setup"},{"create_wallet",false}};
 put(oldProfile+"/wallet-core.json",QJsonDocument(profile).toJson());
 put(oldProfile+"/wallet-owned.json",QJsonDocument(QJsonObject{{"pid",QString::number(deadPid())},{"birth","1"}}).toJson());
 put(oldProfile+"/wallet-owned.lock","");
 // A small earlier data folder already sits where the copy goes: it is set aside, not lost.
 const auto newData=horizonStateRoot()+"/data/"+genesis;
 put(newData+"/testnet/record-reference.json","{\"earlier\":true}");

 const auto beforeTemp=manifest(alex),beforeProfile=manifest(oldProfile);
 HorizonMigrationRequest request;
 request.genesis=genesis;request.testnet=true;request.oldDataRoot=oldData;request.newDataRoot=newData;
 request.oldProfileDir=oldProfile;request.newProfileDir=horizonCoreProfileDirectory(genesis,true);
 request.chainTarget=horizonChainDirectory(genesis);request.walletTarget=horizonWalletDirectory(genesis);
 request.journal=horizonStateRoot()+"/migration/"+genesis+".json";request.stamp="20261207-230000";request.marginBytes=0;

 // ---- The old node still running: nothing happens.
 put(oldProfile+"/wallet-owned.json",QJsonDocument(QJsonObject{{"pid",QString::number(QCoreApplication::applicationPid())}}).toJson());
 auto outcome=runHorizonMigration(request);
 need(outcome.state==HorizonMigrationOutcome::State::Deferred&&!QFileInfo::exists(request.chainTarget)&&!QFileInfo::exists(request.journal),"live old node: deferred, nothing copied");
 put(oldProfile+"/wallet-owned.json",QJsonDocument(QJsonObject{{"pid",QString::number(deadPid())},{"birth","1"}}).toJson());
 const auto beforeProfileDead=manifest(oldProfile);

 // ---- The move.
 outcome=runHorizonMigration(request);
 need(outcome.state==HorizonMigrationOutcome::State::Switched,"switched");
 need(outcome.dataRoot==newData&&outcome.profileDir==request.newProfileDir,"new data root and profile reported");
 need(manifest(alex)==beforeTemp,"old Temp data and chain left byte for byte, times included");
 need(manifest(oldProfile)==beforeProfileDead,"old profile left as it was");
 // Data: same bytes, locks not copied, worker paths rewritten to the copy.
 need(read(newData+"/runtime/local-bookings.sqlite")==read(oldData+"/runtime/local-bookings.sqlite")&&
      read(newData+"/runtime/local-bookings.sqlite-wal")==read(oldData+"/runtime/local-bookings.sqlite-wal"),"database and its journal copied together");
 need(!QFileInfo::exists(newData+"/.horizon-ui-"+genesis+".lock"),"lock files are not copied");
 need(QFileInfo(newData+"/diagnostics/flight").isDir(),"empty folders kept");
 const auto stream=object(newData+"/testnet/ui-runtime/worker-stream.json");
 need(stream.value("network_arguments").toArray().at(1).toString()==newData+"/runtime/gold-gateway","worker state root points at the copy");
 need(stream.value("other").toString()=="C:/Elsewhere/kept","unrelated paths unchanged");
 need(read(newData+"/testnet/ui-runtime/wallet-core.json")==read(oldData+"/testnet/ui-runtime/wallet-core.json"),"old node receipts in the data folder are not edited");
 need(read(newData+".before-migration-20261207-230000/testnet/record-reference.json")=="{\"earlier\":true}","earlier folder set aside, not deleted");
 // Chain without wallets; wallets beside it, same bytes.
 const auto chain=request.chainTarget,wallets=request.walletTarget;
 need(read(chain+"/testnet/blocks/blk00000.dat")==read(oldChain+"/testnet/blocks/blk00000.dat"),"blocks copied");
 need(!QFileInfo::exists(chain+"/testnet/wallets")&&!QFileInfo::exists(chain+"/testnet/.cookie")&&!QFileInfo::exists(chain+"/testnet/riecoind.pid"),
      "no wallet, cookie or pid in the new chain folder");
 need(read(wallets+"/pgn-gold-epoch-test/wallet.dat")==fakeWallet,"wallet bytes identical in the wallet folder");
 need(read(oldChain+"/testnet/wallets/pgn-gold-epoch-test/wallet.dat")==fakeWallet,"original wallet kept as backup");
 // New profile: a copy pointing at the new folders.
 const auto next=object(request.newProfileDir+"/wallet-core.json");
 need(next.value("data_directory").toString()==chain&&next.value("approved_data_directory").toString()==chain,"profile points at the new chain");
 need(next.value("wallet_directory").toString()==wallets&&next.value("wallet").toString()=="pgn-gold-epoch-test","profile names the wallet folder and keeps the wallet");
 auto expected=profile;expected.remove("data_directory");expected.remove("approved_data_directory");
 auto compared=next;compared.remove("data_directory");compared.remove("approved_data_directory");compared.remove("wallet_directory");
 need(compared==expected,"nothing else in the profile changed");
 need(!QFileInfo::exists(request.newProfileDir+"/wallet-owned.json"),"no old process receipt in the new profile");
 // Journal and redirect.
 const auto journal=object(request.journal);
 need(journal.value("state")=="switched"&&journal.value("old_copies_kept").toBool(),"journal: switched, old copies kept");
 need(journal.value("wallets").toObject().value("files").toInt()==2&&!journal.value("wallets").toObject().value("manifest_sha256").toString().isEmpty(),"journal counts and fingerprints the wallet copy");
 need(migratedFromDataRoot(request.journal,genesis,oldData)&&!migratedFromDataRoot(request.journal,genesis,temp.filePath("other/data")),"the old explicit folder is redirected, others are not");

 // ---- Next launch: nothing more to do, nothing changes.
 const auto afterFirst=manifest(local);
 outcome=runHorizonMigration(request);
 need(outcome.state==HorizonMigrationOutcome::State::AlreadySwitched&&outcome.profileDir==request.newProfileDir,"second start: already switched");
 need(manifest(local)==afterFirst&&manifest(alex)==beforeTemp,"second start changes nothing");
 // The redirected launch (no old folder any more in the request) also changes nothing.
 auto redirected=request;redirected.oldDataRoot.clear();
 need(runHorizonMigration(redirected).state==HorizonMigrationOutcome::State::AlreadySwitched&&manifest(local)==afterFirst,"redirected start changes nothing");

 // ---- Rollback to Beta 69: it reads the old profile, which still names the old
 // chain and its wallet, exactly as before the move.
 need(object(oldProfile+"/wallet-core.json")==profile&&QFileInfo::exists(oldChain+"/testnet/wallets/pgn-gold-epoch-test/wallet.dat")&&
      manifest(oldData)==manifest(alex+"/application/data"),"Beta 69 after a rollback finds its own data where it left it");

 // ---- A wallet folder already in use is never written: chain and wallet stay put.
 {
  const QString g2(64,'c');
  const auto chain2=QDir::cleanPath(temp.filePath("Roaming/PGNCore/networks/cccccccccccccccc"));
  put(chain2+"/testnet/blocks/blk00000.dat","blocks");put(chain2+"/testnet/wallets/PGN/wallet.dat",fakeWallet);
  const auto profile2=horizonStateRoot()+"/wallet/testnet/"+g2;
  auto p=profile;p["genesis_hash"]=g2;p["data_directory"]=chain2;p["approved_data_directory"]=chain2;put(profile2+"/wallet-core.json",QJsonDocument(p).toJson());
  put(horizonWalletDirectory(g2)+"/Other/wallet.dat","ANOTHER SYNTHETIC WALLET");
  HorizonMigrationRequest r2=request;r2.genesis=g2;r2.oldDataRoot.clear();r2.newDataRoot=horizonStateRoot()+"/data/"+g2;
  r2.oldProfileDir=profile2;r2.newProfileDir=horizonCoreProfileDirectory(g2,true);r2.chainTarget=horizonChainDirectory(g2);r2.walletTarget=horizonWalletDirectory(g2);
  r2.journal=horizonStateRoot()+"/migration/"+g2+".json";
  const auto o2=runHorizonMigration(r2);
  need(o2.state==HorizonMigrationOutcome::State::Switched&&!QFileInfo::exists(r2.chainTarget),"occupied wallet folder: chain not moved");
  need(read(horizonWalletDirectory(g2)+"/Other/wallet.dat")=="ANOTHER SYNTHETIC WALLET"&&!QFileInfo::exists(horizonWalletDirectory(g2)+"/PGN"),"occupied wallet folder untouched");
  need(object(r2.newProfileDir+"/wallet-core.json").value("data_directory").toString()==chain2&&!object(r2.newProfileDir+"/wallet-core.json").contains("wallet_directory"),
       "profile copied unchanged, still naming the old chain with its wallet");
  need(!object(r2.journal).value("notes").toArray().isEmpty(),"the reason is recorded");
 }
 // ---- Old Roaming node (Beta 69 default) with a fresh home: chain and wallet move.
 {
  const QString g3(64,'d');
  const auto chain3=QDir::cleanPath(temp.filePath("Roaming/PGNCore/networks/dddddddddddddddd"));
  put(chain3+"/testnet/blocks/blk00000.dat","blocks3");put(chain3+"/testnet/wallets/PGN/wallet.dat",fakeWallet);
  const auto profile3=horizonStateRoot()+"/wallet/testnet/"+g3;
  auto p=profile;p["genesis_hash"]=g3;p["data_directory"]=chain3;p["approved_data_directory"]=chain3;p["wallet"]="PGN";put(profile3+"/wallet-core.json",QJsonDocument(p).toJson());
  HorizonMigrationRequest r3=request;r3.genesis=g3;r3.oldDataRoot.clear();r3.newDataRoot=horizonStateRoot()+"/data/"+g3;
  r3.oldProfileDir=profile3;r3.newProfileDir=horizonCoreProfileDirectory(g3,true);r3.chainTarget=horizonChainDirectory(g3);r3.walletTarget=horizonWalletDirectory(g3);
  r3.journal=horizonStateRoot()+"/migration/"+g3+".json";
  const auto before=manifest(chain3);
  need(runHorizonMigration(r3).state==HorizonMigrationOutcome::State::Switched,"Roaming node switched");
  need(read(r3.walletTarget+"/PGN/wallet.dat")==fakeWallet&&read(r3.chainTarget+"/testnet/blocks/blk00000.dat")=="blocks3"&&manifest(chain3)==before,"Roaming chain and wallet copied, originals intact");
 }
 // ---- A source that changes during the copy is refused, nothing switched.
 {
  const auto source=temp.filePath("changing"),staging=temp.filePath("changing-copy");
  put(source+"/a.bin",QByteArray(3<<20,'a'));put(source+"/b.bin","b");
  bool touched=false;
  const auto copy=copyVerifiedTree(source,staging,{},[&](qint64 done,qint64){if(!touched&&done>=(1<<20)){touched=true;put(source+"/b.bin","changed meanwhile");}});
  need(!copy.ok()&&copy.error.contains("changed"),"a writer during the copy is detected");
  need(!copyVerifiedTree(source,staging).ok(),"an existing staging folder is never reused");
 }
 // ---- Not enough disk space: deferred.
 {
  const QString g4(64,'f');const auto data4=temp.filePath("Temp/other/application/data");put(data4+"/x.bin","x");
  HorizonMigrationRequest r4=request;r4.genesis=g4;r4.oldDataRoot=data4;r4.newDataRoot=horizonStateRoot()+"/data/"+g4;r4.oldProfileDir.clear();
  r4.newProfileDir=horizonCoreProfileDirectory(g4,true);r4.chainTarget=horizonChainDirectory(g4);r4.walletTarget=horizonWalletDirectory(g4);
  r4.journal=horizonStateRoot()+"/migration/"+g4+".json";r4.marginBytes=qint64(1)<<62;
  need(runHorizonMigration(r4).state==HorizonMigrationOutcome::State::Deferred&&!QFileInfo::exists(r4.newDataRoot),"no room: deferred, nothing written");
 }
 std::cout<<"PASS Horizon first-launch move: copy, verify, switch, old places intact, wallets copied as bytes beside the chain, redirect, rollback, refusals; checks="<<checks<<"\n";
 return 0;
}
