#pragma once
// Task 82 "Un seul Horizon" (Alex, 7 Dec 2026): two places only.
//  1. The portable UI folder (the release archive). It holds code, never data.
//  2. The Horizon home, %LOCALAPPDATA%\PGN on Windows and ~/.local/share/PGN on
//     Linux, for everything else: wallet, chain, engine and gateway state,
//     settings, installed versions, caches and the future extra corpus.
// horizonHome() is the ONLY place that decides where the home is. Change it
// there and every other path below follows.
#include <QCoreApplication>
#include <QDir>
#include <QDirIterator>
#include <QFileInfo>
#include <QRegularExpression>
#include <QSettings>
#include <QStandardPaths>
#include <QString>
#include <QStringList>

namespace pgn::app {

inline QString horizonOrganizationName(){
 const auto name=QCoreApplication::organizationName();
 return name.isEmpty()||name.contains('/')||name.contains('\\')||name.startsWith('.')?QStringLiteral("PGN"):name;
}
// THE one location function: %LOCALAPPDATA%\PGN on Windows, ~/.local/share/PGN
// on Linux (GenericDataLocation follows $XDG_DATA_HOME; Qt's test mode
// redirects it). "PGN" is the organisation name Horizon sets at start, so the
// state root below is exactly the AppLocalDataLocation earlier versions used.
// PGN_HORIZON_HOME (an absolute folder) overrides it for tests and studies.
inline QString horizonHome(){
 const auto forced=qEnvironmentVariable("PGN_HORIZON_HOME");
 if(!forced.isEmpty()&&QFileInfo(forced).isAbsolute())return QDir::cleanPath(forced);
 const auto base=QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation);
 if(base.isEmpty()||!QFileInfo(base).isAbsolute())return {};
 return QDir::cleanPath(base+"/"+horizonOrganizationName());
}

inline QString horizonApplicationName(){
 const auto name=QCoreApplication::applicationName();
 return name.isEmpty()||name.contains('/')||name.contains('\\')||name.startsWith('.')?QStringLiteral("PGN Horizon"):name;
}
// Versions (updates/), the mutable data root (data/<genesis>), engine state,
// Core profiles (node/), caches and vanity results. For the shipped program
// this is %LOCALAPPDATA%\PGN\PGN Horizon, the folder Horizon already used.
inline QString horizonStateRoot(){
 const auto home=horizonHome();
 return home.isEmpty()?QString{}:QDir(home).filePath(horizonApplicationName());
}
inline bool horizonGenesis(const QString& genesis){
 static const QRegularExpression digest("^[0-9a-fA-F]{64}$");
 return digest.match(genesis).hasMatch();
}
inline QString horizonNetworkKey(const QString& genesis){return genesis.toLower().left(16);}
// Core data folder (blocks, chain state). Never holds the wallet.
inline QString horizonChainDirectory(const QString& genesis){
 const auto home=horizonHome();
 if(home.isEmpty())return {};
 return horizonGenesis(genesis)?QDir(home).filePath("chain/"+horizonNetworkKey(genesis)):QDir(home).filePath("chain");
}
// Core -walletdir. Beside the chain, never inside it, so a reset of the chain
// can never reach a wallet.
inline QString horizonWalletRoot(){
 const auto home=horizonHome();
 return home.isEmpty()?QString{}:QDir(home).filePath("wallet");
}
inline QString horizonWalletDirectory(const QString& genesis){
 const auto root=horizonWalletRoot();
 if(root.isEmpty())return {};
 return horizonGenesis(genesis)?QDir(root).filePath(horizonNetworkKey(genesis)):root;
}
inline QString horizonCoreProfileDirectory(const QString& genesis,bool testnet){
 const auto state=horizonStateRoot();
 if(state.isEmpty())return {};
 const auto family=QDir(state).filePath(testnet?"node/testnet":"node/main");
 return horizonGenesis(genesis)?QDir(family).filePath(genesis.toLower()):family;
}
inline QString horizonEngineDirectory(const QString& genesis){
 const auto state=horizonStateRoot();
 return state.isEmpty()||!horizonGenesis(genesis)?QString{}:QDir(state).filePath("engine/"+genesis.toLower());
}
inline QString horizonCacheDirectory(){
 const auto state=horizonStateRoot();
 return state.isEmpty()?QString{}:QDir(state).filePath("cache");
}

