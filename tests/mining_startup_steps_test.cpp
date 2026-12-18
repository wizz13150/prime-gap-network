// Task CH (Alex, 18 Dec 2026): tab 01 shows the REAL startup steps between the mining request and the
// first GPU speed. Replays the WIZZ flight log of 18 Dec (08:04:16 request ... 08:05:03 network, then search)
// on the real ticket rail, offscreen, and saves one capture per step (ALEX never mines).
// PGN_CH_BEFORE=1 builds the same replay against the previous rail: captures only, no startup checks.
#include "ui/mining_ticket_progress.h"
#ifndef PGN_CH_BEFORE
#include "ui/mining_startup_steps.h"
#endif
#include <QApplication>
#include <QDir>
#include <QImage>
#include <QJsonArray>
#include <QThread>
#include <iostream>
#include <stdexcept>
using namespace pgn::ui;
static int checks=0;
static void check(bool value,const char* text){if(!value)throw std::runtime_error(text);++checks;}

static QJsonObject savedTicket(const QString& phase){
 // The previous run's ticket, still on screen while the new run starts (main.cpp overwrites only its phase).
 return {{"phase",phase},{"ticket_id",QString(64,'a')},{"title","Ticket 42"},{"bits",68},{"work_role","search"},
         {"positions_total","10000000000000"},{"positions","4000000000000"}};
}

