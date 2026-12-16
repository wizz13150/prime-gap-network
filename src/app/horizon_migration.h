#pragma once
// Task 82, Beta 70 first launch: bring the data that earlier versions left in
// other places (Windows Temp, the portable folder, %APPDATA%\PGNCore,
// ~/.config) into the Horizon home (horizon_home.h).
//
// Rules (Alex, 7 Dec 2026):
//  - COPY, verify every file (size and SHA-256), then switch. The old place is
//    never changed or deleted: it stays as the backup and lets Beta 69 run
//    again on its own data after a rollback.
//  - Wallet files are copied as bytes and hashed; nothing here opens or
//    interprets them. An occupied wallet target is never written to.
//  - Nothing is done while the old node may be running, and nothing during the
//    updater's health check (the updater expects the old paths back).
#include "app/horizon_home.h"
#include <QByteArray>
#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QStorageInfo>
#include <QString>
#include <QStringList>
#include <algorithm>
#include <functional>
#include <optional>
#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#elif defined(Q_OS_LINUX)
#include <csignal>
#include <cerrno>
#endif

namespace pgn::app {

inline constexpr auto HorizonMigrationSchema="pgn-horizon-migration-1";

struct MigratedFile {QString relative;qint64 size{};QByteArray sha256;};
struct TreeCopy {
 QString from,to,error;qint64 files{},bytes{};QByteArray manifestSha256;
 bool createdHere{};
 bool ok()const{return error.isEmpty();}
 QJsonObject json()const{return {{"from",from},{"to",to},{"files",files},{"bytes",QString::number(bytes)},
  {"manifest_sha256",QString::fromLatin1(manifestSha256.toHex())}};}
};

inline bool migrationSkipsFile(const QString& relative){
 const auto name=QFileInfo(relative).fileName().toLower();
 // Process locks and Core's per-run credentials are recreated on start.
 return name.endsWith(".lock")||name==".cookie"||name.endsWith(".pid");
}
inline bool migrationExcluded(const QString& relative,const QStringList& excluded){
 for(const auto& prefix:excluded)
  if(relative.compare(prefix,Qt::CaseInsensitive)==0||relative.startsWith(prefix+"/",Qt::CaseInsensitive))return true;
 return false;
}
struct ScannedFile {QString relative;qint64 size{};qint64 modifiedMs{};};
// Lists the files of a tree. Links and junctions are refused: a copy must not
// pull another folder's content (or a wallet elsewhere) into the home.
inline std::optional<QList<ScannedFile>> scanMigrationTree(const QString& root,const QStringList& excluded,QString& error){
 QList<ScannedFile> files;
 const QFileInfo top(root);
 if(top.isSymLink()||top.isJunction()){error="The folder "+root+" is a link; it is left where it is.";return std::nullopt;}
 if(!top.isDir()){error="The folder "+root+" is missing.";return std::nullopt;}
 QDirIterator walk(root,QDir::AllEntries|QDir::NoDotAndDotDot|QDir::Hidden|QDir::System,QDirIterator::Subdirectories);
 const QDir base(root);
 while(walk.hasNext()){
  walk.next();const auto info=walk.fileInfo();
  const auto relative=base.relativeFilePath(info.absoluteFilePath());
  if(migrationExcluded(relative,excluded))continue;
  if(info.isSymLink()||info.isJunction()){error="The folder "+root+" contains a link ("+relative+"); it is left where it is.";return std::nullopt;}
  if(info.isDir())continue;
  if(migrationSkipsFile(relative))continue;
  files.append({relative,info.size(),info.lastModified().toMSecsSinceEpoch()});
 }
 std::sort(files.begin(),files.end(),[](const auto& a,const auto& b){return a.relative<b.relative;});
 return files;
}
inline std::optional<QByteArray> hashMigrationFile(const QString& path,qint64& size){
 QFile file(path);if(!file.open(QIODevice::ReadOnly))return std::nullopt;
 QCryptographicHash hash(QCryptographicHash::Sha256);size=0;
 while(true){const auto chunk=file.read(1<<20);if(chunk.isEmpty())break;hash.addData(chunk);size+=chunk.size();}
 if(file.error()!=QFileDevice::NoError)return std::nullopt;
 return hash.result();
}
// Copies a tree into a staging folder, file by file, as raw bytes; verifies
// every target file against the source (size and SHA-256); then checks that
// no source file changed meanwhile. The source is only read.
inline TreeCopy copyVerifiedTree(const QString& source,const QString& staging,const QStringList& excluded={},
                                 const std::function<void(qint64,qint64)>& progress={}){
 TreeCopy result;result.from=QDir::cleanPath(source);result.to=QDir::cleanPath(staging);
 QString error;const auto before=scanMigrationTree(source,excluded,error);
 if(!before){result.error=error;return result;}
 if(QFileInfo::exists(staging)){result.error="The staging folder "+staging+" already exists.";return result;}
 if(!QDir().mkpath(QFileInfo(staging).absolutePath())||!QDir().mkdir(staging)){
  result.error="Cannot create "+staging;return result;
 }
 result.createdHere=true;
 qint64 total=0;for(const auto& f:*before)total+=f.size;
 QList<MigratedFile> copied;qint64 done=0;
 // Empty folders are kept too (Core and the engine expect some to exist).
 {QDirIterator dirs(source,QDir::Dirs|QDir::NoDotAndDotDot|QDir::Hidden,QDirIterator::Subdirectories);const QDir base(source);
  while(dirs.hasNext()){dirs.next();const auto relative=base.relativeFilePath(dirs.fileInfo().absoluteFilePath());
   if(!migrationExcluded(relative,excluded)&&!dirs.fileInfo().isSymLink()&&!dirs.fileInfo().isJunction())QDir().mkpath(QDir(staging).filePath(relative));}}
 for(const auto& entry:*before){
  const auto from=QDir(source).filePath(entry.relative),to=QDir(staging).filePath(entry.relative);
  if(!QDir().mkpath(QFileInfo(to).absolutePath())){result.error="Cannot create the folder for "+entry.relative;return result;}
  QFile in(from),out(to);
  if(!in.open(QIODevice::ReadOnly)){result.error="Cannot read "+from+" (is it still in use?)";return result;}
  if(!out.open(QIODevice::WriteOnly|QIODevice::NewOnly)){result.error="Cannot write "+to;return result;}
  QCryptographicHash hash(QCryptographicHash::Sha256);qint64 size=0;
  while(true){
   const auto chunk=in.read(1<<20);if(chunk.isEmpty())break;
   if(out.write(chunk)!=chunk.size()){result.error="Writing "+to+" failed (disk full?)";return result;}
   hash.addData(chunk);size+=chunk.size();done+=chunk.size();
   if(progress)progress(done,total);
  }
  if(in.error()!=QFileDevice::NoError||!out.flush()){result.error="Copying "+entry.relative+" failed";return result;}
  out.close();in.close();
  copied.append({entry.relative,size,hash.result()});
 }
 // Verification pass: read every copy back.
 QCryptographicHash manifest(QCryptographicHash::Sha256);
 for(const auto& file:copied){
  qint64 size=0;const auto digest=hashMigrationFile(QDir(staging).filePath(file.relative),size);
  if(!digest||size!=file.size||*digest!=file.sha256){result.error="Verification failed for "+file.relative+"; the old copy is kept and used.";return result;}
  manifest.addData(file.relative.toUtf8()+'\0'+QByteArray::number(file.size)+'\0'+file.sha256);
  ++result.files;result.bytes+=file.size;
 }
 // A writer in the old place during the copy makes the copy stale: refuse.
 const auto after=scanMigrationTree(source,excluded,error);
 if(!after||after->size()!=before->size()){result.error="The old folder changed while it was copied; try again with Horizon's node stopped.";return result;}
 for(qsizetype i=0;i<before->size();++i){
  const auto& a=(*before)[i];const auto& b=(*after)[i];
  if(a.relative!=b.relative||a.size!=b.size||a.modifiedMs!=b.modifiedMs){result.error="The old folder changed while it was copied ("+a.relative+").";return result;}
 }
 result.manifestSha256=manifest.result();
 return result;
}
inline bool migrationFolderEmpty(const QString& folder){
 const QFileInfo info(folder);
 return !info.exists()||(info.isDir()&&QDir(folder).entryList(QDir::AllEntries|QDir::NoDotAndDotDot|QDir::Hidden|QDir::System).isEmpty());
}
// Moves an occupied (non-wallet) target aside instead of overwriting it.
inline QString setMigrationTargetAside(const QString& target,const QString& stamp){
 if(migrationFolderEmpty(target)){if(QFileInfo::exists(target))QDir().rmdir(target);return {};}
 const auto aside=target+".before-migration-"+stamp;
 return QDir().rename(target,aside)?aside:QString{};
}

// True when the process number is alive (conservative: unknown counts as alive).
inline bool migrationProcessAlive(qint64 pid){
 if(pid<=0)return false;
#ifdef Q_OS_WIN
 const auto handle=OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION,FALSE,DWORD(pid));
 if(!handle)return GetLastError()!=ERROR_INVALID_PARAMETER;
 DWORD code=0;const bool alive=!GetExitCodeProcess(handle,&code)||code==STILL_ACTIVE;
 CloseHandle(handle);return alive;
#elif defined(Q_OS_LINUX)
 return ::kill(pid_t(pid),0)==0||errno!=ESRCH;
#else
 return true;
#endif
}
inline std::optional<QJsonObject> readSmallJson(const QString& path,qint64 limit=32768){
 QFile file(path);if(!file.open(QIODevice::ReadOnly)||file.size()>limit)return std::nullopt;
 QJsonParseError error{};const auto document=QJsonDocument::fromJson(file.readAll(),&error);
 if(error.error!=QJsonParseError::NoError||!document.isObject())return std::nullopt;
 return document.object();
}
inline bool writeSmallJson(const QString& path,const QJsonObject& value){
 if(!QDir().mkpath(QFileInfo(path).absolutePath()))return false;
 QSaveFile file(path);const auto bytes=QJsonDocument(value).toJson(QJsonDocument::Indented);
 return file.open(QIODevice::WriteOnly)&&file.write(bytes)==bytes.size()&&file.commit();
}

