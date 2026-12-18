#pragma once
#include <QJsonObject>
#include <QString>
#include <QVector>
#include <algorithm>
#include <cmath>

namespace pgn::ui {
// Task CH (Alex, 18 Dec 2026): between the click and the GPU at full load, 30 to 60 s pass and tab 01
// looked frozen. "Show, don't tell": each REAL step animates while it runs and is ticked when it ends.
// Every step reads a fact Horizon already observes; none is timed or guessed:
//  - Core and gateway: the own gateway leaves "waiting_for_core" for "running" (horizon_gold_gateway.h);
//  - network: the network controller runs and reports a phase (the flight log's "stage network");
//  - ticket: the worker reports a current, non-stale Searching frame;
//  - GPU: that frame carries a positive speed.
// A later fact implies the earlier ones, so a step is never left open behind a finished one.
enum class StartupStepState { Pending, Active, Done };

struct StartupStep {
 QString key,label,activeText;
 StartupStepState state{StartupStepState::Pending};
};

struct StartupFacts {
 bool desiredOn{};
 QString phase;          // the work frame's phase
 QString gateway;        // pgn_gold_gateway_state; empty when this computer runs no own gateway
 bool networkLinked{};   // controller running with a phase
 bool ticketLive{};      // current Searching frame
 bool gpuMoving{};       // that frame reports a positive speed
};

struct StartupView {
 bool visible{};
 QVector<StartupStep> steps;
 int active{-1};
 QString caption()const{return active>=0?steps[active].activeText:QString{};}
};

inline bool startupNetworkLinked(const QJsonObject& process){
 // Same rule as diagnosticMiningStartup (stage "network").
 return (process.value("role")=="network"||process.value("role")=="light")&&process.value("running").toBool()&&
        !process.value("phase").toString().isEmpty();
}

inline StartupFacts startupFacts(const QJsonObject& frame,bool desiredOn,const QString& gateway,const QJsonObject& process){
 StartupFacts facts;
 facts.desiredOn=desiredOn;facts.phase=frame.value("phase").toString();facts.gateway=gateway;
 facts.networkLinked=startupNetworkLinked(process);
 facts.ticketLive=facts.phase=="Searching"&&!frame.value("source_stale").toBool()&&!frame.value("sample_stale").toBool();
 const auto positive=[&frame](const char* key){const double v=frame.value(key).toDouble();return std::isfinite(v)&&v>0;};
 facts.gpuMoving=facts.ticketLive&&(positive("speed_rate")||positive("eta_rate"));
 return facts;
}

// The phases where the rail already says something true and specific: the startup strip never hides them.
inline bool startupPhaseOwnsRail(const QString& phase){
 for(const auto* own:{"Paused","Stopping","Needs attention","Disconnected","Restarting","Reconnecting","Synchronizing",
                      "Waiting for storage","Report ready"})
  if(phase==QLatin1String(own))return true;
 return false;
}

inline StartupView miningStartupView(const StartupFacts& facts){
 StartupView view;
 const bool gpu=facts.gpuMoving;
 const bool ticket=gpu||facts.ticketLive;
 const bool network=ticket||facts.networkLinked;
 const bool core=network||facts.gateway=="running";
 const auto add=[&view](const char* key,const char* label,const char* text,bool done){
  StartupStep step;step.key=QString::fromLatin1(key);step.label=QString::fromUtf8(label);step.activeText=QString::fromUtf8(text);
  step.state=done?StartupStepState::Done:StartupStepState::Pending;view.steps.append(step);
 };
 // A computer without its own gateway (light miner) has no local Core to wait for: the step is not shown.
 if(!facts.gateway.isEmpty())add("core","CORE · GATEWAY","Starting the Core and its gateway",core);
 add("network","NETWORK","Joining the network",network);
 add("ticket","TICKET","Waiting for the first ticket",ticket);
 add("gpu","GPU","GPU ramping up",gpu);
 for(int i=0;i<view.steps.size();++i)if(view.steps[i].state!=StartupStepState::Done){
  view.steps[i].state=StartupStepState::Active;view.active=i;break;
 }
 view.visible=facts.desiredOn&&view.active>=0&&!startupPhaseOwnsRail(facts.phase);
 return view;
}

// One startup episode: it opens when mining is requested and closes for good once the GPU moves
// (or mining is turned off), so a later pause or a slow second ticket never brings the strip back.
struct StartupEpisode {
 bool open{},seenOff{true};int lastActive{-2};qint64 stepSince{};
 StartupView observe(const StartupFacts& facts,qint64 now){
  auto view=miningStartupView(facts);
  if(!facts.desiredOn){open=false;seenOff=true;lastActive=-2;return {};}
  if(seenOff){open=true;seenOff=false;}
  if(view.active<0)open=false;
  if(!open){view.visible=false;return view;}
  if(view.active!=lastActive){lastActive=view.active;stepSince=now;}
  return view;
 }
 qint64 stepElapsedMs(qint64 now)const{return std::max<qint64>(0,now-stepSince);}
};
}