// ---- Settings: one ini file in the home instead of the Windows registry or
// ~/.config. Qt builds the default QSettings file as <path>/<org>/<app>.ini,
// so with the home named after the organisation the file is
// %LOCALAPPDATA%\PGN\PGN Horizon.ini and every existing QSettings() call
// site keeps working unchanged.
inline QString horizonSettingsBase(){
 const auto home=horizonHome();
 if(home.isEmpty())return {};
 const QFileInfo info(home);
 return info.fileName()==horizonOrganizationName()?info.absolutePath():home;
}
inline QString horizonSettingsFile(){
 const auto base=horizonSettingsBase();
 if(base.isEmpty())return {};
 return QDir::cleanPath(base+"/"+horizonOrganizationName()+"/"+horizonApplicationName()+".ini");
}
// Copies the old settings (registry on Windows, ~/.config on Linux) into the
// ini file once. The old settings are read, never changed: a previous Horizon
// version started again still finds its own.
inline int importLegacyHorizonSettings(QSettings& legacy,QSettings& target){
 if(target.value("horizon/settings_imported").toBool())return 0;
 int copied=0;
 for(const auto& key:legacy.allKeys()){
  if(target.contains(key))continue;
  target.setValue(key,legacy.value(key));++copied;
 }
 target.setValue("horizon/settings_imported",true);
 target.setValue("horizon/settings_imported_keys",copied);
 target.sync();
 return copied;
}
// Call once, after the organisation and application names are set and before
// the first QSettings is constructed.
inline QString installHorizonSettings(){
 const auto base=horizonSettingsBase(),file=horizonSettingsFile();
 if(base.isEmpty()||file.isEmpty())return QStringLiteral("The Horizon folder is unavailable");
 if(!QDir().mkpath(QFileInfo(file).absolutePath()))return QStringLiteral("The Horizon settings folder cannot be created");
 // Open the old settings before redirecting Qt: on Linux the native format
 // is an ini file too and would otherwise follow the new path.
#ifdef Q_OS_WIN
 QSettings legacy(QSettings::NativeFormat,QSettings::UserScope,QCoreApplication::organizationName(),QCoreApplication::applicationName());
#else
 QSettings legacy(QDir(QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation))
     .filePath(QCoreApplication::organizationName()+"/"+QCoreApplication::applicationName()+".conf"),QSettings::IniFormat);
#endif
 QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,base);
 QSettings::setDefaultFormat(QSettings::IniFormat);
 if(QCoreApplication::organizationName().isEmpty())QCoreApplication::setOrganizationName(horizonOrganizationName());
 if(QCoreApplication::applicationName().isEmpty())QCoreApplication::setApplicationName(horizonApplicationName());
 QSettings target;
 if(QDir::cleanPath(target.fileName()).compare(file,Qt::CaseInsensitive)!=0)return QStringLiteral("The Horizon settings file is not where expected");
 if(!target.value("horizon/settings_imported").toBool())importLegacyHorizonSettings(legacy,target);
 return target.status()==QSettings::NoError?QString{}:QStringLiteral("The Horizon settings file cannot be written");
}