struct HorizonMigrationRequest {
 QString genesis;bool testnet{true};
 QString oldDataRoot;     // data folder used until now when it is not newDataRoot (ALEX: Temp)
 QString newDataRoot;     // <state>/data/<genesis>
 QString oldProfileDir;   // folder holding the current wallet-core.json (may be empty)
 QString newProfileDir;   // <state>/node/<chain>/<genesis>
 QString chainTarget;     // <home>/chain/<g16>
 QString walletTarget;    // <home>/wallet/<g16>
 QString journal;         // <state>/migration/<genesis>.json
 QString stamp;           // UTC stamp for set-aside names (tests pin it)
 qint64 marginBytes{qint64(512)*1024*1024};
};
struct HorizonMigrationOutcome {
 enum class State {NothingToDo,Switched,AlreadySwitched,Deferred,Failed} state{State::NothingToDo};
 QString message;QString dataRoot;QString profileDir;QJsonObject journal;
};
inline QString migrationStateName(HorizonMigrationOutcome::State s){
 switch(s){case HorizonMigrationOutcome::State::Switched:return "switched";case HorizonMigrationOutcome::State::AlreadySwitched:return "already_switched";
  case HorizonMigrationOutcome::State::Deferred:return "deferred";case HorizonMigrationOutcome::State::Failed:return "failed";default:return "nothing_to_do";}
}
inline std::optional<QJsonObject> switchedHorizonMigration(const QString& journal,const QString& genesis){
 auto value=readSmallJson(journal,262144);
 const auto matches=[&](const QJsonObject& record){
  return record.value("schema")==HorizonMigrationSchema&&
         record.value("genesis_hash").toString().compare(genesis,Qt::CaseInsensitive)==0;
 };
 if(!value||!matches(*value))return std::nullopt;
 // A later move of the chain must not undo the already committed data move.
 if(value->value("state")=="copying")value=value->value("previous").toObject();
 if(value->value("state")!="switched"||!matches(*value))return std::nullopt;
 return value;
}
// After a switch, an old explicit data folder (a shortcut or updater argument
// that still names it) is redirected to the migrated copy.
inline bool migratedFromDataRoot(const QString& journal,const QString& genesis,const QString& oldDataRoot){
 const auto value=switchedHorizonMigration(journal,genesis);
 if(!value||oldDataRoot.isEmpty())return false;
 const auto data=value->value("data").toObject();
 return !data.isEmpty()&&QDir::cleanPath(data.value("from").toString()).compare(QDir::cleanPath(QFileInfo(oldDataRoot).absoluteFilePath()),Qt::CaseInsensitive)==0;
}
// Worker settings in the data folder may name folders inside it with absolute
// paths (for example --state-root). In the copy they must name the copy.
// Node profiles (wallet-core*, wallet-owned*) are left exactly as they were.
inline int rewriteMovedDataReferences(const QString& copy,const QString& oldRoot,const QString& newRoot){
 const auto from=QDir::cleanPath(QFileInfo(oldRoot).absoluteFilePath()),to=QDir::cleanPath(newRoot);
 int changed=0;
 std::function<QJsonValue(const QJsonValue&,bool&)> replace=[&](const QJsonValue& value,bool& touched)->QJsonValue{
  if(value.isObject()){auto object=value.toObject();for(auto it=object.begin();it!=object.end();++it)it.value()=replace(it.value(),touched);return object;}
  if(value.isArray()){auto array=value.toArray();for(qsizetype i=0;i<array.size();++i)array[i]=replace(array.at(i),touched);return array;}
  if(!value.isString())return value;
  const auto text=value.toString();const auto normal=QDir::fromNativeSeparators(text);
  if(normal.compare(from,Qt::CaseInsensitive)==0){touched=true;return to;}
  if(normal.startsWith(from+"/",Qt::CaseInsensitive)){touched=true;return to+normal.mid(from.size());}
  return value;
 };
 for(const auto* folder:{"testnet/ui-runtime","ui-runtime"}){
  const QDir settings(QDir(copy).filePath(QString::fromLatin1(folder)));
  for(const auto& name:settings.entryList({"*.json"},QDir::Files)){
   if(name.startsWith("wallet-core",Qt::CaseInsensitive)||name.startsWith("wallet-owned",Qt::CaseInsensitive))continue;
   const auto path=settings.filePath(name);const auto value=readSmallJson(path,1<<20);
   if(!value)continue;bool touched=false;const auto next=replace(*value,touched).toObject();
   if(touched&&writeSmallJson(path,next))++changed;
  }
 }
 return changed;
}
inline qint64 migrationTreeBytes(const QString& root,const QStringList& excluded){
 QString error;const auto files=scanMigrationTree(root,excluded,error);
 if(!files)return -1;qint64 total=0;for(const auto& f:*files)total+=f.size;return total;
}

