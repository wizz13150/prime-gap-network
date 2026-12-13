// RR (Robert, 12 Dec 2026): live GPU numbers on screen 01, display only.
// Covers: inventory fresh vs lost 16 s, unknown card, all-N/A lines, silent reader,
// hidden tab, stale live value falling back to the inventory, and closing.
#include "ui/mining_canvas.h"
#include "app/live_gpu_sampler.h"
#include "telemetry.h"
#include "mining/source_age.h"
#include <QApplication>
#include <QElapsedTimer>
#include <QThread>
#include <iostream>
#include <memory>

static const QString kGpu=QStringLiteral("GPU-0123abcd-0123-4567-89ab-0123456789ab");

// Child mode: the test runs itself as a stand-in for nvidia-smi.
static int fakeSmi(const QString& mode){
 for(int i=0;i<200;++i){
  if(mode=="ok")std::cout<<kGpu.toStdString()<<", 77, 123.5, 61, 1500, 5001\n"<<std::flush;
  else if(mode=="na")std::cout<<kGpu.toStdString()<<", [N/A], [N/A], [N/A], [N/A], [N/A]\n"<<std::flush;
  else if(mode=="mixed")std::cout<<kGpu.toStdString()<<", [N/A], 150.0, [N/A], [N/A], [N/A]\n"<<std::flush;
  else if(mode=="unknown")std::cout<<"GPU-ffffffff-ffff-ffff-ffff-ffffffffffff, 50, 100, 60, 1500, 5001\n"<<std::flush;
  QThread::msleep(200);
 }
 return 0;
}

static FrontierResourceTelemetrySnapshot inventory(qint64 ageMs){
 FrontierResourceTelemetrySnapshot sample;sample.valid=true;sample.stale=false;
 sample.observedUtc=QDateTime::currentDateTimeUtc();sample.sequence=sample.observedUtc.toMSecsSinceEpoch()-ageMs;
 sample.receivedMonotonicNs=pgn::mining::receiptMonotonicNs()-ageMs*1000000;
 FrontierResourceDevice device;device.kind="GPU";device.deviceId=kGpu;device.name="QA GPU";
 device.utilizationPercent=10;device.powerWatts=50;device.temperatureC=40;
 sample.devices.append(device);return sample;
}

static bool waitFor(QApplication& app,const std::function<bool()>& done,int ms){
 QElapsedTimer clock;clock.start();
 while(clock.elapsed()<ms){app.processEvents(QEventLoop::AllEvents,50);if(done())return true;QThread::msleep(20);}
 return done();
}

int main(int argc,char** argv){
 if(argc==3&&QString(argv[1])=="--fake-smi")return fakeSmi(argv[2]);
 QApplication app(argc,argv);
 const QString self=QCoreApplication::applicationFilePath();
 std::unique_ptr<QWidget> canvas(pgn::ui::createMiningCanvas());canvas->resize(1380,900);canvas->show();app.processEvents();

 // 1. Fresh inventory: a live value is applied to the presented card only.
 pgn::ui::presentResources(canvas.get(),inventory(0));
 if(!pgn::ui::presentLiveResourceValues(canvas.get(),kGpu,77,123.5,61,1500,5001))return 1;
 if(pgn::ui::presentLiveResourceValues(canvas.get(),"GPU-ffffffff-ffff-ffff-ffff-ffffffffffff",50,1,1,1,1))return 2;
 if(pgn::ui::presentLiveResourceValues(canvas.get(),kGpu,{},{},{},{},{}))return 3;
 if(pgn::ui::liveResourceUtilization(canvas.get(),kGpu)!=std::optional<double>(77))return 4;

 // 2. A live value older than 3 s falls back to the inventory's own value.
 if(!waitFor(app,[&]{return pgn::ui::liveResourceUtilization(canvas.get(),kGpu)==std::optional<double>(10);},6000))return 5;

 // 2b. Mixed line (Astra 14:00): inventory 10, live 77, then 4 s of lines with utilization N/A and
 //     a valid power: the card must show the inventory's 10, never the old live 77.
 pgn::ui::presentResources(canvas.get(),inventory(0));
 if(!pgn::ui::presentLiveResourceValues(canvas.get(),kGpu,77,123.5,61,1500,5001))return 14;
 {
  pgn::app::LiveGpuSampler mixed(canvas.get(),[]{},nullptr,self,{"--fake-smi","mixed"});
  waitFor(app,[]{return false;},4000);
  if(pgn::ui::liveResourceUtilization(canvas.get(),kGpu)!=std::optional<double>(10)){
   std::cerr<<"mixed shows "<<pgn::ui::liveResourceUtilization(canvas.get(),kGpu).value_or(-1)<<"\n";return 15;
  }
  if(mixed.failures()!=0)return 16;
 }

 // 3. Inventory lost for 16 s: no live value may be applied.
 pgn::ui::presentResources(canvas.get(),inventory(16000));
 if(pgn::ui::presentLiveResourceValues(canvas.get(),kGpu,77,123.5,61,1500,5001))return 6;

 // 4. Reader delivering usable lines: values applied, no failure.
 pgn::ui::presentResources(canvas.get(),inventory(0));
 int presented=0;
 {
  pgn::app::LiveGpuSampler sampler(canvas.get(),[&]{++presented;},nullptr,self,{"--fake-smi","ok"});
  if(!waitFor(app,[&]{pgn::ui::presentResources(canvas.get(),inventory(0));return presented>=2;},6000))return 7;
  if(sampler.failures()!=0||!sampler.running())return 8;
  // 5. Tab hidden: the reader stops within about a second and applies nothing more.
  canvas->hide();
  if(!waitFor(app,[&]{return !sampler.running();},2500))return 9;
  const int before=presented;
  waitFor(app,[]{return false;},1500);
  if(presented!=before)return 10;
  canvas->show();
  if(!waitFor(app,[&]{pgn::ui::presentResources(canvas.get(),inventory(0));return sampler.running();},2500))return 11;
 } // 6. Closing: the destructor must return promptly (checked by the overall timeout).

 // 7. Lines all N/A, unknown card, silent reader: each stops after 5 s and counts one failure.
 for(const char* mode:{"na","unknown","silent"}){
  pgn::app::LiveGpuSampler sampler(canvas.get(),[&]{++presented;},nullptr,self,{"--fake-smi",mode});
  const int before=presented;
  if(!waitFor(app,[&]{pgn::ui::presentResources(canvas.get(),inventory(0));return sampler.failures()==1&&!sampler.running();},9000)){
   std::cerr<<"mode "<<mode<<" failures="<<sampler.failures()<<" running="<<sampler.running()<<"\n";return 12;
  }
  if(presented!=before)return 13;
 }
 std::cout<<"live gpu sampler ok\n";
 return 0;
}
