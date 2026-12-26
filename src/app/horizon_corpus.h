#pragma once

#include "app/horizon_first_run.h"
#include "app/horizon_recovery_state.h"
#include "ui/number_lens_view.h"
#include "ui/recovery_view.h"
#include "wallet/core_runtime.h"

#include <QCryptographicHash>
#include <QEvent>
#include <QElapsedTimer>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QJsonDocument>
#include <QMessageBox>
#include <QPointer>
#include <QProcess>
#include <QPushButton>
#include <QSaveFile>
#include <QStackedWidget>
#include <QStorageInfo>
#include <QThread>
#include <QTimer>
#include <QUuid>
#include <QVariant>
#include <QtConcurrent/QtConcurrentRun>

#include <algorithm>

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

inline bool enqueueRecoveryCommand(const QString& stateFile,const QString& action,QJsonObject scope={},const QString& device={}){
 if(stateFile.isEmpty())return false;
 const QFileInfo path(stateFile);
 const auto directory=path.dir().filePath(path.completeBaseName()+".commands");
 if(!QDir().mkpath(directory))return false;
 static qint64 lastCommandTime{};
 lastCommandTime=std::max(lastCommandTime+1,QDateTime::currentMSecsSinceEpoch());
 const auto id=QString::number(lastCommandTime)+"-"+QUuid::createUuid().toString(QUuid::WithoutBraces);
 QJsonObject command{{"id",id},{"action",action}};
 if(!scope.isEmpty())command.insert("scope",scope);
 if(!device.isEmpty())command.insert("device",device);
 QSaveFile output(QDir(directory).filePath(id+".json"));
 const auto bytes=QJsonDocument(command).toJson(QJsonDocument::Compact);
 return output.open(QIODevice::WriteOnly)&&output.write(bytes)==bytes.size()&&output.commit();
}

inline bool writeRecoveryDevices(const QString& stateFile,const QJsonArray& inventory,
                                 const QJsonObject& intents,const QString& reserved){
 if(stateFile.isEmpty())return true;
 const auto directory=QFileInfo(stateFile).dir();
 if(!QDir().mkpath(directory.absolutePath()))return false;
 QJsonArray devices;
 for(const auto& item:inventory){
  const auto adapter=item.toObject();
  const auto id=adapter.value("id").toString();
  const auto arch=adapter.value("implementation_architecture").toInt();
  if(id.isEmpty()||(arch!=86&&arch!=89&&arch!=120))continue;
  bool idle=id.compare(reserved,Qt::CaseInsensitive)!=0;
  for(auto entry=intents.begin();idle&&entry!=intents.end();++entry){
   if(entry.key().compare(id,Qt::CaseInsensitive)!=0)continue;
   const auto state=entry.value().toObject();
   idle=!state.value("wanted").toBool()&&!state.value("running").toBool();
  }
  devices.append(QJsonObject{{"id",id},{"name",adapter.value("name")},{"architecture",arch},{"idle",idle}});
 }
 QSaveFile out(directory.filePath("state-devices.json"));
 const auto data=QJsonDocument(QJsonObject{{"expires",QDateTime::currentMSecsSinceEpoch()/1000.0+2.5},
                                           {"devices",devices}}).toJson(QJsonDocument::Compact);
 return out.open(QIODevice::WriteOnly)&&out.write(data)==data.size()&&out.commit();
}

inline bool publishRecoveryDevices(QObject* owner,QWidget* canvas){
 const auto path=owner->property("pgn_recovery_state_file").toString();
 return writeRecoveryDevices(path,canvas->property("pgn_recovery_gpu_inventory").toJsonArray(),
                             canvas->property("pgn_update_gpu_intents").toJsonObject(),
                             canvas->property("pgn_recovery_launch_gpu").toString());
}