// A crash can leave complete trees beside a partial one. A journal alone does
// not certify the contents. Check both the old and staged bytes again.
inline std::optional<TreeCopy> verifiedMigrationStage(const QString& source,const QString& staging,
                                                       const QStringList& excluded,bool& incomplete){
 incomplete=false;
 QString error;
 const auto before=scanMigrationTree(source,excluded,error),copy=scanMigrationTree(staging,{},error);
 if(!before||!copy||copy->size()>before->size())return std::nullopt;
 QCryptographicHash manifest(QCryptographicHash::Sha256);
 TreeCopy result;result.from=QDir::cleanPath(source);result.to=QDir::cleanPath(staging);
 const QDir origin(source),target(staging);
 // Also check empty directories, links and transient files omitted by the normal scan.
 QDirIterator entries(staging,QDir::AllEntries|QDir::NoDotAndDotDot|QDir::Hidden|QDir::System,QDirIterator::Subdirectories);
 while(entries.hasNext()){
  const auto path=target.relativeFilePath(entries.next());const auto entry=entries.fileInfo();
  if(entry.isSymLink()||entry.isJunction()||migrationExcluded(path,excluded)||
     (entry.isDir()?!QFileInfo(origin.filePath(path)).isDir():!entry.isFile()||migrationSkipsFile(path)))return std::nullopt;
 }
 bool partial=copy->size()<before->size();
 QDirIterator dirs(source,QDir::Dirs|QDir::NoDotAndDotDot|QDir::Hidden,QDirIterator::Subdirectories);
 while(dirs.hasNext()){
  const auto path=origin.relativeFilePath(dirs.next());
  if(!migrationExcluded(path,excluded)&&!QFileInfo(target.filePath(path)).isDir())partial=true;
 }
 qsizetype i=0;
 for(const auto& staged:*copy){
  while(i<before->size()&&(*before)[i].relative<staged.relative)++i;
  if(i==before->size())return std::nullopt;
  const auto& file=(*before)[i++];
  if(file.relative!=staged.relative||file.size<staged.size)return std::nullopt;
  // A partial file must be an exact prefix. Never reclaim a divergent copy.
  QFile old(origin.filePath(file.relative)),now(target.filePath(file.relative));
  if(!old.open(QIODevice::ReadOnly)||!now.open(QIODevice::ReadOnly))return std::nullopt;
  QCryptographicHash digest(QCryptographicHash::Sha256);
  qint64 checked=0;
  while(checked<staged.size){
   const auto chunk=now.read(std::min<qint64>(staged.size-checked,1<<20));
   if(chunk.isEmpty()||old.read(chunk.size())!=chunk)return std::nullopt;
   digest.addData(chunk);checked+=chunk.size();
  }
  if(old.error()!=QFileDevice::NoError||now.error()!=QFileDevice::NoError||!now.atEnd())return std::nullopt;
  if(file.size!=checked)partial=true;
  manifest.addData(file.relative.toUtf8()+'\0'+QByteArray::number(checked)+'\0'+digest.result());
  ++result.files;result.bytes+=checked;
 }
 const auto after=scanMigrationTree(source,excluded,error);
 if(!after||after->size()!=before->size())return std::nullopt;
 for(qsizetype j=0;j<before->size();++j){
  const auto& a=(*before)[j];const auto& b=(*after)[j];
  if(a.relative!=b.relative||a.size!=b.size||a.modifiedMs!=b.modifiedMs)return std::nullopt;
 }
 incomplete=partial;
 result.manifestSha256=manifest.result();
 return result;
}

