#include "ui/diagnostic_capture_view.h"
#include "diagnostics/zip_archive.h"
#include <QApplication>
#include <QProcess>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonDocument>
#include <QMessageBox>
#include <QPushButton>
#include <QTemporaryDir>
#include <QThread>
#include <QTimer>
#include <cstdio>
#include <iostream>
#include <memory>
#include <stdexcept>
#ifdef Q_OS_WIN
#include <fcntl.h>
#include <io.h>
#endif

namespace {
using namespace pgn::ui;
const auto fixture=QByteArray::fromHex("504b030414000000000000002100b203c81812000000120000000c000000666978747572652e6a736f6e7b2273796e746865746963223a747275657d504b0102140014000000000000002100b203c81812000000120000000c0000000000000000000000800100000000666978747572652e6a736f6e504b050600000000010001003a0000003c0000000000");
int fakeExporter(){
#ifdef Q_OS_WIN
 _setmode(_fileno(stdout),_O_BINARY);
#endif
 QFile input;if(!input.open(stdin,QIODevice::ReadOnly))return 2;
 const auto payload=QJsonDocument::fromJson(input.readAll()).object();
 const auto rows=payload.value("samples").toArray();
 if(payload.value("schema")!="PGN_DIAGNOSTIC_CAPTURE_V1"||rows.isEmpty()||
    payload.value("context").toObject()!=QJsonObject{{"synthetic",true}}||
    QJsonDocument(payload).toJson().contains("PRIVATE_SYNTHETIC_PATH"))return 3;
 if(qEnvironmentVariable("FIXTURE_MODE")=="refuse")return 4;
 const auto mode=qEnvironmentVariable("FIXTURE_MODE");
 if(mode=="max_json"||mode=="large_json"||mode=="large_readme"){
  const int bytes=mode=="large_readme"?2:2*1024*1024+(mode=="large_json"?1:0);
  const auto json=QByteArray("{}")+QByteArray(bytes-2,' ');
  const auto readme=QByteArray(mode=="large_readme"?1025:217,'r');
  const auto zip=pgn::diagnostics::zipArchive({{"diagnostics.json",json},{"README.txt",readme}});
  return std::fwrite(zip.constData(),1,zip.size(),stdout)==size_t(zip.size())?0:6;
 }
 if(qEnvironmentVariable("FIXTURE_MODE")=="short_zip")return std::fwrite("PKxx",1,4,stdout)==4?0:6;
 if(qEnvironmentVariable("FIXTURE_MODE")=="torn_zip")return std::fwrite(fixture.constData(),1,fixture.size()-1,stdout)==size_t(fixture.size()-1)?0:6;
 if(qEnvironmentVariable("FIXTURE_MODE")=="wrong_crc"){
  auto damaged=fixture;damaged[42]='X';
  return std::fwrite(damaged.constData(),1,damaged.size(),stdout)==size_t(damaged.size())?0:6;
 }
 if(qEnvironmentVariable("FIXTURE_MODE")=="hang")QThread::msleep(35000);
 return std::fwrite(fixture.constData(),1,fixture.size(),stdout)==size_t(fixture.size())?0:5;
}
void need(bool good,const char* why){if(!good)throw std::runtime_error(why);}
template<typename P>void until(P condition,int ms){
 QElapsedTimer clock;clock.start();
 while(!condition()&&clock.elapsed()<ms){QApplication::processEvents();QThread::msleep(4);}
 need(condition(),"wait expired");
}
QByteArray contents(const QString& path){QFile f(path);need(f.open(QIODevice::ReadOnly),"cannot read fixture");return f.readAll();}
struct Panel {
 QTemporaryDir root;
 int reads=0,callbacks=0;
 bool oversize=false;
 std::unique_ptr<QWidget> view;
 QPushButton *start,*stop,*save;
 QJsonObject received;
 QString error;
 DiagnosticReportDone late;
 Panel(){
  need(root.isValid(),"scratch failed");
  view.reset(createDiagnosticCaptureView(QCoreApplication::applicationFilePath(),[this]{
   return QJsonObject{{"id",++reads},{"data",oversize?QString(66000,'x'):QString("test")}};
  }));
  setDiagnosticContextProvider(view.get(),[]{
   return QJsonObject{{"synthetic",true},{"local_paths",QJsonObject{{"test","PRIVATE_SYNTHETIC_PATH"}}}};
  });
  start=dynamic_cast<QPushButton*>(view->findChild<QObject*>("pgn-diagnostics-start"));
  stop=dynamic_cast<QPushButton*>(view->findChild<QObject*>("pgn-diagnostics-stop"));
  save=dynamic_cast<QPushButton*>(view->findChild<QObject*>("pgn-diagnostics-save"));
  need(start&&stop&&save,"buttons unavailable");
 }
 void report(bool wait=false){
  setDiagnosticReport(view.get(),[this,wait](auto payload,auto archive,auto why,auto done){
   ++callbacks;received=payload;error=why;
   if(wait)late=done;else {done(archive);done("PK-duplicate");}
  });
 }
 int count()const{return view->property("pgn_capture_samples").toInt();}
 int bytes()const{return view->property("pgn_capture_bytes").toInt();}
 int id()const{return received.value("samples").toArray().at(0).toObject().value("id").toInt();}
 QString path()const{return root.filePath("capture.zip");}
 QString status()const{return view->property("pgn_capture_status").toString();}
 bool saved()const{return view->property("pgn_capture_saved").toBool();}
 void launch(){saveDiagnosticCapture(view.get(),path());}
 void wait(int ms=5000){until([this]{return view->property("pgn_capture_saved").isValid();},ms);}
 void sentinel(){QFile f(path());need(f.open(QIODevice::WriteOnly)&&f.write("old")==3,"cannot seed fixture");}
 bool answer(QMessageBox::StandardButton option){
  bool asked=false;
  QTimer::singleShot(0,view.get(),[&]{
   auto* box=qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
   if(!box)return;
   asked=box->defaultButton()==box->button(QMessageBox::No);
   if(option==QMessageBox::Cancel)box->reject();else box->button(option)->click();
  });
  start->click();QApplication::processEvents();return asked;
 }
};
void recording(){
 Panel p;p.start->click();p.start->click();
 need(p.reads==1&&p.count()==1,"initial sample");
 QElapsedTimer elapsed;elapsed.start();until([&]{return p.count()==2;},3500);
 const auto tick=elapsed.elapsed();p.stop->click();p.stop->click();
 const int bytes=p.bytes();elapsed.restart();until([&]{return elapsed.elapsed()>=1150;},2000);
 need(p.count()==2&&p.reads==2&&bytes>0,"recording continued after stop");
 const bool asked=p.answer(QMessageBox::No);
 std::cout<<"tick_ms="<<tick<<" asked="<<asked<<" retained="<<p.count()<<" reads="<<p.reads<<std::endl;
 need(asked&&p.count()==2&&p.reads==2&&p.bytes()==bytes&&p.save->isEnabled(),"refusal discarded recording");
 need(p.answer(QMessageBox::Cancel)&&p.count()==2&&p.bytes()==bytes,"closing dialog discarded recording");
 p.oversize=true;need(p.answer(QMessageBox::Yes)&&p.bytes()==bytes&&p.count()==2,"oversized first sample replaced recording");
 p.oversize=false;need(p.answer(QMessageBox::Yes)&&p.count()==1&&p.reads==4,"accepted restart failed");p.stop->click();
 p.report();p.launch();p.wait();need(p.id()==4&&p.saved(),"wrong replacement sample");
}
void brief(){
 Panel p;p.report();p.start->click();p.stop->click();const auto bytes=p.bytes();
 p.launch();p.launch();p.wait();
 std::cout<<"short reads="<<p.reads<<" exported="<<p.id()<<" callbacks="<<p.callbacks<<std::endl;
 need(p.reads==1&&p.id()==1&&p.callbacks==1&&p.bytes()==bytes,"one-sample recording replaced");
 need(p.saved()&&contents(p.path())==fixture,"duplicate answer changed file");
}
void instant(){
 Panel p;p.report();p.launch();p.wait();need(p.saved()&&p.id()==1,"first instant report");
 p.launch();p.wait();need(p.saved()&&p.id()==2&&p.reads==2&&p.count()==0&&p.bytes()==0,"instant became a recording");
}
void failure(){
 Panel p;p.start->click();p.stop->click();p.sentinel();
#ifdef TEST_CANCEL_PICKER
 p.save->click();need(p.view->property("test_picker_cancelled").toBool(),"picker not called");
#else
 saveDiagnosticCapture(p.view.get(),QString{});
#endif
 need(p.reads==1&&p.count()==1&&contents(p.path())=="old","cancel lost data");
 qputenv("FIXTURE_MODE","refuse");p.launch();qunsetenv("FIXTURE_MODE");p.wait();
 need(!p.saved()&&p.status().contains("refused")&&contents(p.path())=="old"&&p.count()==1,"refusal lost data");
 p.launch();p.wait();need(p.saved()&&contents(p.path())==fixture&&p.reads==1,"retry lost sample");
}
void malformed(){
 Panel p;p.start->click();p.stop->click();p.sentinel();
 for(const char* mode:{"short_zip","torn_zip","wrong_crc"}){
  qputenv("FIXTURE_MODE",mode);p.launch();qunsetenv("FIXTURE_MODE");p.wait();
  need(!p.saved()&&contents(p.path())=="old"&&p.count()==1,"invalid ZIP replaced destination");
 }
 p.report(true);
 qputenv("FIXTURE_MODE","short_zip");p.launch();qunsetenv("FIXTURE_MODE");
 until([&]{return bool(p.late);},5000);
 need(!p.error.isEmpty()&&p.id()==1,"rejected exporter bypassed full report");
 p.late("PKxx");p.wait();
 need(!p.saved()&&contents(p.path())=="old"&&p.count()==1,"invalid final report saved");
 p.late={};
 qputenv("FIXTURE_MODE","short_zip");p.launch();qunsetenv("FIXTURE_MODE");
 until([&]{return bool(p.late);},5000);
 p.late(fixture);p.wait();
 need(p.saved()&&contents(p.path())==fixture&&p.id()==1,"complete fallback failed");
 Panel instant;instant.oversize=true;instant.report();instant.launch();instant.wait();
 const auto rows=instant.received.value("samples").toArray();
 need(rows.size()==1&&rows.at(0).toObject().value("sample_too_large").toBool()&&
      instant.count()==0&&instant.saved(),"missing bounded instant status");
}
void exporterLimits(){
 Panel p;p.start->click();p.stop->click();p.sentinel();
 for(const auto mode:{"large_json","large_readme"}){
  qputenv("FIXTURE_MODE",mode);p.launch();qunsetenv("FIXTURE_MODE");p.wait();
  need(!p.saved()&&contents(p.path())=="old"&&p.count()==1,"oversized member replaced destination");
 }
 qputenv("FIXTURE_MODE","max_json");p.launch();qunsetenv("FIXTURE_MODE");p.wait();
 const auto entries=pgn::diagnostics::readZipArchive(contents(p.path()));
 need(p.saved()&&entries.size()==2&&entries.at(0).data.size()==2*1024*1024&&
      entries.at(1).data.size()==217&&p.count()==1,"valid full-size export with README refused");
}
void deadlines(){
 Panel old,fresh,stall;
 old.start->click();old.stop->click();old.report(true);old.launch();
 until([&]{return bool(old.late);},5000);
 QElapsedTimer clock;clock.start();
 old.sentinel();  // A file can appear between choosing its name and the report timing out.
 fresh.start->click();fresh.stop->click();fresh.report(true);fresh.launch();
 until([&]{return bool(fresh.late);},5000);
 stall.start->click();stall.stop->click();stall.sentinel();QElapsedTimer process;process.start();
 qputenv("FIXTURE_MODE","hang");stall.launch();qunsetenv("FIXTURE_MODE");stall.wait(27500);
 const auto elapsed=process.elapsed();
 std::cout<<"export_timeout_ms="<<elapsed<<" samples="<<stall.count()<<std::endl;
 need(elapsed>=19950&&!stall.saved()&&stall.status().contains("timed out")&&contents(stall.path())=="old"
      &&stall.count()==1&&stall.reads==1,"exporter timeout lost file or samples");
 until([&]{
  QCoreApplication::sendPostedEvents(nullptr,QEvent::DeferredDelete);
  return stall.view->findChildren<QProcess*>().isEmpty();
 },5000);
 stall.launch();stall.wait();need(stall.saved()&&contents(stall.path())==fixture&&stall.reads==1,"retry after timeout");
 old.wait(49000);fresh.wait(8000);
 const auto guard=clock.elapsed();
 std::cout<<"report_guard_ms="<<guard<<" saved_old="<<old.saved()<<" saved_new="<<fresh.saved()<<std::endl;
 need(guard>=59900&&!old.saved()&&old.status().contains("timed out")&&contents(old.path())=="old","report timeout replaced destination");
 need(fresh.saved()&&fresh.status().contains("partial")&&contents(fresh.path())==fixture,"new destination missing partial archive");
 old.late("PK-late");fresh.late("PK-late");QApplication::processEvents();
 need(!old.saved()&&fresh.saved()&&contents(old.path())=="old"&&contents(fresh.path())==fixture
      &&old.count()==1&&fresh.count()==1,"late callbacks changed outcome");
}
}
int main(int argc,char** argv){
 if(argc==2&&QString::fromLocal8Bit(argv[1])=="--export-diagnostics")return fakeExporter();
 QApplication app(argc,argv);app.setQuitOnLastWindowClosed(false);
 int failed=0;
 auto run=[&](const char* name,auto fn){
  try{fn();std::cout<<"PASS "<<name<<std::endl;}
  catch(const std::exception& e){++failed;std::cout<<"FAIL "<<name<<" "<<e.what()<<std::endl;}
 };
 run("D04",recording);run("D05-brief",brief);run("D05-instant",instant);run("D05-cancel-refuse-retry",failure);
 run("D07-invalid-archive",malformed);
 run("D07-exporter-limits",exporterLimits);
 if(argc==1)run("T27",deadlines);
 return failed?1:0;
}