// ---- Extra corpus (Alex, 7 Dec 2026): a full node's optional research corpus,
// much bigger than the chain. Not built yet; only its place is reserved. By
// default it sits beside the chain; a setting can move it to another disk.
inline const char* extraCorpusSettingKey(){return "storage/extra_corpus_directory";}
inline QString defaultExtraCorpusDirectory(){
 const auto home=horizonHome();
 return home.isEmpty()?QString{}:QDir(home).filePath("extra-corpus");
}
inline bool horizonPathInside(const QString& path,const QString& folder){
 if(path.isEmpty()||folder.isEmpty())return false;
 const auto a=QDir::cleanPath(QFileInfo(path).absoluteFilePath()),b=QDir::cleanPath(QFileInfo(folder).absoluteFilePath());
#ifdef Q_OS_WIN
 constexpr auto sensitivity=Qt::CaseInsensitive;
#else
 constexpr auto sensitivity=Qt::CaseSensitive;
#endif
 return a.compare(b,sensitivity)==0||a.startsWith(b.endsWith('/')?b:b+"/",sensitivity);
}
// An empty text means the folder is acceptable.
inline QString validateExtraCorpusDirectory(const QString& folder){
 if(folder.isEmpty()||!QFileInfo(folder).isAbsolute())return QStringLiteral("Choose an absolute folder for the extra corpus.");
 const auto clean=QDir::cleanPath(QFileInfo(folder).absoluteFilePath());
 if(QDir(clean).isRoot()||horizonPathInside(QDir::homePath(),clean))return QStringLiteral("Choose a dedicated folder for the extra corpus, not a whole disk or your user folder.");
 const auto wallet=horizonWalletRoot();
 if(horizonPathInside(clean,wallet)||horizonPathInside(wallet,clean))return QStringLiteral("The extra corpus cannot share the wallet folder.");
 const auto home=horizonHome();
 if(horizonPathInside(home,clean))return QStringLiteral("The extra corpus cannot contain the Horizon folder.");
 if(horizonPathInside(clean,home)&&!horizonPathInside(clean,defaultExtraCorpusDirectory()))return QStringLiteral("Inside the Horizon folder the extra corpus keeps its own extra-corpus folder.");
 if(QFileInfo(clean).exists()&&!QFileInfo(clean).isDir())return QStringLiteral("The extra corpus needs a folder, not a file.");
 return {};
}
inline QString extraCorpusDirectory(const QSettings& settings){
 const auto chosen=settings.value(extraCorpusSettingKey()).toString();
 if(!chosen.isEmpty()&&validateExtraCorpusDirectory(chosen).isEmpty())return QDir::cleanPath(QFileInfo(chosen).absoluteFilePath());
 return defaultExtraCorpusDirectory();
}
inline QString extraCorpusDirectory(){return extraCorpusDirectory(QSettings(horizonSettingsFile(),QSettings::IniFormat));}
// An empty folder puts the corpus back in its default place. Nothing is moved.
inline QString setExtraCorpusDirectory(QSettings& settings,const QString& folder){
 if(folder.isEmpty()){settings.remove(extraCorpusSettingKey());settings.sync();return {};}
 const auto invalid=validateExtraCorpusDirectory(folder);
 if(!invalid.isEmpty())return invalid;
 settings.setValue(extraCorpusSettingKey(),QDir::cleanPath(QFileInfo(folder).absoluteFilePath()));settings.sync();
 return settings.status()==QSettings::NoError?QString{}:QStringLiteral("The setting could not be saved.");
}

