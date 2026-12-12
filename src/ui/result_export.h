#pragma once
#include "app/horizon_user_paths.h"
#include <QFile>
#include <QFileDialog>
#include <QJsonDocument>
#include <QJsonArray>
#include <QJsonObject>
#include <QLabel>
#include <QProcess>
#include <QPushButton>
#include <QSaveFile>
#include <QTimer>
#include <QtEndian>
#include <memory>
namespace pgn::ui {
// horizon_result_export emits a seekable ZIP, with a final manifest.json,
// no comments, and at most 512 MiB. Check the framing before QSaveFile
// replaces the previous export. This does not decompress data on the UI thread.
struct ResultExportFrame {
 static constexpr int trailer=46+13+22;
 qint64 size=0;
 QByteArray first, last;
 void append(const QByteArray& chunk){
  size+=chunk.size();
  if(first.size()<4)first+=chunk.left(4-first.size());
  if(chunk.size()>=trailer)last=chunk.right(trailer);
  else if(!chunk.isEmpty())last=(last+chunk).right(trailer);
 }
 bool complete()const{
  if(first!=QByteArrayLiteral("PK\x03\x04")||last.size()!=trailer||
     !last.startsWith("PK\x01\x02")||last.mid(46,13)!="manifest.json"||
     last.mid(59,4)!="PK\x05\x06")return false;
  const auto* p=last.constData();
  const auto word=[p](int n){return qFromLittleEndian<quint16>(p+n);};
  const auto wide=[p](int n)->qint64{return qFromLittleEndian<quint32>(p+n);};
  const auto entries=word(69);
  const auto directory=wide(75), length=wide(71);
  // One disk. The final member has no extra field, comment or data descriptor.
  return word(63)==0&&word(65)==0&&word(67)==entries&&entries>=2&&word(79)==0&&
         length>=46LL*entries+13&&directory+length+22==size&&
         word(28)==13&&word(30)==0&&word(32)==0&&word(34)==0&&
         !(word(8)&9)&&wide(20)>0&&wide(24)>0&&
         wide(42)+30+13+wide(20)==directory;
 }
};
inline void bindResultExport(QPushButton* button,QLabel* status,const QString& root){
 QObject::connect(button,&QPushButton::clicked,button,[button,status,root]{
  const auto data=pgn::app::mutableDataRoot(root);
  const auto read=[](const QString& path){QFile file(path);
   return file.size()<=65536&&file.open(QIODevice::ReadOnly)?QJsonDocument::fromJson(file.readAll()).object():QJsonObject{};};
  const auto profile=read(data+"/testnet/ui-runtime/worker-stream.json");QStringList arguments,command;auto program=profile.value("program").toString();
  for(const auto& value:profile.value("network_arguments").toArray())arguments.append(value.toString());
  const int mode=arguments.indexOf("--network"),state=arguments.indexOf("--state-root"),genesis=arguments.indexOf("--genesis");
  if(mode>=0&&state>=0&&genesis>=0&&state+1<arguments.size()&&genesis+1<arguments.size()){
   command=arguments.mid(0,mode);command.append(QStringList{"--export-results","--state-root",arguments.at(state+1),"--genesis",arguments.at(genesis+1)});
  }else{
   // Gold miners have no stream profile: their local Core names the chain.
   const auto core=data+"/testnet/ui-runtime/wallet-core.json";const auto chain=read(core).value("genesis_hash").toString();
   if(chain.isEmpty()){status->setText("No local mining profile is available for export");return;}
   program=QCoreApplication::applicationDirPath()+"/EngineRuntime/network/horizon-engine-host"
#ifdef _WIN32
    ".exe"
#endif
    ;
   command=QStringList{"--export-results","--state-root",data+"/light-worker","--genesis",chain,"--profile",core};
  }
  const auto destination=QFileDialog::getSaveFileName(button,"Export retained search results",{},"Results and CSV tables (*.zip)");if(destination.isEmpty())return;
  auto output=std::make_shared<QSaveFile>(destination);if(!output->open(QIODevice::WriteOnly)){status->setText("Cannot open the selected export destination");return;}
  auto* process=new QProcess(button);auto* timer=new QTimer(process);timer->setSingleShot(true);
  auto frame=std::make_shared<ResultExportFrame>();auto failed=std::make_shared<bool>(false);
  auto drain=[=]{const auto data=process->readAllStandardOutput();frame->append(data);
   if(frame->size>512LL*1024*1024||output->write(data)!=data.size()){*failed=true;process->kill();}};
  QObject::connect(process,&QProcess::readyReadStandardOutput,process,drain);
  QObject::connect(timer,&QTimer::timeout,process,[=]{*failed=true;process->kill();});
  QObject::connect(process,&QProcess::errorOccurred,button,[=](QProcess::ProcessError error){if(error==QProcess::FailedToStart){output->cancelWriting();button->setEnabled(true);status->setText("Result exporter could not start; source results remain unchanged");process->deleteLater();}});
  QObject::connect(process,qOverload<int,QProcess::ExitStatus>(&QProcess::finished),button,[=](int code,QProcess::ExitStatus exit){
   drain();timer->stop();button->setEnabled(true);const auto error=QString::fromUtf8(process->readAllStandardError()).right(400);
   if(!*failed&&code==0&&exit==QProcess::NormalExit&&frame->complete()&&output->commit())status->setText("Results exported · exact endpoints, gap sizes and CSV tables · "+destination);
   else{output->cancelWriting();status->setText("Export was not saved; source results remain unchanged. "+error);}process->deleteLater();
  });
  button->setEnabled(false);status->setText("Exporting retained search results · active work and private audit partitions are excluded…");
  process->setProgram(program);process->setArguments(command);timer->start(600000);process->start();
 });
}
}
