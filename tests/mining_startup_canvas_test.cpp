// Task CH: the GPU card being launched and the "searching" caption on the real tab 01 canvas, offscreen.
// One simulated, idle GPU card (ALEX never mines): rendered without, then with, a running startup step.
#include "ui/mining_canvas.h"
#include "ui/render/telemetry.h"
#include <QApplication>
#include <QDir>
#include <QImage>
#include <QPainter>
#include <QThread>
#include <iostream>
#include <memory>

int main(int argc,char** argv){
 QApplication app(argc,argv);
 const QString prefix=argc>1?QString::fromLocal8Bit(argv[1]):QString("captures/startup-canvas");
 QDir().mkpath(QFileInfo(prefix).absolutePath());
 std::unique_ptr<QWidget> canvas(pgn::ui::createMiningCanvas());canvas->resize(1366,640);
 FrontierTelemetrySnapshot gpu;gpu.authoritative=true;gpu.runId="startup-fixture";gpu.gpuUuid="GPU-simulated-startup";
 gpu.gpuName="NVIDIA GeForce RTX 3090 (SIMULATED)";gpu.state="idle";gpu.observedUtc=QDateTime::currentDateTimeUtc();
 gpu.gpuSmUtilPercent=0.;pgn::ui::presentDevice(canvas.get(),gpu);
 const auto shot=[&](const QString& name){
  app.processEvents();QImage image(canvas->size(),QImage::Format_ARGB32_Premultiplied);image.fill(QColor("#03151b"));
  {QPainter painter(&image);canvas->render(&painter);}
  if(!image.save(prefix+"-"+name+".png")){std::cerr<<"capture failed\n";std::exit(1);}
  return image;
 };
 const auto before=shot("avant");
 canvas->setProperty("pgn_mining_startup_step","CORE · GATEWAY");
 const auto first=shot("apres");
 QThread::msleep(450);
 const auto second=shot("apres-b");
 canvas->setProperty("pgn_mining_startup_step",QString{});
 const auto after=shot("fin");
 if(first==before){std::cerr<<"FAIL: the running step changed nothing on the canvas\n";return 1;}
 if(first==second){std::cerr<<"FAIL: the launching card does not move\n";return 1;}
 std::cout<<"mining startup canvas: captures written\n";
 return 0;
}