inline HorizonMigrationOutcome runHorizonMigration(const HorizonMigrationRequest& r){
 using State=HorizonMigrationOutcome::State;
 HorizonMigrationOutcome out;out.dataRoot=r.newDataRoot;out.profileDir=r.oldProfileDir;
 if(!horizonGenesis(r.genesis)||r.newDataRoot.isEmpty()||r.newProfileDir.isEmpty()||r.chainTarget.isEmpty()||r.walletTarget.isEmpty()||r.journal.isEmpty()){
  out.state=State::Failed;out.message="Migration paths are incomplete";return out;
 }
 // A previous switch is kept in the record; later runs only add to it.
 const auto previous=switchedHorizonMigration(r.journal,r.genesis);
 const auto stamp=r.stamp.isEmpty()?QDateTime::currentDateTimeUtc().toString("yyyyMMdd-HHmmss"):r.stamp;
 const auto clean=[](const QString& p){return p.isEmpty()?QString{}:QDir::cleanPath(QFileInfo(p).absoluteFilePath());};
 const auto same=[&](const QString& a,const QString& b){return !a.isEmpty()&&!b.isEmpty()&&clean(a).compare(clean(b),Qt::CaseInsensitive)==0;};
 QJsonObject journal{{"schema",HorizonMigrationSchema},{"genesis_hash",r.genesis.toLower()},{"chain",r.testnet?"test":"main"},
  {"started_utc",QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs)},{"old_copies_kept",true}};
 QJsonArray notes;

 // Before the first rename record that a retry must never replace a final
 // directory. Keep state=copying so the previous committed redirect still works.
 const auto interrupted=readSmallJson(r.journal,262144);
 const QFileInfo receipt(r.journal);
 if(receipt.isSymLink()||receipt.isJunction()||
    (receipt.exists()&&(!interrupted||interrupted->value("schema")!=HorizonMigrationSchema||
     interrupted->value("genesis_hash").toString().compare(r.genesis,Qt::CaseInsensitive)!=0||
     (interrupted->value("state")!="switched"&&interrupted->value("state")!="copying"&&
      interrupted->value("state")!="failed")))){
  out.state=State::Deferred;out.message="Migration record unreadable or unrelated. Both copies are kept.";return out;
 }
 const QJsonObject paths{{"old_data",clean(r.oldDataRoot)},{"data",clean(r.newDataRoot)},
  {"old_profile",clean(r.oldProfileDir)},{"profile",clean(r.newProfileDir)},
  {"chain",clean(r.chainTarget)},{"wallet",clean(r.walletTarget)},{"testnet",r.testnet}};
 const auto profileDigest=[](const QJsonObject& value){
  return QString::fromLatin1(QCryptographicHash::hash(QJsonDocument(value).toJson(QJsonDocument::Compact),
                                                      QCryptographicHash::Sha256).toHex());
 };
 if(interrupted&&(interrupted->value("state")=="copying"||interrupted->value("state")=="failed")){
  const auto phase=interrupted->value("switch_phase").toString();
  // Legacy receipts cannot distinguish a pre-existing target from one that has
  // already taken its final name. In doubt preserve both copies.
  const bool legacy=phase.isEmpty()&&
    ((!previous&&!r.oldDataRoot.isEmpty()&&!migrationFolderEmpty(r.newDataRoot))||
     !migrationFolderEmpty(r.chainTarget)||!migrationFolderEmpty(r.walletTarget));
  if(legacy||(!phase.isEmpty()&&phase!="staging")){
   out.state=State::Deferred;out.message="Interrupted folder switch; both copies are kept for review.";
   if(phase!="profile"||interrupted->value("state")!="copying"||interrupted->value("paths")!=paths||
      interrupted->value("schema")!=HorizonMigrationSchema||interrupted->value("genesis_hash")!=r.genesis.toLower())return out;
   const auto installed=readSmallJson(r.newProfileDir+"/wallet-core.json");
   if(!installed||profileDigest(*installed)!=interrupted->value("expected_profile").toString()||
      installed->value("genesis_hash").toString().compare(r.genesis,Qt::CaseInsensitive)!=0)return out;
   if(!interrupted->value("staging").isObject()||
      interrupted->value("profile").toObject().value("to").toString()!=clean(r.newProfileDir)||
      QFileInfo::exists(r.newProfileDir+"/wallet-owned.json")||
      QFileInfo::exists(r.newProfileDir+"/wallet-launch-intent.json"))return out;
   const auto pending=interrupted->value("staging").toObject();
   for(const auto& target:{r.newDataRoot,r.chainTarget,r.walletTarget}){
    const auto temp=clean(target)+".migrating";
    if(!pending.contains(temp))continue;
    const QFileInfo dir(target);
    if(!dir.isDir()||dir.isSymLink()||dir.isJunction()||QFileInfo::exists(temp))return out;
   }
   // The profile commit was the last missing operation. Repair only its
   // receipt, never recopy from a snapshot over later wallet or chain progress.
   auto done=*interrupted;
   done.remove("switch_phase");done.remove("expected_profile");done.remove("paths");
   done.insert("state","switched");
   done.insert("switched_utc",QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs));
   if(!writeSmallJson(r.journal,done))return out;
   out.state=State::Switched;out.profileDir=r.newProfileDir;out.journal=done;out.message.clear();return out;
  }
 }
 journal.insert("switch_phase","staging");
 // ---- What has to move?
 const bool moveData=!r.oldDataRoot.isEmpty()&&!same(r.oldDataRoot,r.newDataRoot)&&QFileInfo(r.oldDataRoot).isDir()&&
                     !migratedFromDataRoot(r.journal,r.genesis,r.oldDataRoot);
 // The node profile in use: the new one once it exists, else the old one.
 const bool newProfileExists=QFileInfo::exists(r.newProfileDir+"/wallet-core.json");
 const auto profileSource=newProfileExists?r.newProfileDir:(same(r.oldProfileDir,r.newProfileDir)?QString{}:r.oldProfileDir);
 std::optional<QJsonObject> profile;
 if(!profileSource.isEmpty())profile=readSmallJson(profileSource+"/wallet-core.json");
 if(profile&&profile->value("genesis_hash").toString().compare(r.genesis,Qt::CaseInsensitive)!=0)profile.reset();
 const bool moveProfile=profile.has_value()&&!newProfileExists;
 QString oldChain,oldWallets;bool moveChain=false;
 if(profile&&!profile->contains("wallet_directory")){
  oldChain=clean(profile->value("data_directory").toString());
  if(!oldChain.isEmpty()&&QFileInfo(oldChain).isDir()&&!same(oldChain,r.chainTarget)&&!horizonPathInside(oldChain,horizonHome()+"/chain")){
   const auto network=r.testnet?oldChain+"/testnet":oldChain;
   if(QFileInfo(network+"/wallets").isDir())oldWallets=network+"/wallets";
   if(oldWallets.isEmpty()&&QFileInfo::exists(network+"/wallet.dat"))
    notes.append("The node keeps an old-style wallet.dat beside its chain; chain and wallet stay where they are.");
   else if(!migrationFolderEmpty(r.walletTarget))
    notes.append("The Horizon wallet folder is already in use; nothing is copied into it, chain and wallet stay where they are.");
   else moveChain=true;
  }
 }
 if(newProfileExists)out.profileDir=r.newProfileDir;
 if(!moveData&&!moveProfile&&!moveChain){
  if(previous){out.state=State::AlreadySwitched;out.journal=*previous;}
  else out.state=State::NothingToDo;
  return out;
 }

 // ---- Preconditions: the old node must be stopped, nothing half-launched.
 if(profile){
  if(QFileInfo::exists(profileSource+"/wallet-launch-intent.json")){out.state=State::Deferred;out.message="A node launch was interrupted; the move waits for the next start.";return out;}
  if(const auto owner=readSmallJson(profileSource+"/wallet-owned.json",8192)){
   if(migrationProcessAlive(owner->value("pid").toString().toLongLong())){out.state=State::Deferred;out.message="The node from the previous session is still running; the move waits until it stops.";return out;}
  }
 }
 // ---- Disk space: the old copies stay, so the new ones need room.
 qint64 needed=0;
 const QStringList chainExcluded{r.testnet?"testnet/wallets":"wallets"};
 if(moveData){const auto n=migrationTreeBytes(r.oldDataRoot,{});if(n<0){out.state=State::Failed;out.message="The old data folder cannot be read";return out;}needed+=n;}
 if(moveChain){
  const auto c=migrationTreeBytes(oldChain,chainExcluded),w=oldWallets.isEmpty()?0:migrationTreeBytes(oldWallets,{});
  if(c<0||w<0){moveChain=false;notes.append("The node folder contains links or cannot be read; it stays where it is.");}
  else needed+=c+w;
 }
 const auto home=horizonHome();QDir().mkpath(home);
 const auto dataStaging=r.newDataRoot+".migrating",chainStaging=r.chainTarget+".migrating",walletStaging=r.walletTarget+".migrating";
 QJsonObject stages;
 if(moveData)stages.insert(clean(dataStaging),clean(r.oldDataRoot));
 if(moveChain)stages.insert(clean(chainStaging),oldChain);
 if(moveChain&&!oldWallets.isEmpty())stages.insert(clean(walletStaging),oldWallets);
 const bool sameAttempt=interrupted&&interrupted->value("schema")==HorizonMigrationSchema&&
   interrupted->value("genesis_hash")==r.genesis.toLower()&&interrupted->value("state")=="copying"&&
   interrupted->value("staging")==stages;
 journal.insert("staging",stages);
 QHash<QString,TreeCopy> reusable;
 QStringList incomplete;
 for(auto it=stages.constBegin();it!=stages.constEnd();++it){
  const auto stage=it.key();const auto source=it.value().toString();
  const QFileInfo info(stage);
  if(!info.exists()&&!info.isSymLink()&&!info.isJunction())continue;
  const auto path=info.canonicalFilePath();
  bool protectedPath=!sameAttempt||!info.isDir()||info.isSymLink()||info.isJunction()||
       path.isEmpty()||!horizonPathInside(path,QFileInfo(home).canonicalFilePath());
  for(const auto& original:{r.oldDataRoot,profileSource,oldChain,oldWallets}){
   if(original.isEmpty())continue;
   const auto prior=QFileInfo(original).canonicalFilePath();
   protectedPath|=horizonPathInside(path,prior)||horizonPathInside(prior,path);
  }
  if(protectedPath){out.state=State::Deferred;out.message="An unrecognised migration folder was left untouched: "+stage;return out;}
  bool partial=false;
  const auto ready=verifiedMigrationStage(source,stage,same(stage,chainStaging)?chainExcluded:QStringList{},partial);
  if(!ready){out.state=State::Deferred;out.message="The interrupted migration differs from its source: "+stage;return out;}
  if(partial)incomplete.append(stage);
  else{reusable.insert(stage,*ready);needed-=ready->bytes;}
 }
 for(const auto& stage:incomplete)if(!removeTreeWithoutFollowingLinks(stage,out.message)){
  out.state=State::Deferred;return out;
 }
 // Re-query the volume after reclaiming this interrupted attempt's incomplete
 // staging. Never infer physical free space from the lengths of removed files.
 const QStorageInfo volume(home);
 if(volume.isValid()&&volume.bytesAvailable()>=0&&volume.bytesAvailable()<needed+r.marginBytes){
  out.state=State::Deferred;out.message=QString("Not enough free space to copy %1 MB into the Horizon folder; the old places stay in use.").arg(needed/1000000);return out;
 }
 if(previous){
  journal.insert("previous",*previous);
  if(previous->contains("data"))journal.insert("data",previous->value("data"));
 }
 journal.insert("state","copying");
 if(!writeSmallJson(r.journal,journal)){out.state=State::Failed;out.message="Cannot record migration staging";return out;}

 // ---- Copy and verify everything into staging folders first.
 TreeCopy data,chain,wallets;
 const auto fail=[&](const QString& message,const QStringList& staging){
  if(journal.value("switch_phase")!="staging"){
   out.state=State::Failed;out.message=message;return out;
  }
  for(const auto& s:staging){
   const auto stage=clean(s);
   if(!stages.contains(stage)||!QFileInfo::exists(stage))continue;
   const bool createdHere=(data.createdHere&&clean(data.to)==stage)||
       (chain.createdHere&&clean(chain.to)==stage)||(wallets.createdHere&&clean(wallets.to)==stage);
   if(!createdHere&&!reusable.contains(stage))continue;
   bool partial=false;
   const auto source=stages.value(stage).toString();
   if(verifiedMigrationStage(source,stage,same(stage,chainStaging)?chainExcluded:QStringList{},partial)){
    QString ignored;removeTreeWithoutFollowingLinks(stage,ignored);
   }else if(createdHere){
    // Retain a faulty copy for diagnosis, without consuming the next attempt's name.
    const auto kept=stage+".failed-"+stamp;
    if(QDir().rename(stage,kept))notes.append("Kept interrupted copy: "+kept);
   }
  }
  // A failed attempt never hides an earlier, completed switch.
  if(previous)writeSmallJson(r.journal,*previous);
  else{journal.insert("state","failed");journal.insert("error",message.left(600));journal.insert("notes",notes);writeSmallJson(r.journal,journal);}
  out.state=State::Failed;out.message=message;out.dataRoot=moveData?r.oldDataRoot:r.newDataRoot;out.profileDir=profileSource;return out;
 };
 if(moveData){
  data=reusable.contains(clean(dataStaging))?reusable.value(clean(dataStaging)):copyVerifiedTree(r.oldDataRoot,dataStaging);
  if(!data.ok())return fail(data.error,{dataStaging});
 }
 if(moveChain){
  chain=reusable.contains(clean(chainStaging))?reusable.value(clean(chainStaging)):copyVerifiedTree(oldChain,chainStaging,chainExcluded);
  if(!chain.ok())return fail(chain.error,{dataStaging,chainStaging});
  if(!oldWallets.isEmpty()){
   wallets=reusable.contains(clean(walletStaging))?reusable.value(clean(walletStaging)):copyVerifiedTree(oldWallets,walletStaging);
   if(!wallets.ok())return fail(wallets.error,{dataStaging,chainStaging,walletStaging});
  }
 }
 if(moveData)journal.insert("data_settings_rewritten",rewriteMovedDataReferences(dataStaging,r.oldDataRoot,r.newDataRoot));
 // ---- Switch: staging folders take their final names.
 journal.insert("switch_phase","renaming");
 if(!writeSmallJson(r.journal,journal)){out.state=State::Failed;out.message="Cannot record folder switch";return out;}
 if(moveData){
  QDir().mkpath(QFileInfo(r.newDataRoot).absolutePath());
  const bool occupied=!migrationFolderEmpty(r.newDataRoot);
  const auto aside=setMigrationTargetAside(r.newDataRoot,stamp);
  if(occupied&&aside.isEmpty())return fail("The Horizon data folder is in use and cannot be set aside",{dataStaging,chainStaging,walletStaging});
  if(!aside.isEmpty())journal.insert("data_set_aside",aside);
  if(!QDir().rename(dataStaging,r.newDataRoot))return fail("The copied data could not take its place",{dataStaging,chainStaging,walletStaging});
  journal.insert("data",data.json());
 }
 if(moveChain){
  QDir().mkpath(QFileInfo(r.chainTarget).absolutePath());QDir().mkpath(QFileInfo(r.walletTarget).absolutePath());
  const bool occupied=!migrationFolderEmpty(r.chainTarget);
  const auto aside=setMigrationTargetAside(r.chainTarget,stamp);
  if(occupied&&aside.isEmpty())return fail("The Horizon chain folder is in use and cannot be set aside",{chainStaging,walletStaging});
  if(!aside.isEmpty())journal.insert("chain_set_aside",aside);
  if(!QDir().rename(chainStaging,r.chainTarget))return fail("The copied chain could not take its place",{chainStaging,walletStaging});
  if(!oldWallets.isEmpty()){
   if(!migrationFolderEmpty(r.walletTarget)||(QFileInfo::exists(r.walletTarget)&&!QDir().rmdir(r.walletTarget))||!QDir().rename(walletStaging,r.walletTarget))
    return fail("The copied wallets could not take their place; the old wallets are untouched",{walletStaging});
   journal.insert("wallets",wallets.json());
  }else QDir().mkpath(r.walletTarget);
  journal.insert("chain",chain.json());
 }
 // ---- New node profile: a copy of the old one pointing at the new folders.
 // The old profile is not changed, so Beta 69 keeps its own settings.
 if(moveProfile||moveChain){
  auto next=*profile;
  if(moveChain){
   const auto oldDirectory=clean(next.value("data_directory").toString());
   next.insert("data_directory",QDir::cleanPath(r.chainTarget));
   if(same(next.value("approved_data_directory").toString(),oldDirectory))next.insert("approved_data_directory",QDir::cleanPath(r.chainTarget));
   next.insert("wallet_directory",QDir::cleanPath(r.walletTarget));
  }
  journal.insert("profile",QJsonObject{{"from",clean(profileSource)},{"to",clean(r.newProfileDir)}});
  journal.insert("notes",notes);journal.insert("switch_phase","profile");
  journal.insert("paths",paths);journal.insert("expected_profile",profileDigest(next));
  if(QJsonDocument(journal).toJson(QJsonDocument::Indented).size()>262144||!writeSmallJson(r.journal,journal)){
   out.state=State::Failed;out.message="Cannot record the pending profile";return out;
  }
  if(!writeSmallJson(r.newProfileDir+"/wallet-core.json",next))return fail("The new node settings could not be written",{});
  // A receipt of the old node process belongs to the old folders.
  if(same(profileSource,r.newProfileDir)&&QFileInfo::exists(r.newProfileDir+"/wallet-owned.json"))
   QDir().rename(r.newProfileDir+"/wallet-owned.json",r.newProfileDir+"/wallet-owned.before-migration-"+stamp+".json");
  out.profileDir=r.newProfileDir;
 }
 journal.remove("switch_phase");journal.remove("expected_profile");journal.remove("paths");
 journal.insert("notes",notes);journal.insert("state","switched");
 journal.insert("switched_utc",QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs));
 if(!writeSmallJson(r.journal,journal)){out.state=State::Failed;out.message="The migration record could not be written";return out;}
 out.state=State::Switched;out.journal=journal;out.dataRoot=r.newDataRoot;
 out.message=notes.isEmpty()?QString{}:notes.first().toString();
 return out;
}

}
