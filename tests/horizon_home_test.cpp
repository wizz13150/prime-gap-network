// Task 82: one Horizon home, settings in an ini file, extra corpus place, and
// "Repartir à zéro" that never reaches a wallet. Synthetic files only: no real
// wallet is created, opened or read.
#include "app/horizon_home.h"
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QFile>
#include <QProcess>
#include <QTemporaryDir>
#include <QUuid>
#include <iostream>

static int checks=0;
static void need(bool ok,const char* label){if(!ok){std::cerr<<"FAIL "<<label<<"\n";std::exit(1);}++checks;}
static void put(const QString& path,const QByteArray& bytes){
 QDir().mkpath(QFileInfo(path).absolutePath());QFile file(path);
 need(file.open(QIODevice::WriteOnly)&&file.write(bytes)==bytes.size(),"fixture write");
}
static QByteArray digest(const QString& path){QFile file(path);if(!file.open(QIODevice::ReadOnly))return {};return QCryptographicHash::hash(file.readAll(),QCryptographicHash::Sha256);}
// A link inside a reset folder that points at the wallet: removal must not follow it.
static bool makeLink(const QString& link,const QString& target){
#ifdef Q_OS_WIN
 return QProcess::execute("cmd.exe",{"/c","mklink","/J",QDir::toNativeSeparators(link),QDir::toNativeSeparators(target)})==0;
#else
 return QFile::link(target,link);
#endif
}

