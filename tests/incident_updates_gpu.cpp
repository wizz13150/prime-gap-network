// Test-only adapter. Tagged regions are filled from the worktree at compile time.
#include "app/horizon_mining_card.h"
#include "app/horizon_update_selector.h"
#include <QSemaphore>
#include <QTimer>
#include <QCoreApplication>
#include <QTemporaryDir>
#include <QJsonObject>
#include <QJsonArray>
#include <QJsonDocument>
#include <QDir>
#include <QSaveFile>
#include <QProcess>
#include <QRegularExpression>
#include <QSignalBlocker>
#include <QDateTime>
#include <QVariant>
#include <algorithm>
#include <memory>
#include <optional>
#include <functional>
#include <iostream>
// Recovery on a card has its own tests: here it holds none.
namespace pgn::app{struct CorpusMiningPriority{template<class Canvas> CorpusMiningPriority(Canvas*,const QString&,bool){}bool released()const{return true;}};}

class QWidget : public QObject{};
namespace pgn::app {
//@profile
// These cases exercise the single-worker path before card-worker activation.
struct HorizonCardWorkers{
 bool running(const QString&)const{return false;}
 bool contains(const QString&)const{return false;}
 bool full()const{return false;}
 static QString fullMessage(){throw std::runtime_error("unexpected card worker limit");}
 QString rememberedAttached()const{throw std::runtime_error("unexpected remembered card worker");}
 void rememberAttached(const QString&){throw std::runtime_error("unexpected attached card worker");}
 QString start(const QString&,int){throw std::runtime_error("unexpected card worker start");}
 void stop(const QString&){throw std::runtime_error("unexpected card worker stop");}
};
}
namespace pgn::diagnostics {
void recordEvent(QString,QJsonObject){}
}
namespace pgn::ui {
//@controls
void resolveDeviceControl(QObject *canvas,QString,QString,bool ok,QString reason){
 canvas->setProperty("ok",ok);
 canvas->setProperty("reason",reason);
}
bool obeyingRemoteOrder(QObject*){return false;} // every click here is made on this computer
void presentMiningStartup(QObject *canvas,int,QString kind,QString){
 canvas->setProperty("startup",kind);
}
}