class CorpusMiningPriority {
public:
 CorpusMiningPriority(QWidget* canvas,const QString& device,bool mining):m_canvas(canvas),m_active(mining&&!device.isEmpty()){
  if(!m_active)return;
  auto* owner=canvas->window();
  const auto state=owner->property("pgn_recovery_state_file").toString();
  if(state.isEmpty()){m_active=false;return;}
  canvas->setProperty("pgn_recovery_launch_gpu",device);
  const auto marker=QFileInfo(state).dir().filePath("state-compute.json");
  auto* worker=owner->findChild<QProcess*>("pgn-local-corpus-worker");
  const auto active=[&]{
   QFile file(marker);
   if(!file.open(QIODevice::ReadOnly))return false;
   const auto claim=QJsonDocument::fromJson(file.read(4096)).object();
   return worker&&worker->state()!=QProcess::NotRunning
       &&claim.value("pid").toInteger()==worker->processId()
       &&claim.value("device").toString().compare(device,Qt::CaseInsensitive)==0;
  };
  const bool revoked=publishRecoveryDevices(owner,canvas);
  QElapsedTimer clock;
  clock.start();
  if(revoked){
   while(active()&&clock.elapsed()<250)QThread::msleep(5);
   if(!active())return;
  }
  // The host's Job releases its compute child on termination. A paused Recovery
  // job is recovered from SQLite when the host returns.
  if(worker&&worker->state()!=QProcess::NotRunning){
   worker->kill();
   m_released=worker->waitForFinished(500)||worker->state()==QProcess::NotRunning;
  }
 }
 ~CorpusMiningPriority(){
  if(!m_active)return;
  m_canvas->setProperty("pgn_recovery_launch_gpu",QVariant{});
  publishRecoveryDevices(m_canvas->window(),m_canvas);
 }
 CorpusMiningPriority(const CorpusMiningPriority&)=delete;
 CorpusMiningPriority& operator=(const CorpusMiningPriority&)=delete;
 bool released() const{return m_released;}
private:
 QWidget* m_canvas;
 bool m_active;
 bool m_released{true};
};

class CorpusMiningState final : public QObject {
public:
 CorpusMiningState(QObject* parent,QObject* owner,QWidget* canvas):QObject(parent),m_owner(owner),m_canvas(canvas){
  canvas->installEventFilter(this);
 }
protected:
 bool eventFilter(QObject*,QEvent* event) override{
  if(m_canvas&&event->type()==QEvent::DynamicPropertyChange){
   const auto name=static_cast<QDynamicPropertyChangeEvent*>(event)->propertyName();
   if(name=="pgn_update_gpu_intents"||name=="pgn_recovery_gpu_inventory")
    publishRecoveryDevices(m_owner,m_canvas);
  }
  return false;
 }
private:
 QObject* m_owner;
 QPointer<QWidget> m_canvas;
};

// The free space of the disk a folder is on, or will be on.
inline std::optional<std::uint64_t> freeSpaceFor(QString folder){
 while(!folder.isEmpty()&&!QFileInfo::exists(folder)){
  const auto up=QFileInfo(folder).absolutePath();
  if(up==folder)return {};
  folder=up;
 }
 const QStorageInfo disk(folder);
 if(!disk.isValid()||!disk.isReady())return {};
 return std::uint64_t(std::max<qint64>(0,disk.bytesAvailable()));
}

// The folder of the extra corpus as its disk answers. A disk at full work, or a drive that left, can take many seconds:
// it is asked away from the window (Alex, 26 Dec 2026: Horizon stood still for up to 48 s).
class CorpusFolder final : public QObject {
public:
 CorpusFolder(QObject* parent,std::function<void()> read):QObject(parent){
  connect(&m_reading,&QFutureWatcherBase::finished,this,[this,read=std::move(read)]{
   m_asked=false;
   m_facts=m_reading.result();
   m_age.start();
   read();
  });
 }
 // Nothing until this very folder has been read once.
 struct Facts {QString folder,problem;std::optional<std::uint64_t> free;};
 std::optional<Facts> look(const QString& folder){
  const bool known=m_age.isValid()&&m_facts.folder==folder;
  if(!m_asked&&(!known||m_age.hasExpired(5000))){
   m_asked=true; // until the answer is read: a new question would drop one that has just come
   m_reading.setFuture(QtConcurrent::run([folder]{return Facts{folder,validateExtraCorpusDirectory(folder),freeSpaceFor(folder)};}));
  }
  return known?std::optional(m_facts):std::nullopt;
 }
private:
 QFutureWatcher<Facts> m_reading;
 Facts m_facts;
 QElapsedTimer m_age;
 bool m_asked{};
};

