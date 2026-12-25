// The chain height of the footer (models 1B and 13A): a real reading moves it, nothing else does.
#include "ui/render/network_status_label.h"

#include <QApplication>
#include <QElapsedTimer>
#include <QImage>
#include <QProxyStyle>
#include <QThread>
#include <iostream>

using namespace pgn::ui;
static int failed=0;
static void check(bool ok,const char* what){if(!ok){++failed;std::cout<<"FAIL "<<what<<std::endl;}}
struct Quiet:QProxyStyle{static inline bool on=false;
 int styleHint(StyleHint h,const QStyleOption* o,const QWidget* w,QStyleHintReturn* d)const override{return h==SH_Widget_Animation_Duration?(on?0:200):QProxyStyle::styleHint(h,o,w,d);}};
struct Paints:QObject{int count{};QRegion area;bool eventFilter(QObject*,QEvent* e)override{if(e->type()==QEvent::Paint){++count;area=static_cast<QPaintEvent*>(e)->region();}return false;}};
static QImage picture(QWidget& w,int scale=1){QImage image(w.size()*scale,QImage::Format_ARGB32_Premultiplied);image.setDevicePixelRatio(scale);image.fill(QColor("#071820"));w.render(&image,{},{},QWidget::DrawChildren);return image;}

int main(int argc,char** argv)
{
 QApplication app(argc,argv);app.setStyle(new Quiet);
 const QString folder=argc>1?QString::fromLocal8Bit(argv[1]):QString();
 const auto pass=[&](int ms){QElapsedTimer t;t.start();while(t.elapsed()<ms){app.processEvents();QThread::msleep(1);}};
 const auto styled=[](const char* color){return QString("QLabel{color:%1;font:12px Consolas;padding:3px 8px;}").arg(color);};
 QWidget footer;footer.resize(1100,34);
 NetworkStatusLabel label("NETWORK · CONNECTING",&footer);label.setGeometry(12,4,900,26);
 ChainCatchUpLine line(&footer,&label);
 const auto shoot=[&](const char* name){if(!folder.isEmpty())picture(footer,2).save(folder+'/'+name+".png");};
 qint64 tip=QDateTime::currentSecsSinceEpoch()-190;
 const auto read=[&](const char* height,const char* state,bool busy){label.setStyleSheet(styled(busy?"#8dccff":"#69efc5"));label.setBusy(busy);label.setHead(height,state,tip);};
 footer.show();pass(50);

 // Before any height, the plain label; the first height moves nothing.
 read("","CONNECTING",true);check(!label.motion().moving(),"the first text moved");
 read("976","UP TO DATE",false);check(!label.motion().moving(),"the first reading moved");
 check(label.text()=="GOLD TESTNET · CHAIN HEIGHT 976 · UP TO DATE","the full sentence is kept");
 shoot("1-repos");
 // The words before the chain are where a plain label writes them, to the pixel.
 {QLabel plain(label.text());plain.setAlignment(Qt::AlignLeft|Qt::AlignVCenter);plain.setContentsMargins(18,0,0,0);plain.setStyleSheet(styled("#69efc5"));plain.resize(label.size());plain.ensurePolished();
  const auto a=picture(plain),b=picture(label);const int width=26+QFontMetrics(label.font()).horizontalAdvance("GOLD TESTNET · CHAIN HEIGHT");
  check(a.copy(20,0,width-20,24)==b.copy(20,0,width-20,24),"the words before the chain changed place");}
 const auto rest=picture(label);

 // The announcement, then the block.
 read("976 / 977","SYNCING",true);check(label.motion().moving(),"an announced block did not move");
 label.motion().hold(160);shoot("2-annonce");label.motion().finish();shoot("3-annonce");
 check(line.isHidden(),"one block behind is not a catch-up");
 read("977","UP TO DATE",false);check(label.motion().moving(),"a verified block did not move");
 for(const int at:{120,300,480,620,760,900,1080,1250,1400,1550,1800}){label.motion().hold(at);shoot(qPrintable(QString("4-valide-%1").arg(at)));}
 label.motion().finish();
 const auto after=picture(label);
 {NetworkStatusLabel fresh("",&footer);fresh.setGeometry(label.geometry());fresh.setStyleSheet(label.styleSheet());fresh.setHead("977","UP TO DATE",tip);fresh.show();
  check(picture(fresh)==after,"the last image is not the one of a first reading at 977");fresh.hide();}
 check(rest.size()==after.size()&&rest!=after,"the number did not change");

 // Twenty blocks in one reading: one movement. The same reading again: none.
 read("997","UP TO DATE",false);check(label.motion().moving(),"twenty blocks");label.motion().hold(1100);shoot("5-vingt");label.motion().finish();
 read("997","UP TO DATE",false);check(!label.motion().moving(),"the same reading moved");

 // The cost: what is painted during one block, and nothing after.
 Paints paints;label.installEventFilter(&paints);pass(50);paints.count=0;
 read("998","UP TO DATE",false);pass(2400);const int moved=paints.count;
 check(moved>5&&moved<170,"paints of one block");check(paints.area.boundingRect().right()<label.width()-250,"the empty side of the footer was painted");
 paints.count=0;pass(1000);check(paints.count==0,"painted at rest");
 read("999","UP TO DATE",false);label.motion().hold(600);{QImage image(label.size(),QImage::Format_ARGB32_Premultiplied);QElapsedTimer t;t.start();for(int i=0;i<200;++i)label.render(&image);std::cout<<"block: "<<moved<<" paints, "<<t.nsecsElapsed()/200/1000<<" us each"<<std::endl;}
 label.motion().finish();

 // The next block: the time since the last one, never a figure that is not known.
 using Label=NetworkStatusLabel;
 check(Label::age(0)=="now"&&Label::age(59)=="now"&&Label::age(60)=="1 min"&&Label::age(3599)=="59 min"&&Label::age(7300)=="2 h"&&Label::age(90000)=="1 d","the age of the last block");
 {const auto known=picture(label);tip-=300;read("999","UP TO DATE",false);check(!label.motion().moving()&&picture(label)!=known,"eight minutes look like three");
  shoot("9-huit-minutes");tip=0;read("999","UP TO DATE",false);check(picture(label)!=known,"an unknown time is written");shoot("9-inconnu");tip=QDateTime::currentSecsSinceEpoch()-190;read("999","UP TO DATE",false);}
 // A narrow window keeps two links, and nothing is cut.
 label.resize(620,26);shoot("9-etroit");label.resize(900,26);

 // Catching up: the line follows the readings, the numbers roll, and it leaves once caught up.
 read("1212 / 1976","SYNCING",true);check(!line.isHidden()&&!line.motion().moving(),"the first share is there at once");
 read("1389 / 1976","SYNCING",true);check(line.motion().moving()&&label.motion().moving(),"a new share did not move");
 label.motion().hold(200);line.motion().hold(200);shoot("6-rattrape");check(qFuzzyCompare(line.share(),1389./1976),"the share is the reading");
 label.motion().finish();line.motion().finish();shoot("7-rattrape");check(!line.isHidden(),"the line stays while behind");
 read("1976","UP TO DATE",false);line.motion().hold(800);label.motion().hold(600);shoot("8-fini");line.motion().finish();label.motion().finish();check(line.isHidden(),"the line stayed after the catch-up");
 read("1976 / 1990","SYNCING",true);check(!line.isHidden(),"behind again");read("1976","CONNECTION UNAVAILABLE",false);check(line.isHidden(),"no height announced: no share");

 // Hidden or calm: the last image at once, and the turning arrows stop too.
 label.motion().finish();footer.hide();read("1977","UP TO DATE",false);check(!label.motion().moving(),"moved while hidden");footer.show();pass(30);
 Quiet::on=true;read("1978","UP TO DATE",false);check(!label.motion().moving(),"moved although animations are off");
 label.setBusy(true);pass(50);paints.count=0;pass(300);check(paints.count==0,"the arrows turned although animations are off");
 std::cout<<(failed?"FAILED chain height motion":"PASS chain height motion")<<std::endl;return failed?1:0;
}