// ---- "Repartir à zéro" (reset). Wipes the chain, the engine state and the
// caches; keeps the extra corpus unless asked; NEVER touches a wallet, the
// settings, the installed versions or the mining/gateway data (which holds
// the mining key). The caller must have stopped Core and the engine first.
struct HorizonResetResult {QStringList removed,kept;QString error;bool ok()const{return error.isEmpty();}};
// Removes a tree without ever following a link or a junction out of it.
inline bool removeTreeWithoutFollowingLinks(const QString& folder,QString& error){
 const QFileInfo top(folder);
 if(!top.exists()&&!top.isSymLink())return true;
 if(top.isSymLink()||top.isJunction()){
  if(QFile::remove(folder)||QDir().rmdir(folder))return true;
  error="Cannot remove the link "+folder;return false;
 }
 if(!top.isDir()){if(QFile::remove(folder))return true;error="Cannot remove "+folder;return false;}
 const auto entries=QDir(folder).entryInfoList(QDir::AllEntries|QDir::NoDotAndDotDot|QDir::Hidden|QDir::System);
 for(const auto& entry:entries){
  if(entry.isSymLink()||entry.isJunction()){
   if(!QFile::remove(entry.absoluteFilePath())&&!QDir().rmdir(entry.absoluteFilePath())){error="Cannot remove the link "+entry.absoluteFilePath();return false;}
  }else if(entry.isDir()){
   if(!removeTreeWithoutFollowingLinks(entry.absoluteFilePath(),error))return false;
  }else{
   QFile file(entry.absoluteFilePath());
   if(!file.remove()){file.setPermissions(file.permissions()|QFileDevice::WriteOwner);if(!file.remove()){error="Cannot remove "+entry.absoluteFilePath()+" (is Horizon's node still running?)";return false;}}
  }
 }
 if(!QDir().rmdir(folder)){error="Cannot remove "+folder;return false;}
 return true;
}
// Looks only at names (never opens a file) and never descends into a link.
inline bool treeHoldsWalletFile(const QString& folder){
 for(const auto& entry:QDir(folder).entryInfoList(QDir::AllEntries|QDir::NoDotAndDotDot|QDir::Hidden|QDir::System)){
  if(entry.isSymLink()||entry.isJunction())continue;
  if(entry.isDir()){if(treeHoldsWalletFile(entry.absoluteFilePath()))return true;}
  else if(entry.fileName().compare("wallet.dat",Qt::CaseInsensitive)==0)return true;
 }
 return false;
}
inline HorizonResetResult resetHorizonData(const QString& genesis,bool coreAndEngineStopped,bool includeExtraCorpus,const QString& extraCorpus){
 HorizonResetResult result;
 if(!coreAndEngineStopped){result.error="Stop the node and mining before starting from zero.";return result;}
 const auto home=horizonHome(),wallet=horizonWalletRoot();
 if(home.isEmpty()||wallet.isEmpty()||!horizonGenesis(genesis)){result.error="The Horizon folder or network is unknown.";return result;}
 QStringList targets{horizonChainDirectory(genesis),horizonEngineDirectory(genesis),horizonCacheDirectory()};
 if(includeExtraCorpus)targets.append(extraCorpus.isEmpty()?defaultExtraCorpusDirectory():extraCorpus);
 else result.kept.append(extraCorpus.isEmpty()?defaultExtraCorpusDirectory():extraCorpus);
 result.kept.append(wallet);
 // Check every target before removing anything.
 for(const auto& target:targets){
  const bool corpus=includeExtraCorpus&&target==targets.last();
  if(target.isEmpty()){result.error="A reset target is unknown.";return result;}
  if(horizonPathInside(target,wallet)||horizonPathInside(wallet,target)){result.error="Refused: "+target+" would reach the wallet folder.";return result;}
  if(!corpus&&(!horizonPathInside(target,home)||QDir::cleanPath(target)==QDir::cleanPath(home))){result.error="Refused: "+target+" is outside the Horizon folder.";return result;}
  if(corpus&&!validateExtraCorpusDirectory(target).isEmpty()){result.error="Refused: the extra corpus folder is not a dedicated folder.";return result;}
  const QFileInfo info(target);
  if(info.isSymLink()||info.isJunction()){result.error="Refused: "+target+" is a link.";return result;}
  // A wallet never belongs in these folders; if one is found, stop.
  if(info.isDir()&&treeHoldsWalletFile(target)){result.error="Refused: a wallet file was found in "+target+". Nothing was removed.";return result;}
 }
 for(const auto& target:targets){
  if(!QFileInfo::exists(target))continue;
  QString error;
  if(!removeTreeWithoutFollowingLinks(target,error)){result.error=error;return result;}
  result.removed.append(target);
 }
 return result;
}

}
