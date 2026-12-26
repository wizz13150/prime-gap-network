// Task 82: the "Reset Horizon data" button records a request; the next start
// runs it before anything launches. A live node defers it, the wallet folder is
// always kept, the extra corpus only goes when asked. Synthetic files only.
#include "app/horizon_reset_request.h"
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QTemporaryDir>
#include <iostream>

static int checks=0;
static void need(bool ok,const char* label){if(!ok){std::cerr<<"FAIL "<<label<<"\n";std::exit(1);}++checks;}
static void put(const QString& path,const QByteArray& bytes){
 QDir().mkpath(QFileInfo(path).absolutePath());QFile file(path);
 need(file.open(QIODevice::WriteOnly)&&file.write(bytes)==bytes.size(),"fixture write");
}
static QByteArray digest(const QString& path){QFile file(path);if(!file.open(QIODevice::ReadOnly))return {};return QCryptographicHash::hash(file.readAll(),QCryptographicHash::Sha256);}

int main(int argc,char** argv){
 QCoreApplication app(argc,argv);
 QCoreApplication::setOrganizationName("PGN");QCoreApplication::setApplicationName("PGN Horizon");
 QTemporaryDir temp;need(temp.isValid(),"temporary folder");
 qputenv("PGN_HORIZON_HOME",QFile::encodeName(QDir::cleanPath(temp.filePath("Local/PGN"))));
 using namespace pgn::app;
 const QString genesis(64,'a');
 const auto profile=temp.filePath("profile");QDir().mkpath(profile);
 const auto fill=[&]{
  put(horizonChainDirectory(genesis)+"/testnet/blocks/blk00000.dat","synthetic blocks");
  put(horizonEngineDirectory(genesis)+"/state.bin","synthetic engine");
  put(horizonCacheDirectory()+"/web/cache.bin","synthetic cache");
  put(defaultExtraCorpusDirectory()+"/corpus.bin","synthetic corpus");
 };
 const auto walletFile=horizonWalletDirectory(genesis)+"/gold/wallet.dat";
 put(walletFile,"SYNTHETIC-NOT-A-WALLET");const auto walletDigest=digest(walletFile);fill();

 // No request: nothing happens.
 need(!horizonResetPending(genesis),"no request at first");
 need(runPendingHorizonReset(genesis,profile,{}).state==HorizonResetRun::State::None,"nothing to run");
 need(QFileInfo::exists(horizonChainDirectory(genesis)),"chain untouched without a request");

 // A node from an earlier session still running defers the reset (request kept).
 need(requestHorizonReset(genesis,false)&&horizonResetPending(genesis),"request recorded");
 writeSmallJson(profile+"/wallet-owned.json",QJsonObject{{"pid",QString::number(QCoreApplication::applicationPid())}});
 auto run=runPendingHorizonReset(genesis,profile,{});
 need(run.state==HorizonResetRun::State::Deferred&&horizonResetPending(genesis),"live node defers, request kept");
 need(QFileInfo::exists(horizonChainDirectory(genesis)),"chain untouched while the node runs");
 QFile::remove(profile+"/wallet-owned.json");
 put(profile+"/wallet-launch-intent.json","{}");
 need(runPendingHorizonReset(genesis,profile,{}).state==HorizonResetRun::State::Deferred,"half-finished launch defers");
 QFile::remove(profile+"/wallet-launch-intent.json");

 // Node stopped: chain, engine and cache go; wallet and corpus stay; request consumed.
 run=runPendingHorizonReset(genesis,profile,{});
 need(run.state==HorizonResetRun::State::Done&&!horizonResetPending(genesis),"reset done, request consumed");
 need(!QFileInfo::exists(horizonChainDirectory(genesis))&&!QFileInfo::exists(horizonEngineDirectory(genesis))&&!QFileInfo::exists(horizonCacheDirectory()),"chain, engine, cache removed");
 need(digest(walletFile)==walletDigest,"wallet bytes unchanged");
 need(QFileInfo::exists(defaultExtraCorpusDirectory()+"/corpus.bin"),"extra corpus kept by default");

 // A corpus deletion requires the token captured by the engine before reset.
 fill();need(!requestHorizonReset(genesis,true),"corpus request without identity refused");
 const QJsonObject token{{"corpus_id","confirmed-id"},{"folder",defaultExtraCorpusDirectory()}};
 need(requestHorizonReset(genesis,true,token),"request with identity recorded");
 bool receivedToken=false;
 run=runPendingHorizonReset(genesis,profile,defaultExtraCorpusDirectory(),[&](const QJsonObject& saved){
  receivedToken=saved==token;
  return QStringLiteral("Confirmed corpus identity changed");
 });
 need(run.state==HorizonResetRun::State::Failed&&receivedToken,"engine refusal propagated with the exact token");
 need(QFileInfo::exists(defaultExtraCorpusDirectory()+"/corpus.bin")&&QFileInfo::exists(horizonChainDirectory(genesis))
      &&digest(walletFile)==walletDigest,"refused corpus reset preserves existing files");

 // A refusal (wallet file found in the chain) is reported once and not repeated.
 fill();put(horizonChainDirectory(genesis)+"/testnet/wallets/wallet.dat","SYNTHETIC-NOT-A-WALLET");
 need(requestHorizonReset(genesis,false),"request again");
 run=runPendingHorizonReset(genesis,profile,{});
 need(run.state==HorizonResetRun::State::Failed&&!horizonResetPending(genesis),"refusal reported once");
 need(QFileInfo::exists(horizonChainDirectory(genesis)+"/testnet/wallets/wallet.dat"),"nothing removed on refusal");

 // A request for another network or a damaged request removes nothing.
 put(horizonResetRequestFile(genesis),"{\"schema\":\"pgn-horizon-reset-1\",\"genesis\":\""+QByteArray(64,'b')+"\"}");
 need(runPendingHorizonReset(genesis,profile,{}).state==HorizonResetRun::State::Failed,"foreign request refused");
 need(QFileInfo::exists(horizonChainDirectory(genesis)+"/testnet/blocks/blk00000.dat"),"foreign request removed nothing");
 need(!requestHorizonReset("not-a-genesis",false),"bad genesis refused");
 std::cout<<"PASS reset request: deferred while a node runs, wallet always kept, corpus only on request, one attempt per request; checks="<<checks<<"\n";
 return 0;
}
