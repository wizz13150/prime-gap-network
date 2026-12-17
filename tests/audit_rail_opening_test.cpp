// Tab 02 opens on the graph: the rail of tickets under it must be there at once, without touching the switch
// (Alex, 17 Dec 2026). The real tab, in a real WebView2, is judged on the pixels it shows.
#include "ui/audit_animation_view.h"
#include "ui/audit3d/audit_native_surface.h"
#include <QAbstractButton>
#include <QApplication>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QImage>
#include <QTabWidget>
#include <QTemporaryDir>
#include <iostream>

namespace {
const QString genesis(64,'1'),tip(64,'2');
// A colour nothing else on the page uses: every such pixel is a ticket of the rail.
const QColor mark("#ff00aa");

QJsonObject activity(){
 return {{"schema","PGN_AUDIT_ACTIVITY_V1"},{"state",QJsonObject{{"genesis",genesis},{"bestblockhash",tip},{"height",3}}},
  {"scope","global_counts_with_bounded_public_job_rows"},{"rebase",true},{"truncated",false},
  {"totals",QJsonObject{{"active_reports",0},{"active_jobs",0},{"recent_reports",0},{"passed_audits_since_height",0},
   {"selected_active_reports",0},{"selected_recent_reports",0}}},{"audits",QJsonArray{}}};
}
QJsonObject atlas(){
 QJsonArray details;
 for(int i=0;i<8;++i)
  details.append(QJsonObject{{"request",QString::number(i+1).rightJustified(64,'0')},{"stage","assigned"},
   {"start",QString::number(1000+i*100)},{"end",QString::number(1100+i*100)}});
 return {{"genesis",genesis},{"bestblockhash",tip},{"height",3},{"start","1000"},{"end","1800"},{"bit_scale",false},
  {"range_origin","1000"},{"range_limit","1800"},{"ticket_width","100"},{"pan_sequence",0},{"details",details},
  {"details_truncated",false},{"bins",QJsonArray{}},{"totals",QJsonObject{{"assigned",QJsonObject{{"tickets",8}}}}},
  {"stage_palette",QJsonArray{QJsonObject{{"stage","assigned"},{"color",mark.name()}}}}};
}
void wait(int ms){QEventLoop loop;QTimer::singleShot(ms,&loop,&QEventLoop::quit);loop.exec();}

int railPixels(pgn::audit3d::Surface* surface,const QString& path){
 QEventLoop loop;bool saved=false;
 surface->capture(path,[&](bool ok){saved=ok;loop.quit();});
 QTimer::singleShot(10000,&loop,&QEventLoop::quit);loop.exec();
 const QImage image(path);
 if(!saved||image.isNull())return -1;
 int count=0;
 for(int y=0;y<image.height();++y)for(int x=0;x<image.width();++x){
  const QColor c=image.pixelColor(x,y);
  count+=std::abs(c.red()-mark.red())<40&&c.green()<40&&std::abs(c.blue()-mark.blue())<40;
 }
 return count;
}
}

int main(int argc,char** argv){
 qputenv("QT_QPA_PLATFORM","windows"); // WebView2 needs a real window; it stays off the screen.
 QApplication app(argc,argv);
 QTemporaryDir scratch;
 const QString folder=argc>1?QString::fromLocal8Bit(argv[1]):scratch.path();
 QDir().mkpath(folder);
 // As in Horizon: the window opens on another tab, the renderer is warmed hidden, then the tab is clicked.
 QTabWidget window;window.addTab(new QWidget,"01");
 auto& view=*new pgn::ui::AuditAnimationView(
  [](qint64,const QString&,const QJsonArray&,auto done){done(activity(),{});},
  [](const QJsonArray&,QWidget*){return QJsonObject{{"__atlas",atlas()}};});
 view.setTicketSeriesReader([](int offset,int,auto done){
  done({{"state",QJsonObject{{"bestblockhash",tip},{"height",3}}},{"offset",offset},
   {"blocks",QJsonArray{QJsonArray{1700003600,3},QJsonArray{1700001800,2},QJsonArray{1700000000,1}}}},{});
 });
 window.addTab(&view,"02");
 window.setAttribute(Qt::WA_ShowWithoutActivating);window.setWindowFlag(Qt::Tool,true);
 window.resize(1366,360);window.move(-30000,-30000);window.show();
 bool warmed=false;view.prepareForStartup([&]{warmed=true;});
 pgn::audit3d::Surface* surface=nullptr;
 for(auto* child:view.findChildren<QWidget*>())
  if(auto* found=dynamic_cast<pgn::audit3d::Surface*>(child))surface=found;
 auto* animation=view.findChild<QAbstractButton*>("pgn-audit-mode-animation");
 if(!surface||!animation)return 2;
 QElapsedTimer clock;clock.start();
 while((!warmed||!surface->property("pgn_audit3d_ready").toBool())&&clock.elapsed()<30000)wait(50);
 if(!surface->property("pgn_audit3d_ready").toBool()){
  std::cerr<<"renderer not ready: "<<surface->property("pgn_audit3d_error").toString().toStdString()<<"\n";return 3;
 }
 int failures=0;
 const auto expectRail=[&](const char* name,const char* when){
  const int pixels=railPixels(surface,QDir(folder).filePath(QString::fromLatin1(name)+".png"));
  std::cout<<when<<": "<<pixels<<" rail pixels\n";
  if(pixels<100){std::cerr<<"FAILED: the rail is missing "<<when<<"\n";++failures;}
 };
 window.setCurrentWidget(&view);wait(2000);
 if(animation->isChecked()){std::cerr<<"FAILED: the tab does not open on the graph\n";++failures;}
 expectRail("1-opening","when the tab opens on the graph");
 animation->click();
 expectRail("2-switching","while the animation starts");
 wait(2500);
 expectRail("3-animation","under the animation");
 animation->click();wait(500);
 expectRail("4-graph-again","back on the graph");
 window.setCurrentIndex(0);wait(200);window.setCurrentWidget(&view);wait(1000);
 expectRail("5-reopened","when the tab is opened again");
 return failures?1:0;
}