qint64 nowMs=0;
struct Timer{
 qint64 from=-1; int delay=0;
 bool isValid()const{return from>=0;}
 void start(int value=0){from=nowMs;delay=value;}
 qint64 elapsed()const{return nowMs-from;}
 void invalidate(){from=-1;}
 void stop(){invalidate();}
 bool isActive()const{return isValid();}
};
struct Box: QObject{
 QString value;
 void setText(QString s){value=s;}
 QString text()const{return value;}
 void setChecked(bool){}
 void setEnabled(bool){}
};
struct Process{
 bool available=true, live=false;
 QProcessEnvironment env;
 QStringList launches, architectures;
 int stops=0;
 QProcess::ProcessState state()const{return live?QProcess::Running:QProcess::NotRunning;}
 QString program()const{return available?"worker":"";}
 void setProcessEnvironment(QProcessEnvironment e){env=e;}
 void start(){
    if(live)throw std::runtime_error("double launch");
    QString id=env.value("PGN_HORIZON_LIGHT_LOCAL_GPU");
    if(id.isEmpty()) id=pgn::app::lightProfileGpu(env);
    launches.push_back(id);
    architectures.push_back(env.value("PGN_HORIZON_LIGHT_LOCAL_ARCH"));
    live=true;
 }
 qint64 write(QByteArray data){if(data!="stop\n")throw std::runtime_error("unexpected IPC");++stops;return data.size();}
};
struct Worker{
 Process m_process;
 QString m_state,m_problem;
 Box toggle,summary;
 Box *m_toggle=&toggle,*m_summary=&summary;
 bool m_stopping=false,m_requested=false,m_reconnecting=false,m_preparing=false,discardLine_=false,m_draining=false,m_admissionRefused=false;
 Timer m_restart,m_watch,m_countdown,m_run;
 QDateTime m_launchUtc,m_progressUtc;
 int m_failures=0,preparingCheckMs=3000,lastingRunMs=120000,longestRestartMs=60000,firstRestartMs=2000;
 QProcessEnvironment m_nextEnvironment;
 QByteArray m_stderr;
 std::function<void()> onStopping,onFinished,onMessage,onStarted;
 std::function<void(int)> onReconnecting;
 std::function<QString(QProcessEnvironment&)> beforeLaunch;
 std::function<void(QString,QJsonObject)> onDiagnostic;
 QString exitProblem(QString,int,QProcess::ExitStatus){return "test failure";}
 QString failurePrefix(){return "failed ";}
 void exited(int code,QProcess::ExitStatus status){
   //@finished
 }
 QString startProblem(){return "test start refused";}
 void showCountdown(){}
 //@worker
};
struct Sample {QList<FrontierResourceDevice> devices;};
struct CardWorkers {
 bool running(const QString&)const{return false;}
 bool contains(const QString&)const{return false;}
 QString rememberedAttached()const{return {};}
 void rememberAttached(const QString&){}
 QString start(const QString&,int){return {};}
 void stop(const QString&){}
};
struct Mining {std::function<void()> changed; bool pending(){return false;} bool due(qint64){return false;}};
int main(int argc,char** argv){
 QCoreApplication app(argc,argv);
 std::string input;
 std::getline(std::cin,input);
 const auto conf=QJsonDocument::fromJson(QByteArray::fromStdString(input)).object();
 QTemporaryDir tmp;
 if(!tmp.isValid())return 2;
 const auto state=tmp.path(),choicePath=state+"/mining-gpu.txt";
 if(conf.contains("preferred")){
   QFile path(choicePath);
   if(!path.open(QIODevice::WriteOnly))return 3;
   path.write(conf["preferred"].toString().toLatin1());
 }
 if(conf["blocked"].toBool()&&!QDir().mkdir(choicePath))return 4;
 QString profile;
 if(conf.contains("profile")){
  profile=state+"/profile.json";
  QFile f(profile);
  if(!f.open(QIODevice::WriteOnly))return 5;
  f.write(QJsonDocument(QJsonObject{{"schema","PGN_PRIVATE_LIGHT_WORKER_PROFILE_V1"},
   {"gpu",conf["profile"]},{"architecture",86}}).toJson());
 }
 const bool resumeAfterInterruption=false;
 constexpr bool cardWorkersLive=false;
 pgn::app::HorizonCardWorkers testCardWorkers;
 auto cardWorkers=&testCardWorkers;
 QWidget window, surface;
 auto canvas=&surface;
 auto device=std::make_shared<FrontierResourceDevice>();
 auto pendingUpdateResume=std::make_shared<QJsonArray>(conf["saved"].toArray());
 auto pendingControl=std::make_shared<QString>();
 auto switchTo=std::make_shared<QString>(),switchFrom=std::make_shared<QString>();
 auto switchStarted=std::make_shared<bool>(false);
 auto switchRun=std::make_shared<Timer>(),resumeWindow=std::make_shared<Timer>();
 resumeWindow->start();
 Worker testWorker;
 auto lightWorker=&testWorker;
 testWorker.m_state=state;
 bool wait=false;
 testWorker.beforeLaunch=[&](auto&){return wait?QString("wait"):QString{};};
 testWorker.onReconnecting=[&](int delay){
  //@reconnect
 };
 Box label;
 auto status=&label;
 Mining stub;
 auto lightMining=&stub,firstRunMining=&stub;
 auto firstRunWallet=[](){return true;};
 auto recordMiningRequested=[](const char*){};
 int ticketProgressRail=0;
 //@request
 auto timeout=[&](){
   //@timeout
 };
 auto click=[&](const QString& deviceId,bool on){
   const QString id="event";
   //@click
 };
 auto poll=[&](QJsonObject value){
   std::optional<Sample> sample;
   if(value.contains("devices")){
      sample=Sample{};
      for(const auto& item:value.value("devices").toArray()){
         FrontierResourceDevice card;card.deviceId=item.toObject()["id"].toString();card.name=item.toObject()["name"].toString();
         sample->devices.push_back(card);
      }
   }
   QString error;
   //@missing
   QProcessEnvironment environment;
   if(!profile.isEmpty())environment.insert("PGN_HORIZON_LIGHT_PROFILE",profile);
   //@scan
 };
 QJsonArray history;
 bool expired=false;
 for(const auto& row:conf["events"].toArray()){
   const auto e=row.toObject();
   nowMs+=e["ms"].toInt();
   auto& p=testWorker.m_process;
   if(e.contains("wait"))wait=e["wait"].toBool();
   if(e.contains("refuse"))p.available=!e["refuse"].toBool();
   if(e.contains("card")){
     auto id=e["card"].toString();
     if(!pgn::ui::miningSourceManaged(canvas,id,false))return 6;
     click(id,e["on"].toBool());
   }
   QJsonArray checkpoints;
   if(e.contains("slow")){
     QSemaphore resume;
     QTimer::singleShot(0,[&](){
       poll(QJsonObject{{"devices",e["slow"]}});
       checkpoints.append("refresh");
       if(requestLightMining(false,"stop during verification"))checkpoints.append("stop");
       resume.release();
     });
     const bool verified=pgn::app::awaitWithoutBlockingUi([&]{
       if(!resume.tryAcquire(1,3000))return false;
       QFile file(state+"/candidate");
       const QByteArray data("PGN local fixture");
       if(!file.open(QIODevice::WriteOnly)||file.write(data)!=data.size())return false;
       file.close();
       return pgn::update::codeFileMatches(file.fileName(), QCryptographicHash::hash(data,QCryptographicHash::Sha256).toHex(),4096);
     });
     if(verified)checkpoints.append("verified");
   }
   if(e.contains("stop"))requestLightMining(false,"global stop");
   if(e.contains("exit")){
     p.live=false;
     const bool failed=e["exit"].toString()=="failed";
     testWorker.exited(failed?1:0, failed?QProcess::CrashExit:QProcess::NormalExit);
   }
   if(e.contains("ready")&&testWorker.restarting()&&testWorker.m_restart.elapsed()>=testWorker.m_restart.delay)
      testWorker.restartNow();
   if(nowMs>=120000&&!expired){timeout();expired=true;}
   if(e.contains("scan"))poll(QJsonObject{{"devices",e["scan"]}});
   if(e.contains("noProbe"))poll({});
   QFile pref(choicePath);
   QByteArray stored;
   if(pref.open(QIODevice::ReadOnly))stored=pref.readAll().trimmed();
   history.append(QJsonObject{
    {"events",checkpoints},{"attached",device->deviceId},{"to",*switchTo},{"from",*switchFrom},{"running",p.live},
    {"requested",testWorker.requested()},{"retry",testWorker.restarting()},
    {"preparing",testWorker.preparing()},{"stopping",testWorker.stopping()},{"stops",p.stops},
    {"launches",QJsonArray::fromStringList(p.launches)},{"arch",QJsonArray::fromStringList(p.architectures)},
    {"saved",*pendingUpdateResume},{"status",status->text()},{"preferred",QString::fromLatin1(stored)},
    {"intents",canvas->property("pgn_update_gpu_intents").toJsonObject()},
    {"startup",canvas->property("startup").toString()},
    {"crashed",canvas->property("pgn_switch_launch_failed").toBool()},
    {"controls",QJsonArray::fromStringList(canvas->property("pgn_controlled_source_devices").toStringList())}});
 }
 std::cout<<QJsonDocument(history).toJson(QJsonDocument::Compact).toStdString()<<std::endl;
}