// What the other computers of this person said of their extra corpus (HorizonDevices writes the property).
inline std::vector<ui::LinkedCorpus> linkedCorpora(const QObject* owner){
 std::vector<ui::LinkedCorpus> out;
 for(const auto& value:owner->property("pgn_linked_corpora").toJsonArray()){
  const auto row=value.toObject(),corpus=row.value("corpus").toObject();
  const auto state=corpus.value("state").toString();
  if(row.value("here").toBool()||state.isEmpty())continue;
  out.push_back({row.value("name").toString(),row.value("online").toBool(),
                 state=="on"?"On":state=="starting"?"Starting":state=="no_folder"?"Folder unavailable":"",
                 recoveryUnsigned(corpus.value("lists")),recoveryUnsigned(corpus.value("audited"))});
 }
 return out;
}

// What this computer says of its own: a state and two counts, never a folder.
inline void tellCorpus(QObject* owner,const char* state,std::optional<std::uint64_t> lists={},std::optional<std::uint64_t> audited={}){
 const auto count=[](const auto& value){return value?QJsonValue(qint64(*value)):QJsonValue();};
 owner->setProperty("pgn_extra_corpus_summary",QJsonObject{{"state",state},{"lists",count(lists)},{"audited",count(audited)}});
}

inline constexpr qint64 RecoveryStateBytes=64*1024*1024; // some 90,000 tickets, as in extra_corpus_runtime.py

