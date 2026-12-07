#pragma once
#include "update/code_file_digest.h"
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSet>
#include <QString>
#include <QThread>
#include <QVersionNumber>
#include <exception>
#include <map>
#include <memory>
#include <optional>
#include <stdexcept>
#include <utility>

namespace pgn::app {
struct SelectedCohort {QString executable,error;bool preferRunning{};};
// Match the installer's expanded-cohort bound (horizon_update_client.MAX_CACHE).
inline constexpr qint64 MaxSelectedCohortBytes = 1024LL * 1024 * 1024;

// Runs work on its own thread. When called from the UI thread, keeps that
// thread's event loop running meanwhile (painting, timers, Windows messages),
// so a window stays drawn and is never marked "Not responding". User input and
// socket notifiers wait until the work is done. Returns only after the work
// has finished: callers still act on its complete result.
template<class Work>
auto awaitWithoutBlockingUi(Work work)->decltype(work()){
 const auto* application=QCoreApplication::instance();
 if(!application||QThread::currentThread()!=application->thread())return work();
 using Result=decltype(work());
 std::optional<Result> result;std::exception_ptr failure;
 std::unique_ptr<QThread> worker(QThread::create([&]{
  try{result.emplace(work());}catch(...){failure=std::current_exception();}
 }));
 QEventLoop loop;
 QObject::connect(worker.get(),&QThread::finished,&loop,&QEventLoop::quit,Qt::QueuedConnection);
 worker->start();
 if(!worker->isRunning()&&!worker->isFinished())return work(); // No thread available: stay correct.
 loop.exec(QEventLoop::ExcludeUserInputEvents|QEventLoop::ExcludeSocketNotifiers);
 worker->wait();
 if(failure)std::rethrow_exception(failure);
 return std::move(*result);
}

namespace update_selector_detail {
inline SelectedCohort verifySelectedUpdateCohort(const QString& applicationDirectory,const QString& store,
        const QString& network,const QString& genesis){
 const auto require=[](bool ok,const char* text){if(!ok)throw std::runtime_error(text);};
 const auto read=[&](const QString& path,qint64 maximum){QFile file(path);const QFileInfo info(path);require(info.isFile()&&!info.isSymLink()&&!info.isJunction()&&file.open(QIODevice::ReadOnly)&&file.size()<=maximum,"Update selection file is unavailable");return file.readAll();};
 const auto digest=[](const QByteArray& raw){return QString::fromLatin1(QCryptographicHash::hash(raw,QCryptographicHash::Sha256).toHex());};
 try{
  const auto pointer=QJsonDocument::fromJson(read(store+"/current.json",128*1024)).object();
  require(pointer.value("schema")=="PGN_ACTIVE_COHORT_V1"&&pointer.value("network")==network&&pointer.value("genesis_hash")==genesis,"Update selection belongs to another network");
  // The updater records the portable base before committing its first
  // managed cohort. A baseline is never a destination for a shortcut.
  if(pointer.value("previous").isNull()){
   static const QRegularExpression inventoryDigest("^[0-9a-f]{64}$");
   require(QFileInfo(pointer.value("cohort").toString()).isAbsolute()
           &&inventoryDigest.match(pointer.value("inventory_sha256").toString()).hasMatch()
           &&pointer.value("sequence").toInteger(-1)>=0,"Saved update baseline is invalid");
   return {};
  }
  const auto directory=QFileInfo(pointer.value("cohort").toString()).canonicalFilePath();
  require(!directory.isEmpty(),"Selected update is absent");
  if(directory==QFileInfo(applicationDirectory).canonicalFilePath())return {};
  const auto parent=QFileInfo(store+"/cohorts").canonicalFilePath();
  require(!parent.isEmpty()&&QFileInfo(directory).canonicalPath()==parent&&!QFileInfo(directory).isSymLink()&&!QFileInfo(directory).isJunction(),"Selected update is outside its installation store");
  const auto raw=read(directory+"/components.json",128*1024);
  require(digest(raw)==pointer.value("inventory_sha256").toString(),"Selected update inventory changed");
  const auto manifest=QJsonDocument::fromJson(raw).object();
  require(manifest.value("schema")=="PGN_COMPONENT_MANIFEST_V1"&&manifest.value("network")==network,"Selected update inventory is invalid");
  // Starting a newly extracted complete package is an explicit code choice.
  // An older shortcut may follow the managed selector, but the selector must
  // never replace a newer running component with an older one. UI versions
  // alone do not identify Core/GPU-only updates.
  if(QFileInfo::exists(applicationDirectory+"/components.json")){
   const auto running=QJsonDocument::fromJson(read(applicationDirectory+"/components.json",128*1024)).object();
   const auto versions=[&](const QJsonObject& inventory){
    require(inventory.value("schema")=="PGN_COMPONENT_MANIFEST_V1"&&inventory.value("network")==network,"Running update inventory is invalid");
    std::map<QString,QVersionNumber> result;
    const auto components=inventory.value("components").toArray();
    require(!components.isEmpty()&&components.size()<=4,"Component version inventory is invalid");
    for(const auto& entry:components){
     const auto component=entry.toObject();const auto id=component.value("id").toString(),text=component.value("version").toString();qsizetype suffix{};
     const auto version=QVersionNumber::fromString(text,&suffix);
     require((id=="ui"||id=="core"||id=="gpu"||id=="cpu")&&!version.isNull()&&suffix==text.size()&&result.emplace(id,version).second,"Component version is invalid or duplicated");
    }
    require(result.contains("ui"),"UI component version is absent");return result;
   };
   const auto current=versions(running),selected=versions(manifest);
   for(const auto& [id,version]:current){
    const auto target=selected.find(id);
    if(target==selected.end()||QVersionNumber::compare(version,target->second)>0)return {{},{},true};
   }
  }

#ifdef Q_OS_WIN
  const QString primaryName="PGN-Horizon.exe";
#else
  const QString primaryName="PGN-Horizon";
#endif
  bool primary=false;int count=0;qint64 total=0;QSet<QString> ids,paths;
  for(const auto& value:manifest.value("components").toArray()){
   const auto component=value.toObject();const auto id=component.value("id").toString();
   require((id=="ui"||id=="core"||id=="gpu"||id=="cpu")&&!ids.contains(id)&&++count<=4,"Duplicate or unknown selected component");ids.insert(id);
   const QString prefix=id=="core"?"Core/":id=="gpu"?"EngineRuntime/":id=="cpu"?"EngineRuntime/cpu/":"";
   const auto files=component.value("files").toArray();require(!files.isEmpty()&&files.size()<=512,"Selected component inventory exceeds its bound");
   for(const auto& value:files){
    const auto row=value.toObject();const auto entry=row.value("path").toString();const auto relative=prefix+entry;
    require(!entry.isEmpty()&&!QFileInfo(entry).isAbsolute(),"Selected component path is invalid");
    require(!relative.isEmpty()&&!QFileInfo(relative).isAbsolute()&&!relative.contains('\\')&&!relative.contains(':')&&!relative.split('/').contains("..")&&!relative.split('/').contains("."),"Selected UI path escapes its cohort");
    const auto path=directory+"/"+relative;const QFileInfo info(path);
    if(!info.exists())throw std::runtime_error(("Selected update code file missing: "+id+": "+relative+". Launch a complete verified package to repair it; retain user data.").toStdString());
    require(!paths.contains(relative.toCaseFolded()),"Overlapping selected component path");paths.insert(relative.toCaseFolded());
    require(info.canonicalFilePath().startsWith(directory+"/")&&info.isFile()&&!info.isSymLink()&&!info.isJunction()&&info.size()==row.value("bytes").toInteger(-1)&&info.size()<=128*1024*1024,"Selected component file differs");
    total+=info.size();require(total<=MaxSelectedCohortBytes,"Selected cohort exceeds its byte budget");
    // Everything selected here is about to run: always read every byte.
    static const QRegularExpression lowercaseDigest("\\A[0-9a-f]{64}\\z");
    const auto expected=row.value("sha256").toString();
    if(!lowercaseDigest.match(expected).hasMatch()||!pgn::update::codeFileMatches(path,expected,128*1024*1024,info.size()))
     throw std::runtime_error(("A file of the selected update differs from its inventory: "+id+": "+relative).toStdString());
    if(id=="ui"&&relative==primaryName)primary=true;
   }
  }
  require(primary,"Selected UI entry point is absent");
  return {directory+"/"+primaryName,{}};
 }catch(const std::exception& error){return {{},QString::fromUtf8(error.what())};}
}
}

// The selector was committed only after reference-TUF verification and native
// startup health. Re-check its binding and every selected code file when an old
// shortcut runs. This is local installation integrity, not a new
// signature/trust authority. Up to MaxSelectedCohortBytes are hashed: that work
// runs off the UI thread while the startup window stays responsive, and this
// function still returns only with the complete verdict.
inline SelectedCohort selectedUpdateCohort(const QString& applicationDirectory,const QString& store,
        const QString& network,const QString& genesis,bool healthCheck){
 if(healthCheck||!QFileInfo::exists(store+"/current.json"))return {};
 return awaitWithoutBlockingUi([=]{
  return update_selector_detail::verifySelectedUpdateCohort(applicationDirectory,store,network,genesis);
 });
}
}
