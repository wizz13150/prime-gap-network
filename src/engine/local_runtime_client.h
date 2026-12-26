#pragma once
#include "ui/render/telemetry.h"
#include "mining/source_age.h"
#include "engine/reading_process.h"
#include <QProcess>
#include <QTimer>
#include <QJsonDocument>
#include <QJsonArray>
#include <QSet>
#include <functional>
#include <memory>
#include <new>
#include <QPointer>
#include <cmath>

namespace pgn::engine {
// QProcess can emit finished from its base destructor while killing a child.
// The owner may already have destroyed the widgets captured by consume.
class LocalRuntimeQueryProcess final : public QProcess {
public:
 using QProcess::QProcess;
 ~LocalRuntimeQueryProcess() override {
  for(auto* child:children())if(auto* timer=qobject_cast<QTimer*>(child))timer->stop();
  QObject::disconnect(this,nullptr,nullptr,nullptr);
  if(state()!=QProcess::NotRunning){kill();waitForFinished(1000);}
 }
};

// The one JSON object a command wrote before it ended well; anything else says why in `error`.
inline QJsonObject localRuntimeAnswer(const QByteArray& bytes,const QByteArray& errors,bool endedWell,QString* error){
 QJsonParseError parse;const auto document=QJsonDocument::fromJson(bytes,&parse);
 if(bytes.size()<=262144&&endedWell&&parse.error==QJsonParseError::NoError&&document.isObject())return document.object();
 const auto lastLine=QString::fromUtf8(errors.right(2048)).trimmed().section('\n',-1).trimmed().left(600);
 *error=lastLine.isEmpty()?QString("Installed local runtime returned an invalid response"):QString("Mining controller: %1").arg(lastLine);
 return {};
}

// A reading of the computer, asked again and again while Horizon is open: started, waited for and stopped away from the
// window's thread. Same answers and same errors as localRuntimeQuery. Never for a command that prepares or changes anything.
inline void localRuntimeReading(QObject* owner,const QString& program,const QStringList& arguments,
                                std::function<void(QJsonObject,QString)> consume,int timeoutMs=20000){
 readProgram(owner,program,arguments,timeoutMs,262144,[consume=std::move(consume)](const ReadingAnswer& read){
  QString error;QJsonObject value;
  switch(read.end){
   case ReadingAnswer::End::NotStarted:error="Installed local runtime could not start";break;
   case ReadingAnswer::End::TimedOut:error="Local runtime discovery/preparation timed out";break;
   case ReadingAnswer::End::TooLong:error="Local runtime response exceeds 256 KiB";break;
   case ReadingAnswer::End::Answered:value=localRuntimeAnswer(read.output,read.errors,read.normalExit&&!read.code,&error);break;
  }
  consume(value,error);
 });
}

// Finite discovery/preparation only. No work is opened by these commands.
inline void localRuntimeQuery(QObject* owner,const QString& program,const QStringList& arguments,
                             const QJsonObject& input,std::function<void(QJsonObject,QString)> consume){
 // consume is always called: who asked holds a flag until then, and no memory left would keep it up for ever.
 QPointer<LocalRuntimeQueryProcess> begun;std::shared_ptr<bool> done;
 try{
 auto* process=new LocalRuntimeQueryProcess(owner);begun=process;auto* deadline=new QTimer(process);deadline->setSingleShot(true);
 auto bytes=std::make_shared<QByteArray>();done=std::make_shared<bool>(false);
 auto errors=std::make_shared<QByteArray>();
 const auto finish=[process,deadline,done,consume](QJsonObject value,const QString& error){
  if(*done)return;*done=true;deadline->stop();
  if(process->state()!=QProcess::NotRunning)process->kill();
  // The callback may synchronously delete owner, including its children.
  // Keep this signal emitter alive until Qt has returned from delivery.
  process->setParent(nullptr);process->deleteLater();consume(value,error);
 };
 QObject::connect(process,&QProcess::readyReadStandardOutput,process,[process,bytes,finish]{
  bytes->append(process->readAllStandardOutput());if(bytes->size()>262144)finish({},"Local runtime response exceeds 256 KiB");
 });
 QObject::connect(process,&QProcess::readyReadStandardError,process,[process,errors]{errors->append(process->readAllStandardError());if(errors->size()>2048)errors->remove(0,errors->size()-2048);});
 QObject::connect(process,&QProcess::errorOccurred,process,[finish](QProcess::ProcessError error){if(error==QProcess::FailedToStart)finish({},"Installed local runtime could not start");});
 QObject::connect(deadline,&QTimer::timeout,process,[finish]{finish({},"Local runtime discovery/preparation timed out");});
 QObject::connect(process,&QProcess::started,process,[process,input]{
  if(!input.isEmpty())process->write(QJsonDocument(input).toJson(QJsonDocument::Compact)+'\n');
  process->closeWriteChannel();
 });
 QObject::connect(process,qOverload<int,QProcess::ExitStatus>(&QProcess::finished),process,[process,bytes,errors,finish,done](int code,QProcess::ExitStatus status){
  if(*done)return;bytes->append(process->readAllStandardOutput());errors->append(process->readAllStandardError());
  QString error;const auto value=localRuntimeAnswer(*bytes,*errors,!code&&status==QProcess::NormalExit,&error);
  finish(value,error);
 });
 process->setProgram(program);process->setArguments(arguments);deadline->start(20000);process->start();
 }catch(const std::bad_alloc&){
  if(done&&*done)throw; // already answered
  if(done)*done=true;
  delete begun.data();consume({},QStringLiteral("No memory left on this computer"));
 }
}

inline std::optional<FrontierResourceTelemetrySnapshot> localHardwareSnapshot(const QJsonObject& packet){
 if(packet.value("schema")!="PGN_LOCAL_HARDWARE_V1"||packet.value("available")!=true||!packet.value("devices").isArray())return {};
 const auto devices=packet.value("devices").toArray();if(devices.size()>32)return {};
 FrontierResourceTelemetrySnapshot result;result.valid=true;result.observedUtc=QDateTime::currentDateTimeUtc();
 result.sequence=result.observedUtc.toMSecsSinceEpoch();result.receivedMonotonicNs=pgn::mining::receiptMonotonicNs();result.stale=false;
 const auto number=[](const QJsonObject& value,const char* key)->std::optional<double>{const auto n=value.value(key);return n.isDouble()&&std::isfinite(n.toDouble())&&n.toDouble()>=0?std::optional<double>(n.toDouble()):std::nullopt;};
 QSet<QString> identities;
 for(const auto& item:devices){
  const auto value=item.toObject();const auto id=value.value("id").toString();
  if(!id.startsWith("GPU-")||id.size()!=40||identities.contains(id))return {};identities.insert(id);
  FrontierResourceDevice device;device.kind="GPU";device.deviceId=id;device.name=value.value("name").toString().left(128);
  device.utilizationPercent=number(value,"utilization_percent");device.powerWatts=number(value,"power_watts");device.powerLimitWatts=number(value,"power_limit_watts");
  device.temperatureC=number(value,"temperature_c");device.smClockMhz=number(value,"core_clock_mhz");device.memoryClockMhz=number(value,"memory_clock_mhz");
  device.memoryUsedBytes=value.value("memory_used_bytes").toString();device.memoryTotalBytes=value.value("memory_total_bytes").toString();
  // What the driver says holds the clocks down. An unread limit stays unknown: never invent NONE.
  if(const auto limit=value.value("clock_limit").toString();!limit.isEmpty()){device.throttleClass=limit.left(32);device.throttleTelemetryAuthoritative=true;}
  result.devices.append(device);
 }
 return result;
}
}
