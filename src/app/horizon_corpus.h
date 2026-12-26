#pragma once

#include "app/horizon_first_run.h"
#include "wallet/core_runtime.h"

#include <QCryptographicHash>
#include <QJsonDocument>
#include <QPointer>
#include <QProcess>
#include <QTimer>
#include <QVariant>

namespace pgn::app {

inline QString corpusHost(const QString& installation){
 return QDir(installation).filePath("EngineRuntime/network/horizon-engine-host"
#ifdef Q_OS_WIN
  ".exe"
#endif
 );
}

inline QString corpusStateFile(const QString& genesis,const QString& location){
 const auto key=QString::fromLatin1(QCryptographicHash::hash(location.toUtf8(),QCryptographicHash::Sha256).toHex());
 return QDir(horizonStateRoot()).filePath("recovery/"+genesis.toLower()+"/"+key+"/state.json");
}

inline QStringList corpusArguments(const QString& action,const QString& genesis,const QString& location){
 return {"--extra-corpus",action,"--genesis",genesis,"--root",location};
}

inline QString runCorpusDeletionCommand(const QString& installation,const QStringList& arguments,QByteArray& output){
 QProcess command;
 command.start(corpusHost(installation),arguments);
 if(!command.waitForStarted(2000)||!command.waitForFinished(4000)){
  if(command.state()!=QProcess::NotRunning){command.kill();command.waitForFinished(1000);}
  return QStringLiteral("The extra corpus operation did not complete.");
 }
 output=command.readAllStandardOutput();
 if(command.exitStatus()==QProcess::NormalExit&&command.exitCode()==0)return {};
 const auto reason=QString::fromUtf8(output.left(300)).trimmed();
 return reason.isEmpty()?QStringLiteral("The extra corpus operation was refused."):reason;
}

inline void startLocalCorpus(QObject* owner,wallet::CoreRuntime* core,const QString& installation,
                            const QString& genesis,const QStringList& localRoots){
 if(!core)return;
 const QSettings initialSettings(horizonSettingsFile(),QSettings::IniFormat);
 if(!initialSettings.value(first_run_key::extraCorpusWanted,false).toBool())return;
 auto* worker=new QProcess(owner);
 worker->setProgram(corpusHost(installation));
 worker->setStandardOutputFile(QProcess::nullDevice());
 worker->setStandardErrorFile(QProcess::nullDevice());
 auto* clock=new QTimer(worker);
 clock->setInterval(10000);
 clock->setTimerType(Qt::CoarseTimer);
 const auto refresh=[owner,worker,core=QPointer<wallet::CoreRuntime>(core),genesis,localRoots]{
  QSettings settings(horizonSettingsFile(),QSettings::IniFormat);
  if(owner->property("pgn_closing").toBool()||owner->property("pgn_update_shutdown").toBool()
     ||!settings.value(first_run_key::extraCorpusWanted,false).toBool()){
   if(worker->state()!=QProcess::NotRunning)worker->kill();
   owner->setProperty("pgn_recovery_state_file",QVariant{});
   return;
  }
  if(!core)return;
  const auto connection=core->localCorpusConnection();
  if(connection.value("genesis").toString()!=genesis){
   if(worker->state()!=QProcess::NotRunning)worker->kill();
   return;
  }
  const auto location=extraCorpusDirectory(settings),state=corpusStateFile(genesis,location);
  owner->setProperty("pgn_recovery_state_file",state);
  auto arguments=corpusArguments("watch",genesis,location);
  arguments<<"--role"<<"full_node"<<"--enabled"<<"--state"<<state
           <<"--port"<<QString::number(connection.value("rpc_port").toInt())
           <<"--cookie"<<connection.value("cookie_file").toString();
  if(!validateExtraCorpusDirectory(location).isEmpty())arguments<<"--unavailable";
  else if(settings.value(extraCorpusSettingKey()).toString().isEmpty())arguments<<"--create-default";
  for(const auto& localRoot:localRoots)arguments<<"--local-root"<<localRoot;
  if(worker->state()!=QProcess::NotRunning){
   if(worker->arguments()!=arguments)worker->kill();
   return;
  }
  worker->setArguments(arguments);
  worker->start();
 };
 QObject::connect(clock,&QTimer::timeout,worker,refresh);
 QTimer::singleShot(10000,worker,refresh);
 clock->start();
}

}