inline void startLocalCorpus(QObject* owner,wallet::CoreRuntime* core,QWidget* lens,QWidget* canvas,const QString& installation,
                            const QString& genesis,const QStringList& localRoots){
 if(!core)return;
 auto* worker=new QProcess(owner);
 worker->setObjectName("pgn-local-corpus-worker");
 worker->setProgram(corpusHost(installation));
 worker->setStandardOutputFile(QProcess::nullDevice());
 worker->setStandardErrorFile(QProcess::nullDevice());
 if(canvas)new CorpusMiningState(worker,owner,canvas);
 struct LocalRecovery {
  QPointer<QStackedWidget> pages; // in the Number Lens: how to turn the extra corpus on, then Recovery itself
  ui::RecoverySetupView* setup{};
  QPointer<ui::RecoveryView> view;
  QString stateFile;
  QDateTime modified;
  qint64 size{-1};
  qint64 retryAfter{};
  ui::RecoveryState snapshot;
  std::optional<std::uint64_t> lists,audited; // of the snapshot: what a linked computer is told
  RecoveryReservations reservations;
  CorpusFolder* folder{};
 };
 const auto local=std::make_shared<LocalRecovery>();
 const auto issue=[owner,local](const QString& action,QJsonObject scope=QJsonObject{},const QString& device=QString{}){
  const QSettings settings(horizonSettingsFile(),QSettings::IniFormat);
  if(servicesHeld(owner)
     ||!settings.value(first_run_key::extraCorpusWanted,false).toBool())return;
  if(enqueueRecoveryCommand(local->stateFile,action,std::move(scope),device))return;
  if(local->view){
   auto state=local->snapshot;
   state.status="Recovery action unavailable";
   local->view->present(std::move(state));
  }
 };
 const auto refresh=std::make_shared<std::function<void()>>();
 if(lens){
  const auto write=[refresh](const std::function<void(QSettings&)>& change){
   {QSettings settings(horizonSettingsFile(),QSettings::IniFormat);change(settings);settings.sync();}
   (*refresh)();
  };
  local->pages=new QStackedWidget(lens);
  local->setup=new ui::RecoverySetupView([write,pages=local->pages]{
   const auto folder=QFileDialog::getExistingDirectory(pages,"Folder of the extra corpus",QFileInfo(extraCorpusDirectory()).absolutePath());
   if(folder.isEmpty())return;
   if(const auto error=validateExtraCorpusDirectory(folder);!error.isEmpty()){QMessageBox::warning(pages,"Extra corpus",error);return;}
   write([&](QSettings& settings){setExtraCorpusDirectory(settings,folder);});
  },[write]{write([](QSettings& settings){settings.setValue(first_run_key::extraCorpusWanted,true);});});
  local->pages->addWidget(local->setup);
  ui::RecoveryView::Actions actions;
  actions.preview=[local](const auto& state,const auto& selection){
   return previewRecovery(state,selection,local->reservations);
  };
  actions.start=[issue](const ui::RecoverySelection& selection){
   issue("start",recoveryScope(selection),QString::fromStdString(selection.device));
  };
  actions.stop=[issue]{issue("stop");};
  actions.resume=[issue]{issue("resume");};
  actions.refresh=[issue]{issue("refresh");};
  actions.turnOff=[write,pages=local->pages]{
   QMessageBox question(QMessageBox::NoIcon,"Extra corpus","Turn off the extra corpus on this computer?",QMessageBox::Cancel,pages);
   question.setInformativeText("Your node stops collecting and sharing the lists. Those already saved stay on this disk.");
   auto* off=question.addButton("Turn off",QMessageBox::AcceptRole);
   question.exec();
   if(question.clickedButton()==off)write([](QSettings& settings){settings.setValue(first_run_key::extraCorpusWanted,false);});
  };
  local->view=new ui::RecoveryView(std::move(actions),local->pages);
  local->pages->addWidget(local->view);
  ui::setNumberLensCorpus(lens,local->pages);
 }
 local->folder=new CorpusFolder(worker,[again=std::weak_ptr(refresh)]{if(const auto act=again.lock())(*act)();});
 auto* clock=new QTimer(worker);
 clock->setInterval(1000);
 clock->setTimerType(Qt::CoarseTimer);
 *refresh=[owner,worker,lens=QPointer<QWidget>(lens),core=QPointer<wallet::CoreRuntime>(core),
                     canvas=QPointer<QWidget>(canvas),installation,genesis,localRoots,local]{
  QSettings settings(horizonSettingsFile(),QSettings::IniFormat);
  const bool closing=servicesHeld(owner);
  const bool wanted=settings.value(first_run_key::extraCorpusWanted,false).toBool();
  const auto linked=linkedCorpora(owner);
  if(local->setup)local->setup->presentLinked(linked);
  if(lens)ui::setNumberLensLinkedCorpora(lens,linked);
  if(closing||!wanted){
   tellCorpus(owner,"off");
   if(!local->stateFile.isEmpty())writeRecoveryDevices(local->stateFile,{},{},{});
   if(worker->state()!=QProcess::NotRunning)worker->kill();
   if(!closing&&local->pages){
    const auto folder=extraCorpusDirectory(settings);
    if(const auto facts=local->folder->look(folder))local->setup->present(QDir::toNativeSeparators(folder),facts->free,facts->problem);
    local->pages->setCurrentWidget(local->setup);
   }
   owner->setProperty("pgn_recovery_state_file",QVariant{});
   // Wanted, and only waiting for the update to be kept: nothing to turn on.
   owner->setProperty("pgn_extra_corpus",wanted?QVariant("Starting"):QVariant{});
   if(local->pages&&wanted)local->pages->setCurrentWidget(local->view);
   if(lens)ui::setNumberLensCorpusState(lens,wanted?"Starting":"Off");
   local->stateFile.clear();
   if(!closing&&core&&worker->state()==QProcess::NotRunning)core->syncLocalCorpusPreference(false);
   return;
  }
  const auto location=extraCorpusDirectory(settings),state=corpusStateFile(genesis,location);
  if(local->pages)local->pages->setCurrentWidget(local->view);
  if(state!=local->stateFile){
   if(!local->stateFile.isEmpty())writeRecoveryDevices(local->stateFile,{},{},{});
   if(worker->state()!=QProcess::NotRunning)worker->kill();
   local->stateFile=state;
   local->modified={};
   local->size=-1;
   local->snapshot={};
   local->lists.reset();
   local->audited.reset();
   local->reservations.clear();
   local->snapshot.canStart=false;
   if(local->view)local->view->present(local->snapshot);
  }
  const auto facts=local->folder->look(location);
  const bool usable=facts&&facts->problem.isEmpty();
  owner->setProperty("pgn_recovery_state_file",state);
  owner->setProperty("pgn_extra_corpus",facts&&!usable?"Folder unavailable":worker->state()==QProcess::Running?"On":"Starting");
  if(lens)ui::setNumberLensCorpusState(lens,facts&&!usable?"No folder":worker->state()==QProcess::Running?"On":"Starting");
  if(canvas)publishRecoveryDevices(owner,canvas);
  const QFileInfo snapshotFile(state);
  if(local->view&&snapshotFile.isFile()&&snapshotFile.size()<=RecoveryStateBytes
     &&(snapshotFile.lastModified()!=local->modified||snapshotFile.size()!=local->size)){
   QFile file(state);
   if(file.open(QIODevice::ReadOnly)){
    const auto json=QJsonDocument::fromJson(file.read(RecoveryStateBytes+1));
    if(json.isObject()){
     local->snapshot=readRecoveryState(json.object(),&local->reservations);
     local->view->present(local->snapshot);
     if(const auto& tickets=local->snapshot.tickets){
      local->audited=tickets->size();
      local->lists=std::ranges::count_if(*tickets,[](const auto& ticket){return ticket.local.value_or(false);});
     }
     local->modified=snapshotFile.lastModified();
     local->size=snapshotFile.size();
    }
   }
  }
  tellCorpus(owner,facts&&!usable?"no_folder":worker->state()==QProcess::Running?"on":"starting",local->lists,local->audited);
  const auto connection=core?core->localCorpusConnection():QJsonObject{};
  if(connection.value("genesis").toString()!=genesis){
   if(worker->state()!=QProcess::NotRunning)worker->kill();
   return;
  }
  if(!core->syncLocalCorpusPreference(true))return;
  if(!facts)return;
  auto arguments=corpusArguments("serve",genesis,location);
  arguments<<"--role"<<"full_node"<<"--enabled"<<"--state"<<state
           <<"--bundle"<<QDir(installation).filePath("EngineRuntime")
           <<"--port"<<QString::number(connection.value("rpc_port").toInt())
           <<"--cookie"<<connection.value("cookie_file").toString();
  if(!usable)arguments<<"--unavailable";
  else if(settings.value(extraCorpusSettingKey()).toString().isEmpty())arguments<<"--create-default";
  for(const auto& localRoot:localRoots)arguments<<"--local-root"<<localRoot;
  if(worker->state()!=QProcess::NotRunning){
   if(arguments!=worker->arguments())worker->kill();
   return;
  }
  const auto now=QDateTime::currentMSecsSinceEpoch();
  if(now<local->retryAfter)return;
  local->retryAfter=now+5000;
  worker->setArguments(arguments);
  worker->start();
 };
 QObject::connect(clock,&QTimer::timeout,worker,[refresh]{(*refresh)();});
 QTimer::singleShot(0,worker,[refresh]{(*refresh)();});
 clock->start();
}

}