int main(int argc,char** argv){
 QCoreApplication app(argc,argv);
 QCoreApplication::setOrganizationName("PGN");QCoreApplication::setApplicationName("PGN Horizon");
 QTemporaryDir temp;need(temp.isValid(),"temporary folder");
 const auto local=QDir::cleanPath(temp.filePath("Local"));
 qputenv("PGN_HORIZON_HOME",QFile::encodeName(local+"/PGN"));
 using namespace pgn::app;
 const QString genesis(64,'a'),other(64,'b');

 // ---- Layout: everything under one home; the wallet beside the chain.
 const auto home=horizonHome();
 need(home==local+"/PGN","the home is the one function's folder");
 need(horizonStateRoot()==home+"/PGN Horizon","versions, data and engine stay in the folder Horizon already used");
 need(horizonChainDirectory(genesis)==home+"/chain/aaaaaaaaaaaaaaaa","chain per network");
 need(horizonWalletDirectory(genesis)==home+"/wallet/aaaaaaaaaaaaaaaa","wallet per network, beside the chain");
 need(!horizonPathInside(horizonWalletDirectory(genesis),horizonChainDirectory(genesis))&&
      !horizonPathInside(horizonChainDirectory(genesis),horizonWalletRoot()),"wallet and chain never contain each other");
 need(horizonChainDirectory(other)!=horizonChainDirectory(genesis)&&horizonWalletDirectory(other)!=horizonWalletDirectory(genesis),"networks are isolated");
 need(horizonCoreProfileDirectory(genesis,true)==horizonStateRoot()+"/node/testnet/"+genesis,"node profile in the home");
 need(horizonCoreProfileDirectory(genesis,false)!=horizonCoreProfileDirectory(genesis,true),"main and test profiles differ");
 need(horizonEngineDirectory(genesis)==horizonStateRoot()+"/engine/"+genesis&&horizonEngineDirectory("../x").isEmpty(),"engine folder, malformed genesis refused");
 need(!QFileInfo::exists(home),"computing paths creates nothing");
 qunsetenv("PGN_HORIZON_HOME");
 {
  // Without the override, the home is %LOCALAPPDATA%\PGN (Qt's generic data folder + organisation).
  const auto generic=QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation);
  need(horizonHome()==QDir::cleanPath(generic+"/PGN"),"default home is the generic data folder's PGN");
  need(horizonStateRoot()==QDir::cleanPath(QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation)),
       "state root is exactly where earlier versions kept versions and data");
 }
 qputenv("PGN_HORIZON_HOME",QFile::encodeName(local+"/PGN"));

 // ---- Settings: the ini file in the home; old settings imported once, never changed.
 need(horizonSettingsFile()==home+"/PGN Horizon.ini","settings file in the home");
 {
  const auto legacyPath=temp.filePath("legacy.ini"),targetPath=temp.filePath("target.ini");
  {QSettings legacy(legacyPath,QSettings::IniFormat);legacy.setValue("public/profileName","Alex");legacy.setValue("mining/cpuThreads/CPU/ALEX",6);legacy.sync();}
  const auto before=digest(legacyPath);
  QSettings legacy(legacyPath,QSettings::IniFormat),target(targetPath,QSettings::IniFormat);
  target.setValue("public/profileName","Kept");
  need(importLegacyHorizonSettings(legacy,target)==1,"one missing key imported");
  need(target.value("public/profileName").toString()=="Kept"&&target.value("mining/cpuThreads/CPU/ALEX").toInt()==6,"existing values win, missing ones copied");
  need(importLegacyHorizonSettings(legacy,target)==0,"import happens once");
  need(digest(legacyPath)==before,"old settings are left exactly as they were");
 }
 need(installHorizonSettings().isEmpty(),"settings installed");
 {
  QSettings settings;settings.setValue("records/expanded",true);settings.sync();
  need(QDir::cleanPath(settings.fileName())==horizonSettingsFile()&&settings.format()==QSettings::IniFormat,"every QSettings() now writes the ini in the home");
  need(QFileInfo::exists(horizonSettingsFile()),"ini file written");
 }

 // ---- Extra corpus: default beside the chain, a setting can move it to another disk.
 {
  QSettings settings(horizonSettingsFile(),QSettings::IniFormat);
  need(extraCorpusDirectory(settings)==home+"/extra-corpus","default extra corpus beside the chain");
  const auto disk=QDir::cleanPath(temp.filePath("OtherDisk/PGN-corpus"));
  need(setExtraCorpusDirectory(settings,disk).isEmpty(),"another disk accepted");
  need(extraCorpusDirectory(QSettings(horizonSettingsFile(),QSettings::IniFormat))==disk,"setting stored in the home ini");
  need(!setExtraCorpusDirectory(settings,horizonWalletDirectory(genesis)+"/corpus").isEmpty(),"never inside the wallet folder");
  need(!setExtraCorpusDirectory(settings,local).isEmpty(),"never a folder that contains the home");
  need(!setExtraCorpusDirectory(settings,"relative/corpus").isEmpty(),"absolute folder required");
  need(!setExtraCorpusDirectory(settings,QDir::rootPath()).isEmpty(),"never a whole disk");
  need(!setExtraCorpusDirectory(settings,home+"/chain/corpus").isEmpty(),"inside the home only its own folder");
  need(extraCorpusDirectory(settings)==disk,"refused choices keep the previous setting");
  need(setExtraCorpusDirectory(settings,{}).isEmpty()&&extraCorpusDirectory(settings)==home+"/extra-corpus","empty choice restores the default");
  settings.setValue(extraCorpusSettingKey(),horizonWalletRoot());
  need(extraCorpusDirectory(settings)==horizonWalletRoot()&&!validateExtraCorpusDirectory(extraCorpusDirectory(settings)).isEmpty(),
       "an invalid stored path stays visible and fails validation");
  settings.remove(extraCorpusSettingKey());settings.sync();
 }

 // ---- "Repartir à zéro".
 const QByteArray fakeWallet("SYNTHETIC TEST WALLET BYTES - NOT A WALLET");
 const auto walletFile=horizonWalletDirectory(genesis)+"/Test_Wallet/wallet.dat";
 const auto seed=[&]{
  put(horizonChainDirectory(genesis)+"/testnet/blocks/blk00000.dat","blocks");
  put(horizonChainDirectory(genesis)+"/testnet/chainstate/000001.ldb","state");
  put(horizonEngineDirectory(genesis)+"/cpu-controller/state.json","{}");
  put(horizonCacheDirectory()+"/number-lens-v1/x.bin","cache");
  put(home+"/extra-corpus/part-000.bin","corpus");
  put(horizonStateRoot()+"/data/"+genesis+"/runtime/gold-gateway/serve.json","{}");
  put(horizonStateRoot()+"/updates/aaaaaaaaaaaaaaaaaaaa/installation/current.json","{}");
 };
 seed();put(walletFile,fakeWallet);
 const auto walletDigest=digest(walletFile);
 auto reset=resetHorizonData(genesis,false,false,{});
 need(!reset.ok()&&QFileInfo::exists(horizonChainDirectory(genesis)),"refused while the node may run; nothing removed");
 reset=resetHorizonData(genesis,true,false,{});
 need(reset.ok(),"reset done");
 need(!QFileInfo::exists(horizonChainDirectory(genesis))&&!QFileInfo::exists(horizonEngineDirectory(genesis))&&!QFileInfo::exists(horizonCacheDirectory()),"chain, engine and cache wiped");
 need(QFileInfo::exists(home+"/extra-corpus/part-000.bin"),"extra corpus kept by default");
 need(digest(walletFile)==walletDigest,"wallet untouched");
 need(QFileInfo::exists(horizonStateRoot()+"/data/"+genesis+"/runtime/gold-gateway/serve.json")&&
      QFileInfo::exists(horizonStateRoot()+"/updates/aaaaaaaaaaaaaaaaaaaa/installation/current.json")&&QFileInfo::exists(horizonSettingsFile()),
      "mining data, versions and settings kept");
 need(reset.kept.contains(horizonWalletRoot()),"report lists the wallet as kept");
 seed();
 reset=resetHorizonData(genesis,true,true,{});
 need(!reset.ok()&&QFileInfo::exists(home+"/extra-corpus/part-000.bin")&&digest(walletFile)==walletDigest,"path-only reset cannot wipe the corpus");
 // Extra corpus on another disk.
 const auto disk=QDir::cleanPath(temp.filePath("OtherDisk/PGN-corpus"));put(disk+"/part.bin","corpus");
 need(resetHorizonData(genesis,true,false,disk).ok()&&QFileInfo::exists(disk+"/part.bin"),"corpus elsewhere kept by default");
 need(!resetHorizonData(genesis,true,true,disk).ok()&&QFileInfo::exists(disk+"/part.bin"),"external corpus also requires an identity confirmation");
 need(!resetHorizonData(genesis,true,true,horizonWalletRoot()).ok()&&digest(walletFile)==walletDigest,"a corpus path pointing at the wallet is refused");
 need(!resetHorizonData(genesis,true,true,QDir::rootPath()).ok(),"a corpus path that is a whole disk is refused");
 // A wallet file found where it never belongs: stop, remove nothing.
 seed();put(horizonChainDirectory(genesis)+"/testnet/wallets/Old/wallet.dat",fakeWallet);
 reset=resetHorizonData(genesis,true,false,{});
 need(!reset.ok()&&QFileInfo::exists(horizonChainDirectory(genesis)+"/testnet/wallets/Old/wallet.dat")&&QFileInfo::exists(horizonCacheDirectory()),"wallet inside the chain folder: nothing removed");
 QFile::remove(horizonChainDirectory(genesis)+"/testnet/wallets/Old/wallet.dat");
 // A link from the chain folder to the wallet folder is removed, never followed.
 need(makeLink(horizonChainDirectory(genesis)+"/testnet/link-to-wallet",horizonWalletDirectory(genesis)),"link fixture");
 reset=resetHorizonData(genesis,true,false,{});
 need(reset.ok()&&!QFileInfo::exists(horizonChainDirectory(genesis))&&digest(walletFile)==walletDigest,"links are removed without following them");
 need(!resetHorizonData("not-a-genesis",true,false,{}).ok(),"unknown network refused");
 std::cout<<"PASS Horizon home layout, ini settings and one-time import, extra corpus setting, reset keeps wallet and corpus; checks="<<checks<<"\n";
 return 0;
}