int main(int argc,char** argv){
 QApplication app(argc,argv);
 QPalette theme=app.palette();theme.setColor(QPalette::Window,QColor("#03151b"));theme.setColor(QPalette::WindowText,QColor("#c8f7f0"));app.setPalette(theme);
 const QString prefix=argc>1?QString::fromLocal8Bit(argv[1]):QString("captures/startup");
 try{
#ifndef PGN_CH_BEFORE
  // 1. Pure rules: each step reads one observed fact; a later fact closes the earlier steps.
  StartupFacts facts;facts.desiredOn=true;facts.phase="Starting";facts.gateway="waiting_for_core";
  auto view=miningStartupView(facts);
  check(view.visible&&view.steps.size()==4&&view.active==0&&view.steps[0].key=="core","Core start is not the first active step");
  facts.gateway="running";view=miningStartupView(facts);
  check(view.active==1&&view.steps[0].state==StartupStepState::Done,"Running gateway did not close the Core step");
  facts.networkLinked=true;view=miningStartupView(facts);
  check(view.active==2&&view.steps[2].key=="ticket","Network link did not open the ticket step");
  facts.phase="Searching";facts.ticketLive=true;view=miningStartupView(facts);
  check(view.active==3&&view.steps[3].key=="gpu","Live ticket did not open the GPU step");
  facts.gpuMoving=true;view=miningStartupView(facts);
  check(!view.visible&&view.active<0,"GPU speed did not end the startup");
  StartupFacts skipped;skipped.desiredOn=true;skipped.phase="Searching";skipped.gateway="waiting_for_core";skipped.ticketLive=true;
  view=miningStartupView(skipped);
  check(view.active==3&&view.steps[0].state==StartupStepState::Done&&view.steps[1].state==StartupStepState::Done,
        "A later fact left an earlier step open");
  StartupFacts light;light.desiredOn=true;light.phase="Starting";view=miningStartupView(light);
  check(view.steps.size()==3&&view.steps[0].key=="network","A computer without its own gateway waits for a Core");
  for(const auto* own:{"Needs attention","Paused","Stopping","Disconnected","Report ready"}){
   auto blocked=facts;blocked.gpuMoving=false;blocked.phase=own;
   check(!miningStartupView(blocked).visible,"The startup strip hid a real problem or control state");
  }
  facts={};facts.phase="Starting";facts.gateway="waiting_for_core";
  check(!miningStartupView(facts).visible,"Startup shown without a mining request");
  // Episode: opens with the request, ends for good at the first GPU speed, reopens after OFF then ON.
  StartupEpisode episode;StartupFacts f;f.desiredOn=true;f.phase="Starting";f.gateway="waiting_for_core";
  check(episode.observe(f,0).visible,"Request did not open the startup");
  check(episode.stepElapsedMs(12000)==12000,"Step time is not measured from its real start");
  f.gateway="running";episode.observe(f,13000);
  check(episode.stepElapsedMs(14000)==1000,"A new step kept the previous step's time");
  f.phase="Searching";f.ticketLive=true;f.gpuMoving=true;check(!episode.observe(f,20000).visible,"GPU speed did not end the episode");
  f.gpuMoving=false;check(!episode.observe(f,30000).visible,"A later zero speed reopened the startup");
  f.desiredOn=false;episode.observe(f,31000);f.desiredOn=true;f.ticketLive=false;f.phase="Starting";
  check(episode.observe(f,32000).visible,"A new request did not open a new startup");
#endif

  // 2. The real rail, replaying the WIZZ flight log.
  QWidget host;host.resize(1366,400);
  auto* canvas=new QWidget(&host);canvas->resize(1366,260);
  auto* rail=new MiningTicketProgress(&host);rail->resize(1366,120);rail->move(0,260);
  rail->bindSourceCanvas(canvas);
  host.show();app.processEvents();
  QDir().mkpath(QFileInfo(prefix).absolutePath());
  const auto shot=[&](const QString& name){
   app.processEvents();QImage image(rail->size(),QImage::Format_ARGB32_Premultiplied);
   image.fill(QColor("#03151b"));rail->render(&image);check(image.save(prefix+"-"+name+".png"),"Widget capture failed");
   return image;
  };
  const auto state=[&]{return rail->property("pgn_mining_startup").toJsonObject();};
  const auto step=[&]{return canvas->property("pgn_mining_startup_step").toString();};
  // 08:04:16 mining_request ; 08:04:19 work Starting, own_gateway waiting_for_core.
  canvas->setProperty("pgn_local_runtime_stage","ready");
  canvas->setProperty("pgn_network_desired_on",true);
  host.setProperty("pgn_gold_gateway_state","waiting_for_core");
  rail->present(savedTicket("Starting"));
  const auto coreA=shot("1-core");
#ifndef PGN_CH_BEFORE
  check(state().value("visible").toBool()&&state().value("active")=="core","Core start not shown on the rail");
  check(rail->property("pgn_ticket_display_phase").toString().startsWith("Starting the Core and its gateway · "),"Text under the bar does not name the step");
  check(step()=="CORE · GATEWAY","The canvas was not told the running step");
  check(!rail->property("pgn_ticket_hero").toJsonObject().contains("percent"),"The saved ticket's percentage posed as startup progress");
  QThread::msleep(450);
  const auto coreB=shot("1-core-b");
  check(coreA!=coreB,"The running step does not move");
#endif
  // 08:04:28 own_gateway running.
  host.setProperty("pgn_gold_gateway_state","running");
  rail->update();shot("2-reseau");
#ifndef PGN_CH_BEFORE
  check(state().value("active")=="network","Running gateway did not move the rail to the network step");
  check(state().value("steps").toArray().at(0).toObject().value("state")=="done","Core step not ticked");
#endif
  // 08:05:03 stage network.
  canvas->setProperty("pgn_worker_process_state",QJsonObject{{"role","network"},{"running",true},{"phase","Starting"}});
  rail->update();shot("3-ticket");
#ifndef PGN_CH_BEFORE
  check(state().value("active")=="ticket","Network stage did not open the ticket step");
#endif
  // First ticket frame, GPU still at 0.
  auto searching=savedTicket("Searching");searching["positions"]="0";searching["speed_rate"]=0;
  rail->present(searching);shot("4-gpu");
#ifndef PGN_CH_BEFORE
  check(state().value("active")=="gpu","Live ticket did not open the GPU step");
#endif
  // GPU speed: the ordinary rail comes back, unchanged.
  searching["speed_rate"]=2.5e9;searching["eta_rate"]=2.5e9;searching["positions"]="25000000000";
  rail->present(searching);shot("5-recherche");
#ifndef PGN_CH_BEFORE
  check(!state().value("visible").toBool()&&step().isEmpty(),"Startup kept after the GPU speed");
  check(!rail->property("pgn_ticket_display_phase").toString().startsWith("GPU"),"Ordinary search caption replaced");
  // A problem during the startup keeps its own words.
  canvas->setProperty("pgn_network_desired_on",false);rail->update();shot("6-arret");
  canvas->setProperty("pgn_network_desired_on",true);auto attention=savedTicket("Needs attention");
  attention["message"]="Core RPC could not answer";rail->present(attention);shot("7-probleme");
  check(!state().value("visible").toBool()&&step().isEmpty(),"Startup strip hid a problem");
#endif
  std::cout<<"mining startup steps: "<<checks<<" checks passed\n";
  return 0;
 }catch(const std::exception& error){std::cerr<<"FAIL: "<<error.what()<<" after "<<checks<<" checks\n";return 1;}
}
