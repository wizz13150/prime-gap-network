#include "update/mining_requested_marker.h"
#include "ui/mining_worker_close_guard.h"
#include <QApplication>
#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <QWidget>
#include <iostream>
#include <stdexcept>

// Zero manipulation: mining requested when Horizon was cut off resumes at the next
// launch; a user Stop or a normal close leaves Horizon stopped at the next launch.
namespace {
const QString genesis(64,'a');
const QJsonArray gpu{QJsonObject{{"kind","gpu"},{"device","GPU-1"}}};
const QJsonArray gpuAndCpu{QJsonObject{{"kind","gpu"},{"device","GPU-1"}},
                           QJsonObject{{"kind","cpu"},{"device","CPU/HOST/0"},{"threads",8}}};
const QJsonArray cpu{QJsonObject{{"kind","cpu"},{"device","CPU/HOST/0"},{"threads",8}}};

// The launch decision of main.cpp: an update or mode-change restart first, else the marker.
QJsonArray launch(const QString& data,bool updateRestart=false){
 QJsonArray update;
 try{update=pgn::update::takeMiningUpdateResume(data,genesis,updateRestart);}catch(const std::exception&){}
 const auto interrupted=update.isEmpty()?pgn::update::interruptedMiningRequest(data,genesis):QJsonArray{};
 return pgn::update::miningChoicesAtLaunch(update,interrupted);
}

// A window whose owned miner delays the first close, as Horizon's close guards do.
struct Window {
 QWidget widget;bool minerRunning{true};bool updateShutdown{false};bool modeChange{false};
 explicit Window(const QString& data){
  new pgn::ui::MiningWorkerCloseGuard(&widget,[this]{if(!minerRunning)return true;minerRunning=false;return false;});
  new pgn::ui::MiningCloseRequestWatch(&widget,[this,data]{pgn::update::miningCloseRequested(data,updateShutdown,modeChange);});
 }
};
}

int main(int argc,char** argv){
 QApplication app(argc,argv);int checks=0;
 const auto need=[&](bool ok,const char* why){++checks;if(!ok)throw std::runtime_error(why);};
 try{
  QTemporaryDir root;need(root.isValid(),"temporary data folder");const auto data=root.path();
  const auto marker=pgn::update::miningRequestedPath(data);

  // A first launch has nothing to resume.
  need(launch(data).isEmpty(),"a fresh installation started mining");

  // Crash while mining: the next launch resumes the same choices, and again after a second crash.
  pgn::update::recordMiningRequested(data,genesis,gpuAndCpu,1000);
  need(QFile::exists(marker),"starting mining left no durable marker");
  need(launch(data)==gpuAndCpu,"mining did not resume after a crash");
  need(launch(data)==gpuAndCpu,"mining did not resume after a second interruption");

  // User Stop, then crash: stays stopped.
  pgn::update::recordMiningRequested(data,genesis,{},1001);
  need(!QFile::exists(marker),"a user Stop left the mining request marker");
  need(launch(data).isEmpty(),"mining restarted after the user pressed Stop and Horizon crashed");

  // Stopping one device keeps only the other one requested.
  pgn::update::recordMiningRequested(data,genesis,gpuAndCpu,1002);
  pgn::update::recordMiningRequested(data,genesis,cpu,1003);
  need(launch(data)==cpu,"a stopped device resumed, or a running one was lost");
  pgn::update::recordMiningRequested(data,genesis,{},1004);

  // Normal close while mining: the close stops mining and the next launch stays stopped.
  pgn::update::recordMiningRequested(data,genesis,gpu,1005);
  {
   Window window(data);window.widget.show();app.processEvents();
   need(!window.widget.close(),"the miner guard did not delay the close");
   need(!QFile::exists(marker),"a normal close kept the mining request");
   need(window.widget.close(),"the second close was refused");
  }
  need(launch(data).isEmpty(),"mining started by itself after a normal close");

  // Update close while mining: the update restart resumes; a crash after it resumes too.
  pgn::update::recordMiningRequested(data,genesis,gpu,1006);
  {
   Window window(data);window.updateShutdown=true;window.widget.show();app.processEvents();
   pgn::update::saveMiningUpdateResume(data,genesis,gpu);
   window.widget.close();window.widget.close();
   need(QFile::exists(marker),"an update close dropped the mining request");
  }
  need(launch(data,true)==gpu,"the update restart did not resume mining");
  need(launch(data)==gpu,"a crash after the update lost the mining request");

  // A mode change keeps the request as well.
  {
   Window window(data);window.modeChange=true;window.widget.show();app.processEvents();
   window.widget.close();window.widget.close();
   need(launch(data)==gpu,"a mode change dropped the mining request");
  }

  // A damaged marker or another network never starts anything and is retired.
  {
   QFile file(marker);need(file.open(QIODevice::WriteOnly|QIODevice::Truncate)&&file.write("{\"schema\":")>0,"damaged marker written");file.close();
   need(launch(data).isEmpty()&&!QFile::exists(marker),"a damaged marker started mining");
   pgn::update::recordMiningRequested(data,QString(64,'b'),gpu,1007);
   need(launch(data).isEmpty()&&!QFile::exists(marker),"another network's request resumed here");
  }

  // Crash-safe write: a failed save leaves no partial marker and is reported.
  bool refused=false;
  try{pgn::update::recordMiningRequested(data+"/missing-parent",genesis,gpu,1008);}catch(const std::runtime_error&){refused=true;}
  need(refused&&!QFile::exists(pgn::update::miningRequestedPath(data+"/missing-parent")),"a failed marker write was treated as saved");
  refused=false;
  try{pgn::update::recordMiningRequested(data,genesis,QJsonArray{QJsonObject{{"kind","fpga"},{"device","X"}}},1009);}catch(const std::runtime_error&){refused=true;}
  need(refused&&!QFile::exists(marker),"invalid mining choices were recorded");
  need(QDir(data).entryList(QDir::Files|QDir::Hidden|QDir::NoDotAndDotDot).isEmpty(),"a temporary marker file was left behind");

  std::cout<<"PASS "<<checks<<" mining request marker checks\n";return 0;
 }catch(const std::exception& error){std::cerr<<"FAIL after "<<checks<<": "<<error.what()<<'\n';return 1;}
}
