#pragma once
// "Reset Horizon data" (Repartir à zéro).
// The button only records the request and closes Horizon normally, which stops
// mining and the node. The next start runs resetHorizonData() before anything
// is launched, so chain, engine and cache are never removed while in use.
// The wallet folder is never touched; the extra corpus only on request.
#include "app/horizon_home.h"
#include "app/horizon_migration.h"

#include <QDateTime>
#include <QFile>
#include <QJsonObject>
#include <functional>

namespace pgn::app {

inline QString horizonResetRequestFile(const QString& genesis){
 return horizonGenesis(genesis)?horizonStateRoot()+"/reset/"+genesis.toLower()+".json":QString{};
}

inline bool requestHorizonReset(const QString& genesis,bool includeExtraCorpus,const QJsonObject& corpusConfirmation={}){
 const auto file=horizonResetRequestFile(genesis);
 if(file.isEmpty()||(includeExtraCorpus&&corpusConfirmation.isEmpty()))return false;
 const auto schema=includeExtraCorpus?QStringLiteral("pgn-horizon-reset-2"):QStringLiteral("pgn-horizon-reset-1");
 return writeSmallJson(file,QJsonObject{{"schema",schema},{"genesis",genesis.toLower()},
  {"include_extra_corpus",includeExtraCorpus},{"corpus_confirmation",corpusConfirmation},
  {"requested_utc",QDateTime::currentDateTimeUtc().toString(Qt::ISODate)}});
}

inline bool horizonResetPending(const QString& genesis){
 const auto file=horizonResetRequestFile(genesis);
 return !file.isEmpty()&&QFileInfo::exists(file);
}

struct HorizonResetRun {
 enum class State{None,Done,Deferred,Failed} state{State::None};
 QString message;
 HorizonResetResult result;
};

// Called once at startup, before the node or any engine starts. profileDir is
// the node profile folder in use: a node still running from an earlier session
// (or a half-finished launch) defers the reset to a later start.
inline HorizonResetRun runPendingHorizonReset(const QString& genesis,const QString& profileDir,const QString& extraCorpus,
    std::function<QString(const QJsonObject&)> deleteCorpus={}){
 HorizonResetRun run;
 const auto file=horizonResetRequestFile(genesis);
 if(file.isEmpty()||!QFileInfo::exists(file))return run;
 const auto request=readSmallJson(file,8192);
 const bool includeCorpus=request&&request->value("include_extra_corpus").toBool();
 const auto schema=includeCorpus?QStringLiteral("pgn-horizon-reset-2"):QStringLiteral("pgn-horizon-reset-1");
 if(!request||request->value("schema").toString()!=schema||request->value("genesis").toString()!=genesis.toLower()){
  QFile::remove(file);run.state=HorizonResetRun::State::Failed;run.message="The reset request was not valid; nothing was removed.";return run;
 }
 if(!profileDir.isEmpty()){
  if(QFileInfo::exists(profileDir+"/wallet-launch-intent.json")){run.state=HorizonResetRun::State::Deferred;run.message="A node launch was interrupted; the reset waits for the next start.";return run;}
  if(const auto owner=readSmallJson(profileDir+"/wallet-owned.json",8192)){
   if(migrationProcessAlive(owner->value("pid").toString().toLongLong())){run.state=HorizonResetRun::State::Deferred;run.message="The node from the previous session is still running; the reset waits until it stops.";return run;}
  }
 }
 const auto confirmation=request->value("corpus_confirmation").toObject();
 std::function<QString()> confirmedDelete;
 if(includeCorpus&&!confirmation.isEmpty()&&deleteCorpus)confirmedDelete=[&]{return deleteCorpus(confirmation);};
 run.result=resetHorizonData(genesis,true,includeCorpus,extraCorpus,confirmedDelete);
 // One attempt per request: a refusal (for example a wallet file found in the
 // chain folder) must not repeat at every start.
 QFile::remove(file);
 if(run.result.ok()){
  run.state=HorizonResetRun::State::Done;
  run.message=QString("Horizon data reset: %1 folder(s) removed; the wallet was kept.").arg(run.result.removed.size());
 }else{
  run.state=HorizonResetRun::State::Failed;
  run.message="Horizon data was not reset: "+run.result.error;
 }
 return run;
}

}
