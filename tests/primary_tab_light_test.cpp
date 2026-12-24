// The light on the edge of WALLET and SOCIAL (model 10B): only a change seen by this Horizon lights it.
#include "ui/render/horizon_notification_dot.h"
#include "ui/render/horizon_primary_navigation.h"
#include "ui/render/primary_tab_light.h"

#include <QApplication>
#include <QElapsedTimer>
#include <QFrame>
#include <QHBoxLayout>
#include <QImage>
#include <QProxyStyle>
#include <QPushButton>
#include <QThread>
#include <iostream>

using namespace pgn::ui;
static int failed=0;
static void check(bool ok,const char* what){if(!ok){++failed;std::cout<<"FAIL "<<what<<std::endl;}}
struct Quiet:QProxyStyle{static inline bool on=false;
 int styleHint(StyleHint h,const QStyleOption* o,const QWidget* w,QStyleHintReturn* d)const override{return h==SH_Widget_Animation_Duration?(on?0:200):QProxyStyle::styleHint(h,o,w,d);}};
struct Paints:QObject{int count{};bool eventFilter(QObject*,QEvent* e)override{count+=e->type()==QEvent::Paint;return false;}};

int main(int argc,char** argv)
{
 QApplication app(argc,argv);app.setStyle(new Quiet);
 const QString folder=argc>1?QString::fromLocal8Bit(argv[1]):QString();
 const auto pass=[&](int ms){QElapsedTimer t;t.start();while(t.elapsed()<ms){app.processEvents();QThread::msleep(1);}};
 QFrame bar;bar.setObjectName("horizonCoinNavigation");bar.setStyleSheet(HorizonPrimaryNavigationStyle());auto* row=new QHBoxLayout(&bar);row->setContentsMargins(14,5,14,5);
 QPushButton wallet("WALLET\nPGN CORE CLIENT"),social("SOCIAL\nCOMMUNITY SPACE");
 for(auto* b:{&wallet,&social}){b->setFixedSize(172,33);b->setCheckable(true);row->addWidget(b);}
 wallet.setObjectName("wallet");social.setObjectName("social");wallet.setIconSize({14,14});
 auto* dot=attachNotificationDot(&social);PrimaryTabLight walletLight(&wallet),socialLight(&social);
 const auto shoot=[&](const char* name){if(folder.isEmpty())return;QImage image(bar.size()*3,QImage::Format_ARGB32_Premultiplied);image.setDevicePixelRatio(3);bar.render(&image);image.save(folder+'/'+name+".png");};
 const auto light=[](const char* color){QPixmap pixels(14,14);pixels.fill(Qt::transparent);QPainter p(&pixels);p.setRenderHint(QPainter::Antialiasing);p.setPen(Qt::NoPen);p.setBrush(QColor(color));p.drawEllipse(QRectF(3,3,8,8));p.end();return QIcon(pixels);};
 const auto red=light("#ff5d6c"),green=light("#39dc8a");
 const auto online=[&](bool on){wallet.setIcon(on?green:red);wallet.setProperty("pgn_core_online",on);};
 const auto unread=[&](int count){showNotification(&social,dot,count,"Chat","messages");};
 bar.show();pass(40);
 online(false);unread(0);check(!walletLight.motion().moving()&&!socialLight.motion().moving(),"the first facts lit a tab");
 online(true);check(walletLight.motion().moving(),"the node was joined and nothing showed it");
 for(const int at:{130,420,700}){walletLight.motion().hold(at);shoot(qPrintable(QString("o-portefeuille-%1").arg(at)));}
 walletLight.motion().finish();check(wallet.icon().cacheKey()==green.cacheKey()&&walletLight.isHidden(),"the tab does not keep its own green dot");
 online(true);check(!walletLight.motion().moving(),"the same fact lit the tab again");
 unread(1);check(socialLight.motion().moving()&&dot->isVisible(),"a message lit nothing, or its dot waits");
 socialLight.motion().hold(110);shoot("o-social-110");socialLight.motion().hold(500);shoot("o-social-500");socialLight.motion().finish();
 check(dot->mask().isEmpty(),"the dot stayed cut");shoot("o-fin");
 unread(0);check(!socialLight.motion().moving(),"reading the messages lit the tab");
 Paints paints;wallet.installEventFilter(&paints);walletLight.installEventFilter(&paints);
 online(false);pass(1100);const int moved=paints.count;paints.count=0;pass(1000);check(moved>3&&paints.count==0,"painted at rest");
 online(true);walletLight.motion().hold(500);{QImage image(wallet.size(),QImage::Format_ARGB32_Premultiplied);QElapsedTimer t;t.start();for(int i=0;i<300;++i)wallet.render(&image);std::cout<<"tab: "<<moved<<" paints, "<<t.nsecsElapsed()/300/1000<<" us each"<<std::endl;}walletLight.motion().finish();
 bar.hide();online(false);check(!walletLight.motion().moving()&&wallet.icon().cacheKey()==red.cacheKey(),"moved while hidden");bar.show();
 Quiet::on=true;online(true);unread(3);check(!walletLight.motion().moving()&&!socialLight.motion().moving()&&dot->isVisible(),"moved although animations are off");
 std::cout<<(failed?"FAILED primary tab light":"PASS primary tab light")<<std::endl;return failed?1:0;
}
