#pragma once

#include "app/extra_corpus_folder.h"
#include "app/horizon_first_run.h"
#include "app/horizon_mining_card.h"
#include "app/horizon_recovery_state.h"
#include "app/recovery_loan.h"
#include "ui/mining_canvas.h"
#include "ui/number_lens_view.h"
#include "ui/recovery_view.h"
#include "wallet/core_runtime.h"

#include <QCryptographicHash>
#include <QEvent>
#include <QElapsedTimer>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QJsonArray>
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

// The complete lists the Number Lens shows when the extra corpus is off: this person's tickets, whichever of their computers
// mined them, and the tickets on screen (Alex, 31 Dec 2026). The same service keeps them, checked against the chain.
inline QString lensListsDirectory(){return QDir(horizonStateRoot()).filePath("lens-lists");}
inline QString lensListsFile(const QString& genesis){return QDir(lensListsDirectory()).filePath(genesis+"/corpus-v1.sqlite3");}
// Says which lists are wanted; empty when there is none, or no room for them.
inline QString writeLensLists(QObject* owner,QWidget* lens,const QString& genesis){
 constexpr qint64 room=3LL<<30;
 const auto owners=owner->property("pgn_own_scripts").toStringList();
 const auto tickets=lens->property("pgn_wanted_lists").toList();
 if((owners.isEmpty()&&tickets.isEmpty())||QStorageInfo(horizonStateRoot()).bytesAvailable()<room)return {};
 const auto path=QDir(horizonStateRoot()).filePath("recovery/"+genesis.toLower()+"/lens-lists/only.json");
 const auto text=QJsonDocument(QJsonObject{{"owners",QJsonArray::fromStringList(owners)},{"tickets",QJsonArray::fromVariantList(tickets)}}).toJson(QJsonDocument::Compact);
 QFile kept(path);
 if(kept.open(QIODevice::ReadOnly)&&kept.readAll()==text)return path;
 kept.close();
 QDir().mkpath(QFileInfo(path).path());
 QSaveFile next(path);
 return next.open(QIODevice::WriteOnly)&&next.write(text)==text.size()&&next.commit()?path:QString{};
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

// How long the service may trust the last word about the cards, at most ten seconds for it. A window busy for three
// seconds let it lapse, and Recovery gave up a free card (1 Jan 2027). Mining never waits for it: a card it takes is
// told at once (CorpusMiningPriority).
inline constexpr double RecoveryDevicesSeconds=8;

inline bool writeRecoveryDevices(const QString& stateFile,const QJsonArray& inventory,
                                 const QJsonObject& intents,const QString& reserved){
 if(stateFile.isEmpty())return true;
 const auto directory=QFileInfo(stateFile).dir();
 if(!QDir().mkpath(directory.absolutePath()))return false;
 QJsonArray devices;
 for(const auto& item:inventory){
  const auto adapter=item.toObject();
  const auto id=adapter.value("id").toString();
  const auto arch=miningHardwareArchitecture(adapter);
  if(!arch)continue;
  bool idle=id.compare(reserved,Qt::CaseInsensitive)!=0;
  for(auto entry=intents.begin();idle&&entry!=intents.end();++entry){
   if(entry.key().compare(id,Qt::CaseInsensitive)!=0)continue;
   const auto state=entry.value().toObject();
   idle=!state.value("wanted").toBool()&&!state.value("running").toBool();
  }
  devices.append(QJsonObject{{"id",id},{"name",adapter.value("name")},{"architecture",*arch},{"idle",idle}});
 }
 return replaceFile(directory.filePath("state-devices.json"),
                    QJsonDocument(QJsonObject{{"expires",QDateTime::currentMSecsSinceEpoch()/1000.0+RecoveryDevicesSeconds},
                                              {"devices",devices}}).toJson(QJsonDocument::Compact));
}

inline bool publishRecoveryDevices(QObject* owner,QWidget* canvas){
 const auto path=owner->property("pgn_recovery_state_file").toString();
 auto intents=canvas->property("pgn_update_gpu_intents").toJsonObject();
 // Switched off, and its miner has not ended yet: Recovery waits for the end of the program, not for the click.
 for(const auto& card:canvas->property("pgn_mining_programs").toStringList())intents.insert(card,QJsonObject{{"running",true}});
 return writeRecoveryDevices(path,canvas->property("pgn_recovery_gpu_inventory").toJsonArray(),
                             intents,
                             canvas->property("pgn_recovery_launch_gpu").toString());
}

// Whether this computer has a card that can rebuild lists, whatever Recovery has been told yet.
inline bool recoveryCards(const QWidget* canvas){
 for(const auto& card:canvas->property("pgn_recovery_gpu_inventory").toJsonArray())if(miningHardwareArchitecture(card.toObject()))return true;
 return false;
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
 CorpusMiningState(QObject* parent,QObject* owner,QWidget* canvas,std::function<bool(const QString&)> mining):QObject(parent),m_owner(owner),m_canvas(canvas),m_mining(std::move(mining)){
  canvas->installEventFilter(this);
 }
 void publish(){
  if(!m_canvas)return;
  QStringList programs;
  for(const auto& each:m_canvas->property("pgn_recovery_gpu_inventory").toJsonArray())
   if(const auto id=each.toObject().value("id").toString();m_mining&&m_mining(id))programs<<id;
  m_canvas->setProperty("pgn_mining_programs",programs);
  publishRecoveryDevices(m_owner,m_canvas);
 }
protected:
 bool eventFilter(QObject*,QEvent* event) override{
  if(m_canvas&&event->type()==QEvent::DynamicPropertyChange){
   const auto name=static_cast<QDynamicPropertyChangeEvent*>(event)->propertyName();
   if(name=="pgn_update_gpu_intents"||name=="pgn_recovery_gpu_inventory")
    publish();
  }
  return false;
 }
private:
 QObject* m_owner;
 QPointer<QWidget> m_canvas;
 std::function<bool(const QString&)> m_mining;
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

// `pgn corpus`: what the buttons of Recovery change, and nothing else; startLocalCorpus reads the settings every second.
// The folder is looked at away from the window, as there: its disk may take long to answer.
inline void corpusOrder(QObject* owner,const QJsonObject& wish,std::function<void(QJsonObject)> reply){
 const auto action=wish.value("op").toString(),wanted=wish.value("folder").toString();
 if(!QStringList{"","on","off"}.contains(action)){reply({{"done",false},{"reason","This version of Horizon does not know this command."}});return;}
 const auto now=QSettings(horizonSettingsFile(),QSettings::IniFormat).value(first_run_key::extraCorpusWanted,false).toBool();
 const auto before=extraCorpusDirectory(),folder=action=="on"&&!wanted.isEmpty()?wanted:before;
 struct Seen {QString problem;std::optional<std::uint64_t> free;bool held;}; // held: the folder in use holds something
 QtConcurrent::run([folder,before]{return Seen{validateExtraCorpusDirectory(folder),freeSpaceFor(folder),QFileInfo::exists(before)&&!QDir(before).isEmpty()};})
  .then(owner,[owner,action,wanted,now,before,folder,reply=std::move(reply)](const Seen& seen){
   if(action=="on"&&!seen.problem.isEmpty()){reply({{"done",false},{"reason",seen.problem}});return;}
   if(action=="on"||action=="off"){
    QSettings settings(horizonSettingsFile(),QSettings::IniFormat);
    if(action=="on"&&!wanted.isEmpty())
     if(const auto error=setExtraCorpusDirectory(settings,wanted);!error.isEmpty()){reply({{"done",false},{"reason",error}});return;}
    settings.setValue(first_run_key::extraCorpusWanted,action=="on");
    settings.sync();
    if(settings.status()!=QSettings::NoError){reply({{"done",false},{"reason","The setting could not be saved."}});return;}
   }
   const auto place=extraCorpusDirectory();
   auto told=owner->property("pgn_extra_corpus_summary").toJsonObject();
   const bool on=action.isEmpty()?now:action=="on";
   if(!on)told["state"]="off";
   else if(told.value("state").toString()=="off"||place!=before)told["state"]="starting"; // read within a second
   if(on&&servicesHeld(owner))told["held"]=true;
   told["done"]=true;
   told["folder"]=QDir::toNativeSeparators(place);
   if(place!=before&&seen.held)told["left"]=QDir::toNativeSeparators(before);
   if(seen.free)told["free"]=qint64(*seen.free);
   reply(told);
  });
}

// Between Recovery here and the linked computers: HorizonDevices opens both doors, under its permissions.
struct RecoveryDoors {
 using Answer=std::function<void(bool,const QString&)>;
 std::function<void(const QString& computer,const QString& card,Answer)> ask; // a card of another computer
 std::function<void(const QString& card,const QString& from,Answer)> obey;    // asked by another computer
 std::function<bool(const QString& card)> mining; // its miner still runs: the card is not free yet
 std::function<void()> record;                    // what Horizon resumes after a cut is written again
};

inline void startLocalCorpus(QObject* owner,wallet::CoreRuntime* core,QWidget* lens,QWidget* canvas,const QString& installation,
                            const QString& genesis,const QStringList& localRoots,const std::shared_ptr<RecoveryDoors>& doors={}){
 if(!core)return;
 auto* worker=new QProcess(owner);
 worker->setObjectName("pgn-local-corpus-worker");
 worker->setProgram(corpusHost(installation));
 worker->setStandardOutputFile(QProcess::nullDevice());
 worker->setStandardErrorFile(QProcess::nullDevice());
 auto* programs=canvas?new CorpusMiningState(worker,owner,canvas,[doors](const QString& id){return doors&&doors->mining&&doors->mining(id);}):nullptr;
 struct LocalRecovery {
  QPointer<QStackedWidget> pages; // in the Number Lens: how to turn the extra corpus on, then Recovery itself
  ui::RecoverySetupView* setup{};
  QPointer<ui::RecoveryView> view;
  QString stateFile;
  qint64 retryAfter{};
  ui::RecoveryState snapshot,shown; // of the service; then with the cards of the linked computers
  std::optional<std::uint64_t> lists,audited; // of the snapshot: what a linked computer is told
  RecoveryReservations reservations;
  CorpusFolder* folder{};
  RecoveryStateFile* state{};
  QString note;      // what a linked computer answered
  bool ours{};       // the order being given to a card comes from here
  QString launched;  // the free card the last Start took
  QElapsedTimer launchedAt;
  std::string launchedAfter,startedBefore; // what the service had refused and started before it
  bool launchSeen{};
  QString ending;    // the card whose Recovery was told to stop, until the service says it did
  RecoveryLoan loan; // the card that stops mining for Recovery, and mines again afterwards
 };
 const auto local=std::make_shared<LocalRecovery>();
 // The card in the hands of Recovery, told to tab 01: from the click that takes it until the last program has left it.
 const auto occupied=[known=std::weak_ptr(local),canvas=QPointer<QWidget>(canvas)]{
  const auto local=known.lock();
  if(!local||!canvas)return;
  const auto& state=local->snapshot;
  const bool working=state.phase==ui::RecoveryPhase::Running||state.phase==ui::RecoveryPhase::Resumed;
  if(!local->launched.isEmpty()){
   if(working)local->launchSeen=true;
   else if(local->launchSeen||state.refusedCommand!=local->launchedAfter||state.startedCommand!=local->startedBefore||local->launchedAt.elapsed()>=120000)local->launched.clear();
  }
  if(!working)local->ending.clear();
  ui::presentRecoveryCard(canvas,local->loan.works()?local->loan.card():working?QString::fromStdString(state.activeDevice):local->launched,
                          !local->ending.isEmpty());
 };
 // What the service says, and what only Horizon knows: whether its cards were read, and which one changes hands.
 const auto shown=[known=std::weak_ptr(local),canvas=QPointer<QWidget>(canvas),occupied]{
  const auto local=known.lock();
  if(!local)return;
  occupied();
  if(!local->view)return;
  auto state=local->snapshot;
  if(canvas)for(const auto& value:ui::commandedCards(canvas)){
   const auto card=value.toObject();
   state.devices.push_back({card.value("id").toString().toStdString(),
                            (shortCardName(card.value("name").toString())+QString::fromUtf8(" · ")+card.value("computer_name").toString()).toStdString(),
                            !card.value("mining").toBool(),{},true});
  }
  if(std::ranges::any_of(state.devices,&ui::RecoveryDevice::elsewhere))state.deviceAdmissionKnown=true;
  local->shown=state;
  state.devicesRead=!state.devices.empty()||(canvas&&canvas->property("pgn_recovery_cards_read").toBool()&&!recoveryCards(canvas));
  if(local->loan.stopping())state.stoppingCard=recoveryCardName(state,local->loan.card()).toStdString();
  state.cardNote=(local->loan.reason().isEmpty()?local->note:local->loan.reason()).toStdString();
  local->view->present(std::move(state));
 };
 local->loan.changed=shown;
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
 if(canvas){
  local->loan.mine=[known=std::weak_ptr(local),canvas=QPointer<QWidget>(canvas)](const QString& card,bool on,RecoveryLoan::Answer answer){
   const auto local=known.lock();
   if(!local||!canvas){answer(false,"Horizon is closing.");return;}
   local->ours=true;
   ui::obeyMiningOrder(canvas,card,on,QStringLiteral("Recovery"),std::move(answer));
   local->ours=false;
  };
  local->loan.held=[canvas=QPointer<QWidget>(canvas),open=std::weak_ptr(doors)](const QString& card){
   if(canvas)canvas->setProperty("pgn_recovery_loan_card",card);
   if(const auto doors=open.lock();card.isEmpty()&&doors&&doors->record)doors->record();
  };
  // Whoever starts or stops a card decides for good: Recovery never starts it again, and Off stops its rebuilding too.
  ui::bindCardOrders(canvas,[known=std::weak_ptr(local),issue,shown](const QString& card,bool on){
   const auto local=known.lock();
   if(!local||local->ours)return;
   const auto phase=local->snapshot.phase;
   const bool held=local->loan.holds()&&local->loan.card().compare(card,Qt::CaseInsensitive)==0;
   const bool rebuilding=(phase==ui::RecoveryPhase::Running||phase==ui::RecoveryPhase::Resumed)
       &&QString::fromStdString(local->snapshot.activeDevice).compare(card,Qt::CaseInsensitive)==0;
   // Asked a moment ago on a free card, and not said running yet.
   const bool asked=local->launched.compare(card,Qt::CaseInsensitive)==0&&local->launchedAt.isValid()&&local->launchedAt.elapsed()<120000;
   if(!on&&(held||rebuilding||asked)){
    issue("stop");
    local->launched.clear();
    if(rebuilding)local->ending=card;
   }
   if(held)local->loan.forget(on);
   shown();
  });
 }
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
  // Start and Resume are immediate: a card that mines stops mining, rebuilds, then mines again by itself.
  const auto take=[known=std::weak_ptr(local),canvas=QPointer<QWidget>(canvas),open=std::weak_ptr(doors),shown](const std::string& wanted,std::function<void(const QString&)> launch){
   const auto local=known.lock();
   if(!local)return;
   local->note.clear();
   local->loan.forgetReason();
   const auto card=recoveryCard(local->shown,wanted);
   if(card&&card->elsewhere){
    const auto id=QString::fromStdString(card->id),name=QString::fromStdString(card->name);
    QString computer;
    if(canvas)for(const auto& each:ui::commandedCards(canvas))if(each.toObject().value("id")==id)computer=each.toObject().value("computer").toString();
    local->note="Asking "+name+QString::fromUtf8("…");
    shown();
    const auto doors=open.lock();
    if(!doors||!doors->ask||computer.isEmpty())return;
    doors->ask(computer,id,[known,name,shown](bool done,const QString& reason){
     const auto local=known.lock();
     if(!local)return;
     local->note=done?name+" rebuilds the lists now.\nThey arrive here by themselves.":reason;
     shown();
    });
    return;
   }
   if(!card||card->idle){
    local->launched=card?QString::fromStdString(card->id):QString();
    local->launchedAt.start();
    local->launchedAfter=local->snapshot.refusedCommand;
    local->startedBefore=local->snapshot.startedCommand;
    local->launchSeen=false;
    launch(QString::fromStdString(wanted));
    shown();
    return;
   }
   const auto id=QString::fromStdString(card->id);
   const auto intents=canvas?canvas->property("pgn_update_gpu_intents").toJsonObject():QJsonObject{};
   bool mining=false;
   for(auto each=intents.begin();each!=intents.end();++each)
    if(each.key().compare(id,Qt::CaseInsensitive)==0)mining=each.value().toObject().value("wanted").toBool();
   if(!local->loan.ask(id,mining,[launch,id]{launch(id);})){
    local->note="Another card is changing. Try again in a moment.";
    shown();
   }
  };
  actions.start=[issue,take](const ui::RecoverySelection& selection){
   take(selection.device,[issue,scope=recoveryScope(selection)](const QString& card){issue("start",scope,card);});
  };
  actions.stop=[issue,known=std::weak_ptr(local)]{
   const auto local=known.lock();
   if(local&&local->loan.stopping())local->loan.cancel();
   else issue("stop");
  };
  actions.resume=[issue,take,known=std::weak_ptr(local)]{
   const auto local=known.lock();
   if(local)take(local->snapshot.activeDevice,[issue](const QString&){issue("resume");});
  };
  actions.refresh=[issue]{issue("refresh");};
  actions.turnOff=[write,pages=local->pages]{
   QMessageBox question(QMessageBox::NoIcon,"Extra corpus","Turn off the extra corpus on this computer?",QMessageBox::Cancel,pages);
   question.setInformativeText("Your node stops collecting and sharing the lists. Those already saved stay on this disk.");
   auto* off=question.addButton("Turn off",QMessageBox::AcceptRole);
   question.exec();
   if(question.clickedButton()==off)write([](QSettings& settings){settings.setValue(first_run_key::extraCorpusWanted,false);});
  };
  // Another computer of this person asked: every list missing here, on that card, like Start pressed here.
  if(doors)doors->obey=[issue,take,known=std::weak_ptr(local)](const QString& id,const QString&,RecoveryDoors::Answer answer){
   const auto local=known.lock();
   const auto card=local?recoveryCard(local->snapshot,id.toStdString()):nullptr;
   const auto phase=local?local->snapshot.phase:ui::RecoveryPhase::Idle;
   if(!local||local->stateFile.isEmpty())answer(false,"The extra corpus is off on that computer. Turn it on there first.");
   else if(phase==ui::RecoveryPhase::Running||phase==ui::RecoveryPhase::Resumed||local->loan.holds())answer(true,"Already rebuilding.");
   else if(!card||!local->snapshot.canStart)answer(false,"Recovery is still reading its lists on that computer. Try again in a minute.");
   else if(const auto plan=previewRecovery(local->snapshot,{},local->reservations);!plan.tickets||plan.tickets->empty())
    answer(false,"That computer has no list to rebuild.");
   else {
    take(id.toStdString(),[issue](const QString& device){issue("start",recoveryScope({}),device);});
    const auto refused=local->loan.reason();
    answer(refused.isEmpty(),refused.isEmpty()?QString("Rebuilding."):refused);
   }
  };
  local->view=new ui::RecoveryView(std::move(actions),local->pages);
  local->pages->addWidget(local->view);
  ui::setNumberLensCorpus(lens,local->pages);
 }
 local->folder=new CorpusFolder(worker,[again=std::weak_ptr(refresh)]{if(const auto act=again.lock())(*act)();});
 local->state=new RecoveryStateFile(worker,[known=std::weak_ptr(local),shown](RecoveryStateFile::Contents& contents){
  const auto local=known.lock();
  if(!local||!local->view||contents.path!=local->stateFile)return;
  local->snapshot=std::move(contents.state);
  local->reservations=std::move(contents.reservations);
  local->lists=contents.lists;
  local->audited=contents.audited;
  shown();
 });
 auto* clock=new QTimer(worker);
 clock->setInterval(1000);
 clock->setTimerType(Qt::CoarseTimer);
 // One service, whatever it keeps: the whole project, or the lists the Number Lens shows.
 const auto serve=[worker,core=QPointer<wallet::CoreRuntime>(core),installation,genesis,localRoots,local](
                     const QString& state,const QString& location,const QStringList& more){
  const auto connection=core?core->localCorpusConnection():QJsonObject{};
  if(connection.value("genesis").toString()!=genesis){
   if(worker->state()!=QProcess::NotRunning)worker->kill();
   return;
  }
  if(!core->syncLocalCorpusPreference(true))return;
  auto arguments=corpusArguments("serve",genesis,location);
  arguments<<"--role"<<"full_node"<<"--enabled"<<"--state"<<state
           <<"--bundle"<<QDir(installation).filePath("EngineRuntime")
           <<"--port"<<QString::number(connection.value("rpc_port").toInt())
           <<"--cookie"<<connection.value("cookie_file").toString()<<more;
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
 *refresh=[owner,worker,serve,lens=QPointer<QWidget>(lens),core=QPointer<wallet::CoreRuntime>(core),
                     canvas=QPointer<QWidget>(canvas),programs=QPointer(programs),genesis,local,shown]{
  QSettings settings(horizonSettingsFile(),QSettings::IniFormat);
  const bool closing=servicesHeld(owner);
  const bool wanted=settings.value(first_run_key::extraCorpusWanted,false).toBool();
  const auto linked=linkedCorpora(owner);
  if(local->setup)local->setup->presentLinked(linked);
  if(lens)ui::setNumberLensLinkedCorpora(lens,linked);
  if(closing||!wanted){
   tellCorpus(owner,"off");
   if(!closing){local->loan.cancel();local->loan.look({});} // turned off meanwhile: the card mines again
   local->launched.clear();
   local->ending.clear();
   if(canvas)ui::presentRecoveryCard(canvas,{},false);
   if(!local->stateFile.isEmpty())writeRecoveryDevices(local->stateFile,{},{},{});
   // Without the extra corpus, the Number Lens still shows the tickets of this person and those they look at.
   const auto only=closing||wanted||!lens?QString{}:writeLensLists(owner,lens,genesis);
   if(only.isEmpty()&&worker->state()!=QProcess::NotRunning)worker->kill();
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
   if(!only.isEmpty())serve(QFileInfo(only).dir().filePath("state.json"),lensListsDirectory(),{"--create-default","--only",only});
   else if(!closing&&core&&worker->state()==QProcess::NotRunning)core->syncLocalCorpusPreference(false);
   return;
  }
  const auto location=extraCorpusDirectory(settings),state=corpusStateFile(genesis,location);
  if(local->pages)local->pages->setCurrentWidget(local->view);
  if(state!=local->stateFile){
   if(!local->stateFile.isEmpty())writeRecoveryDevices(local->stateFile,{},{},{});
   if(worker->state()!=QProcess::NotRunning)worker->kill();
   local->stateFile=state;
   local->state->look({});
   local->snapshot={};
   local->lists.reset();
   local->audited.reset();
   local->reservations.clear();
   local->snapshot.canStart=false;
   shown();
  }
  const auto facts=local->folder->look(location);
  const bool usable=facts&&facts->problem.isEmpty();
  owner->setProperty("pgn_recovery_state_file",state);
  owner->setProperty("pgn_extra_corpus",facts&&!usable?"Folder unavailable":worker->state()==QProcess::Running?"On":"Starting");
  if(lens)ui::setNumberLensCorpusState(lens,facts&&!usable?"No folder":worker->state()==QProcess::Running?"On":"Starting");
  if(programs)programs->publish();
  if(local->view)local->state->look(state);
  local->loan.look(local->snapshot);
  shown(); // the cards may be read while the service says nothing new
  tellCorpus(owner,facts&&!usable?"no_folder":worker->state()==QProcess::Running?"on":"starting",local->lists,local->audited);
  if(!facts)return;
  QStringList more;
  if(!usable)more<<"--unavailable";
  else if(settings.value(extraCorpusSettingKey()).toString().isEmpty())more<<"--create-default";
  serve(state,location,more);
 };
 QObject::connect(clock,&QTimer::timeout,worker,[refresh]{(*refresh)();});
 QTimer::singleShot(0,worker,[refresh]{(*refresh)();});
 clock->start();
}

}
