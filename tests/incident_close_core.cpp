#include "ui/mining_worker_close_guard.h"
#include <QApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLockFile>
#include <QPointer>
#include <QTimer>
#include <memory>
#include <optional>
#include <cstdio>

namespace pgn::wallet {
enum class CoreRpcChannel {Inspection, General};
enum class CoreLinkState {Starting};
struct Epoch {bool matches(Epoch)const{return true;}};
struct CoreRuntime : QObject {
 bool connected_{}, live{}, launching{}, stopping_{}, suspended{}, stopWanted_{}, stopAccepted_{};
 int busyAnswers{};
 bool managedUpgradePending_{},restartAfterManagedUpgrade_{};
 int stopCalls{}, busyStops{};
 qint64 pid_{1};
 std::function<void()> onStopped;
 std::unique_ptr<QLockFile> ownershipLock_;
 QElapsedTimer clock_, managedUpgradeRetry_;
 bool connected()const{return connected_;}
 bool startPending()const{return launching;}
 qint64 processId()const{return live?1:0;}
 // As the real one: noticing the end of the process is what tells it.
 bool processAlive(){if(live&&gone)observeExit();return live;}
 int launches{};bool gone{};
 void launch(){++launches;}
 Epoch epoch(){return {};}
 void suspendRecoveryForMaintenance(){suspended=true;}
 void report(QString){}
 void setLinkState(CoreLinkState,QString){}
 void rpc(QString method,QJsonArray,std::function<void(QJsonValue,QString)> reply,bool,int,QString,CoreRpcChannel){
  if(method!="stop" || !live || !suspended || !connected_)std::abort();
  if(busyAnswers>0){--busyAnswers;++busyStops;reply({},"timeout");return;}  // every worker of the node is taken
  ++stopCalls;
  reply({},{});  // Request acknowledged. Exit is a separate observation.
 }
 void observeExit(){
  live=connected_=false;pid_=0;
  //@release
 }
 void stop();
 void stopOwned();
 void askStopAgain();
 void withdrawStop(){stopWanted_=false;}
 //@accepted
};
//@stop
}

namespace pgn::ui {
struct WalletCoreView: QWidget {
 pgn::wallet::CoreRuntime runtime;
 bool closing{};
 void setCoreClosing(bool v){closing=v;}
 bool coreClosing()const{return closing;}
 pgn::wallet::CoreRuntime* networkRuntime(){return &runtime;}
 void backUpTo(QString,std::function<void(QJsonObject)>){}
};
void abortMiningUpdateShutdown(QWidget* view,QString error){view->setProperty("error",error);}
//@view
}
struct Transition {
 bool pending(qulonglong){return false;}
 bool commit(qulonglong){return true;}
 bool needsOwnedCoreStop(){return false;}
 bool finishAfterOwnedCoreStop(){return true;}
};
struct HorizonRestart {QString program;QStringList arguments;QString workingDirectory;};

int main(int argc,char** argv){
 QApplication app(argc,argv);
 const auto mode=app.arguments().at(1);
 const bool useLocalCore=mode!="remote", goldOnlyTestnet=true, noWindow=false;
 const auto nodeStopped=std::make_shared<bool>(false);
 const bool owns=mode=="owned"||mode=="launch"||mode=="busy"||mode=="slow"||mode=="reading"||mode.startsWith("update");
 QWidget window;
 pgn::ui::WalletCoreView view;
 QWidget* inspectWallet=&view;
 QLabel* roleNotice=new QLabel(&window);
 std::optional<HorizonRestart> restart;
 const auto roleTransition=std::make_shared<Transition>();
 window.setProperty("pgn_worker_close_epoch",1);
 auto& core=view.runtime;
 const auto profile=QDir::current().filePath("managed-profile.lock");
 const auto other=QDir::current().filePath("external-profile.lock");
 QLockFile external(other), secondOwner(other), next(profile);
 if(!external.tryLock())return 10;
 core.launching=mode=="launch";
 core.live=owns;
 core.connected_=owns&&!core.launching&&mode!="reading";
 if(mode=="busy")core.busyAnswers=2;
 if(owns){
  core.ownershipLock_=std::make_unique<QLockFile>(profile);
  if(!core.ownershipLock_->tryLock())return 11;
 }
 bool early=false, closed=false, held=false;
 int callbacks=0;
 core.onStopped=[&]{++callbacks;};
 auto closeOwned=[&]{
  QCloseEvent event;
  QCoreApplication::sendEvent(&window,&event);
  if(event.isAccepted()){closed=true;early|=core.live;}
 };
 //@guard
 if(mode.startsWith("update"))window.setProperty("pgn_update_shutdown",true);
 closeOwned();
 if(!closed)closeOwned();  // A repeated close must not issue another stop.
 QCoreApplication::processEvents();
 if(core.launching){
  held=!closed&&core.stopCalls==0&&view.closing;
  core.launching=false;
  core.connected_=true;
 }
 QElapsedTimer deadline; deadline.start();
 const auto pass=[&](int ms){QElapsedTimer t;t.start();while(t.elapsed()<ms)QCoreApplication::processEvents(QEventLoop::AllEvents,20);};
 if(mode=="reading"){pass(900);held=!closed&&view.closing&&view.property("error").isNull();core.connected_=true;}  // the chain is read at last
 while(!closed&&!core.stopCalls&&deadline.elapsed()<6000)
   QCoreApplication::processEvents(QEventLoop::WaitForMoreEvents,20);
 QCoreApplication::processEvents();
 if(core.stopCalls){
  if(mode=="slow"||mode=="update")pass(4500);  // the stop is accepted, the chain is still being written
  if(mode=="update-close"){pass(2000);window.setProperty("pgn_update_shutdown",false);closeOwned();pass(500);}  // then the user closes
  early|=closed||next.tryLock();
  core.gone=true;pass(1500);  // whoever asks first notices the end; the node's own clock asks every second
  core.processAlive();pass(50);
 }
 while(!closed&&deadline.elapsed()<8000&&mode!="update")
   QCoreApplication::processEvents(QEventLoop::WaitForMoreEvents,20);
 const bool reopened=next.tryLock();
 const bool untouched=external.isLocked()&&!secondOwner.tryLock();
 QJsonObject result{{"closed",closed},{"early",early},{"stops",core.stopCalls},{"busy",core.busyStops},
                    {"reopened",reopened},{"external_preserved",untouched},
                    {"held_until_verified",held},{"callbacks",callbacks},{"launches",core.launches},
                    {"error",view.property("error").toString()+window.property("error").toString()},{"told",roleNotice->text()}};
 puts(QJsonDocument(result).toJson(QJsonDocument::Compact).constData());
}
