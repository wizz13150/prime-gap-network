#pragma once
#include "ui/mining_canvas.h"
#include <QPointer>
#include <QProcess>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QTimer>
#include <QWidget>
#include <QDateTime>
#include <cmath>
#include <functional>
#include <optional>

namespace pgn::app {
// RR (Robert, #dev, 12 Dec 2026: "the Mining page refreshes every ~6 s, before it was under 1 s").
// Display-only GPU readings for screen 01, once per second.
// - One long-lived `nvidia-smi --query-gpu=... -lms 1000` child (the same utility and units as
//   horizon_hardware_probe.py), started only while the Mining canvas is on screen and the window
//   is not minimized, stopped as soon as it is hidden. No process is spawned per tick.
// - It never feeds mining start, resume or device selection: those stay on the 5 s inventory
//   (readHardware in main.cpp, unchanged). It only patches the live numbers of a card the 5 s
//   inventory already presented, adds no history point and never renews the inventory's receipt
//   time, so card freshness and graph spans keep their single owner.
// - Any failure (no utility, crash, unparsable line) only stops the live numbers; the 5 s view
//   goes on as before. Restarts are spaced by 30 s, then 5 min after three failures in a row.
class LiveGpuSampler final : public QObject {
public:
 LiveGpuSampler(QWidget* canvas,std::function<void()> presented,QObject* parent)
  :QObject(parent),m_canvas(canvas),m_presented(std::move(presented)){
  m_watch.setInterval(1000);
  QObject::connect(&m_watch,&QTimer::timeout,this,[this]{tick();});
  m_watch.start();
 }
 ~LiveGpuSampler() override{stop();}

 // Parses one CSV row: uuid, utilization %, power W, temperature C, SM MHz, memory MHz.
 struct Row{QString id;std::optional<double> utilization,power,temperature,sm,memory;};
 static std::optional<Row> parse(const QByteArray& line){
  const auto fields=QString::fromUtf8(line).trimmed().split(',');
  if(fields.size()!=6)return {};
  static const QRegularExpression identity(QStringLiteral("^GPU-[0-9a-fA-F-]{36}$"));
  Row row;row.id=fields[0].trimmed();
  if(!identity.match(row.id).hasMatch())return {};
  const auto number=[](const QString& text)->std::optional<double>{
   bool ok=false;const double value=text.trimmed().toDouble(&ok);
   return ok&&std::isfinite(value)&&value>=0?std::optional<double>(value):std::nullopt;
  };
  row.utilization=number(fields[1]);row.power=number(fields[2]);row.temperature=number(fields[3]);
  row.sm=number(fields[4]);row.memory=number(fields[5]);
  return row;
 }

private:
 bool onScreen()const{
  return m_canvas&&m_canvas->isVisible()&&m_canvas->window()&&!m_canvas->window()->isMinimized();
 }
 void tick(){
  if(!onScreen()){stop();return;}
  if(m_process)return;
  if(QDateTime::currentMSecsSinceEpoch()<m_retryAfterMs)return;
  start();
 }
 void start(){
  const auto program=QStandardPaths::findExecutable(QStringLiteral("nvidia-smi"));
  if(program.isEmpty()){failed();return;}
  m_buffer.clear();
  m_process=new QProcess(this);
  m_process->setProgram(program);
  m_process->setArguments({QStringLiteral("--query-gpu=uuid,utilization.gpu,power.draw,temperature.gpu,clocks.sm,clocks.mem"),
                           QStringLiteral("--format=csv,noheader,nounits"),QStringLiteral("-lms"),QStringLiteral("1000")});
  m_process->setStandardInputFile(QProcess::nullDevice());
  m_process->setStandardErrorFile(QProcess::nullDevice());
#ifdef Q_OS_WIN
  m_process->setCreateProcessArgumentsModifier([](QProcess::CreateProcessArguments* arguments){arguments->flags|=0x08000000;});
#endif
  QObject::connect(m_process,&QProcess::readyReadStandardOutput,this,[this]{consume();});
  QObject::connect(m_process,&QProcess::errorOccurred,this,[this](QProcess::ProcessError){if(m_process&&m_process->state()==QProcess::NotRunning)ended();});
  QObject::connect(m_process,qOverload<int,QProcess::ExitStatus>(&QProcess::finished),this,[this](int,QProcess::ExitStatus){ended();});
  m_process->start();
 }
 void stop(){
  if(!m_process)return;
  auto* process=m_process;m_process=nullptr;
  QObject::disconnect(process,nullptr,this,nullptr);
  if(process->state()!=QProcess::NotRunning){process->kill();process->waitForFinished(1000);}
  process->deleteLater();
  m_buffer.clear();
 }
 void ended(){
  if(!m_process)return;
  stop();
  if(onScreen())failed();
 }
 void failed(){
  ++m_failures;
  m_retryAfterMs=QDateTime::currentMSecsSinceEpoch()+(m_failures>=3?300000:30000);
 }
 void consume(){
  if(!m_process)return;
  m_buffer.append(m_process->readAllStandardOutput());
  if(m_buffer.size()>65536){stop();failed();return;}
  bool changed=false;
  for(qsizetype end=m_buffer.indexOf('\n');end>=0;end=m_buffer.indexOf('\n')){
   const auto line=m_buffer.left(end);m_buffer.remove(0,end+1);
   const auto row=parse(line);
   if(!row)continue;
   m_failures=0;
   if(pgn::ui::presentLiveResourceValues(m_canvas,row->id,row->utilization,row->power,row->temperature,row->sm,row->memory))
    changed=true;
  }
  if(changed&&m_presented)m_presented();
 }

 QPointer<QWidget> m_canvas;
 std::function<void()> m_presented;
 QProcess* m_process{nullptr};
 QTimer m_watch;
 QByteArray m_buffer;
 qint64 m_retryAfterMs{0};
 int m_failures{0};
};
}
