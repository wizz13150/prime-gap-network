// Horizon beside the clock: the hide button, the live card and its values (Alex, 21 Dec 2026, task 30).
#include "gallery/horizon_fixtures.h"
#include "ui/public_profile_button.h"
#include "ui/render/horizon_primary_navigation.h"
#include <QHBoxLayout>
#include <QLabel>
#include <QEventLoop>
#include <QMainWindow>
#include <QPolygonF>
#include <QTemporaryDir>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <QProxyStyle>
#include "paints_at_rest.h"

// Windows "show animations": off when `on` is true.
struct Quiet:QProxyStyle{static inline bool on=false;
    int styleHint(StyleHint h,const QStyleOption* o,const QWidget* w,QStyleHintReturn* d)const override{return h==SH_Widget_Animation_Duration&&on?0:QProxyStyle::styleHint(h,o,w,d);}};
static void require(bool ok,const char* what){if(!ok){std::printf("FAIL %s\n",what);std::exit(1);}}

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
// With a real icon by the clock (run without the offscreen platform): the messages Windows sends for the icon.
static int hoverMessages(){
    int hovers=0;require(!pgn::ui::listenToTrayHover([&]{++hovers;}),"no icon, nothing to listen to");
    QPixmap pm(16,16);pm.fill(Qt::darkCyan);QSystemTrayIcon icon{QIcon(pm)};
    icon.show();QCoreApplication::processEvents();
    require(pgn::ui::listenToTrayHover([&]{++hovers;})&&pgn::ui::listenToTrayHover([&]{++hovers;}),"the icon is listened to, once");
    HWND window{};EnumThreadWindows(GetCurrentThreadId(),[](HWND h,LPARAM out)->BOOL{wchar_t n[128]{};GetClassNameW(h,n,127);
        if(!wcsstr(n,L"TrayIconMessageWindow"))return TRUE;*reinterpret_cast<HWND*>(out)=h;return FALSE;},reinterpret_cast<LPARAM>(&window));
    require(window!=nullptr,"Qt's icon window is found");
    const auto send=[&](UINT event){SendMessageW(window,WM_APP+101,0,MAKELPARAM(event,0));};
    const int before=hovers;send(WM_MOUSEMOVE);require(hovers==before+1,"a pointer move on the icon is one hover");
    SendMessageW(window,WM_NULL,0,WM_MOUSEMOVE);require(hovers==before+1,"another message is no hover");
    {POINT at{};GetCursorPos(&at);const auto away=[](LONG v){return static_cast<WORD>(static_cast<short>(v+600));};SendMessageW(window,WM_APP+101,MAKEWPARAM(away(at.x),away(at.y)),MAKELPARAM(WM_MOUSEMOVE,0));
     require(!pgn::ui::trayPointerStillOnIcon(),"a report handled late, the pointer far from the icon, opens no card");}
    int clicks=0;QObject::connect(&icon,&QSystemTrayIcon::activated,&icon,[&]{++clicks;});
    send(WM_USER+0);QCoreApplication::processEvents();require(clicks==1,"Qt still receives the click");
    icon.hide();QCoreApplication::processEvents();icon.show();QCoreApplication::processEvents();
    require(pgn::ui::listenToTrayHover([&]{++hovers;}),"a new icon window is listened to again");
    pgn::ui::stopTrayHover();icon.hide();
    {QWidget host;pgn::ui::HorizonTray t(&host,[]{return QJsonObject{};});QStringList items;
     for(const auto* a:t.menu()->actions())if(!a->isSeparator())items<<a->text();
     require(items==QStringList({"Open Horizon","Quit Horizon"}),"the menu opens and quits, nothing else");}
    std::printf("PASS tray hover messages\n");return 0;
}
#endif

int main(int argc,char** argv){
    QApplication app(argc,argv);app.setStyle(new Quiet);
#ifdef _WIN32
    if(argc>1&&!qstrcmp(argv[1],"--hover-messages"))return hoverMessages();
#endif
    {
        QTemporaryDir settings;
        require(settings.isValid(),"temporary tray settings");
        QCoreApplication::setOrganizationName("PGNTests");
        QCoreApplication::setApplicationName("DashboardTray");
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,settings.path());
        pgn::ui::HorizonTrayCard card;
        card.setState(pgn::ui::TrayCardState{});
        card.addDashboard(new QLabel("Dashboard content"));
        card.appear();
        card.fade().finish();
        require(!card.dashboardVisible(),"Mining opens by default");
        for(auto* button:card.findChildren<QToolButton*>())
            if(button->text()=="Dashboard")button->click();
        require(card.dashboardVisible(),"the dashboard tab shows its content");
        card.leave();
        card.fade().finish();
        require(!card.dashboardVisible(),"the dashboard stops being visible after the fade");
        pgn::ui::HorizonTrayCard reopened;
        reopened.addDashboard(new QLabel("Dashboard content"));
        reopened.appear();
        reopened.fade().finish();
        require(reopened.dashboardVisible(),"a new tray restores Dashboard");
        for(auto* button:reopened.findChildren<QToolButton*>())
            if(button->text()=="Mining")button->click();
        require(!reopened.dashboardVisible(),"Mining remains reachable");
    }
    {   // The card opens on the icon only, stays while the pointer is there, then leaves.
        QWidget host;pgn::ui::HorizonTray t(&host,[]{return QJsonObject{};});
        if(!t.icon()){
            QCursor::setPos(400,400);for(int i=0;i<5;++i)t.watchPointer();
            require(!t.card()->isVisible(),"a pointer nobody reported on the icon opens nothing");
            // A pointer that crosses the icon opens nothing; one that rests there half a second opens the card in a fade.
            const auto wait=[](int ms){QEventLoop loop;QTimer::singleShot(ms,&loop,&QEventLoop::quit);loop.exec();};
            const auto settle=[&]{t.card()->fade().finish();};
            t.pointerOnIcon();require(!t.card()->isVisible(),"the card does not open at once");
            wait(200);QCursor::setPos(5,5);t.watchPointer();QCursor::setPos(400,400);wait(450);
            require(!t.card()->isVisible(),"a pointer that only passes opens nothing");
            t.pointerOnIcon();wait(300);t.pointerOnIcon();require(!t.card()->isVisible(),"not before half a second");
            wait(260);require(t.card()->isVisible()&&t.card()->fade().moving()&&t.card()->windowOpacity()<1,"half a second on the icon opens the card, in a fade");
            settle();require(t.card()->isVisible()&&t.card()->windowOpacity()==1,"the fade ends on the whole card");
            QCursor::setPos(410,408);for(int i=0;i<9;++i)t.watchPointer();
            require(t.card()->isVisible(),"the card stays while the pointer rests on the icon");
            QCursor::setPos(t.card()->geometry().center());for(int i=0;i<9;++i)t.watchPointer();
            require(t.card()->isVisible(),"the card stays while the pointer is on it");
            QCursor::setPos(5,5);for(int i=0;i<3;++i)t.watchPointer();
            require(t.card()->isVisible()&&!t.card()->shown(),"the card leaves in a fade");settle();
            require(!t.card()->isVisible(),"the card leaves with the pointer");
        }
    }
    QMainWindow window;window.resize(800,500);window.show();
    int samples=0;double rate=1234567;
    pgn::ui::HorizonTray tray(&window,[&]{++samples;return QJsonObject{
        {"mining_control",QJsonObject{{"desired_on",true}}},
        {"ticket",QJsonObject{{"phase","Searching"},{"ticket_number",2412},{"average_rate",rate},{"positions",640},{"positions_total",1000}}},
        {"network",QJsonObject{{"height",536},{"peers",4},{"status","GOLD TESTNET · UP TO DATE"}}},
        {"hardware",QJsonObject{{"devices",QJsonArray{QJsonObject{{"name","NVIDIA GeForce RTX 3090"},{"utilization_percent",97}}}}}},
        {"live",QJsonObject{}}};});
    require(tray.hideButton()&&tray.hideButton()->objectName()=="pgn-hide-to-tray","the hide button exists");
    tray.showCard(QRect(900,1040,24,24));
    auto* card=tray.card();card->fade().finish();
    require(card->isVisible()&&samples==1,"hovering shows the card with a fresh sample");
    const auto& s=card->state();
    require(s.status=="MINING"&&s.live,"a working miner reads MINING");
    require(s.rows.size()==4&&s.rows[0].label=="Speed"&&s.rows[0].value=="1.23 M/s"&&s.rows[1].label=="Chain height"&&s.rows[1].value=="536"
        &&s.rows[2].label=="Load"&&s.rows[2].value=="97 %"&&s.rows[3].label=="Peers","tiles: miner on the left, network on the right");
    require(s.workers.size()==1&&s.workers[0].ticket=="#2,412"&&qAbs(s.workers[0].progress-0.64)<1e-9&&s.workers[0].load==97,"the card's line holds its ticket and progress");
    require(qAbs(pgn::ui::trayCardState(QJsonObject{{"ticket",QJsonObject{{"ticket_number",1}}}},0.25).workers.value(0).progress-0.25)<1e-9,"the rail of tab 01 wins");
    {QJsonArray eight;for(int i=0;i<8;++i)eight.append(QJsonObject{{"name",QString("RTX 4090 #%1").arg(i)},{"ticket_number",3000+i},{"progress",i/8.0},{"rate",1e5},{"load",90}});
     const auto many=pgn::ui::trayCardState(QJsonObject{{"workers",eight}});require(many.workers.size()==8&&many.workers[7].ticket=="#3,007"&&qAbs(many.rate-8e5)<1,"eight cards, eight lines");}
    require(pgn::ui::trayCardState(QJsonObject{}).status=="PAUSED","no sample reads PAUSED, never a crash");
    if(argc>2)card->setMark(QPixmap(QString(argv[2])));
    for(int i=0;i<40;++i){rate=1.1e6+2.5e5*std::sin(i/4.0)+i*4000;tray.showCard(QRect(900,1040,24,24));}
    if(argc>1)card->grab().save(QString(argv[1])+"/tray-card.png");
    if(argc>1){  // Four cards, one ticket each, as lot 144 will give them.
        pgn::ui::HorizonTrayCard four;if(argc>2)four.setMark(QPixmap(QString(argv[2])));
        const char* names[]={"GPU 0 · RTX 3090","GPU 1 · RTX 3090","GPU 2 · RTX 4090","GPU 3 · RTX 3060"};
        for(int k=0;k<40;++k){QJsonArray w;for(int i=0;i<4;++i)w.append(QJsonObject{{"name",names[i]},{"ticket_number",2412+i*3},
            {"progress",0.18+0.21*i},{"rate",(i==2?6.1e5:i==3?1.9e5:3.0e5)*(1+0.08*std::sin(k/4.0+i))},{"load",i==3?88:96}});
          four.setState(pgn::ui::trayCardState(QJsonObject{{"mining_control",QJsonObject{{"desired_on",true}}},{"ticket",QJsonObject{{"phase","Searching"}}},
            {"network",QJsonObject{{"height",536},{"peers",4}}},{"workers",w}}));}
        four.grab().save(QString(argv[1])+"/tray-card-4gpu.png");}
    if(argc>1){  // Mock-up for Alex: the taskbar corner with our icon and the card above it.
        QPixmap shot(760,420);QPainter p(&shot);p.setRenderHint(QPainter::Antialiasing);
        QLinearGradient sky(0,0,760,420);sky.setColorAt(0,QColor("#1c3b5a"));sky.setColorAt(1,QColor("#3a6d8c"));p.fillRect(shot.rect(),sky);
        const QRect bar(0,372,760,48);p.fillRect(bar,QColor(32,32,32,235));p.setPen(QColor(70,70,70));p.drawLine(bar.topLeft(),bar.topRight());
        p.setPen(QColor("#ffffff"));p.setFont(QFont("Segoe UI",9));
        p.drawText(QRect(668,378,84,18),Qt::AlignRight,"01:30");p.drawText(QRect(648,396,104,18),Qt::AlignRight,"21/12/2026");
        p.setFont(QFont("Segoe UI",12));p.drawText(QRect(470,372,24,48),Qt::AlignCenter,QString::fromUtf8("\xCB\x84"));  // ^ hidden icons
        // Our icon, hovered: the light square Windows draws under the pointer.
        const QRect icon(504,382,28,28);p.setPen(Qt::NoPen);p.setBrush(QColor(255,255,255,30));p.drawRoundedRect(icon,4,4);
        const auto mark=QPixmap(QString(argv[2]));if(!mark.isNull())p.drawPixmap(icon.adjusted(5,5,-5,-5),mark.scaled(18,18,Qt::KeepAspectRatio,Qt::SmoothTransformation));
        p.setPen(QPen(QColor("#ffffff"),1.6));p.setBrush(Qt::NoBrush);
        for(int r:{4,8,12})p.drawArc(QRectF(560-r,398-r,2*r,2*r),45*16,90*16);  // Wi-Fi
        p.drawRect(QRectF(588,391,8,10));p.drawLine(QPointF(596,391),QPointF(602,386));p.drawLine(QPointF(602,386),QPointF(602,406));p.drawLine(QPointF(602,406),QPointF(596,401));  // speaker
        p.drawRoundedRect(QRectF(616,390,20,11),2,2);p.fillRect(QRectF(618,392,12,7),QColor("#ffffff"));  // battery
        const QPixmap c=card->grab();p.drawPixmap(icon.center().x()-c.width()/2-60,icon.top()-c.height()-10,c);
        // Pointer on the icon.
        QPolygonF arrow({QPointF(520,396),QPointF(520,412),QPointF(524,408),QPointF(527,415),QPointF(529,414),QPointF(526,407),QPointF(531,407)});
        p.setPen(QPen(Qt::black,1));p.setBrush(Qt::white);p.drawPolygon(arrow);
        p.end();shot.save(QString(argv[1])+"/tray-maquette.png");}
    if(argc>1){  // The top right corner of Horizon for Alex: Windows' three buttons, then the real top bar end.
        QWidget corner;corner.resize(620,80);corner.setStyleSheet("background:#05161b;");
        auto* top=new QFrame(&corner);top->setObjectName("horizonCoinNavigation");top->setStyleSheet(HorizonPrimaryNavigationStyle());
        top->setGeometry(0,32,620,43);auto* box=new QHBoxLayout(top);box->setContentsMargins(14,5,14,5);box->setSpacing(8);
        auto* role=new QLabel("Light Miner");role->setStyleSheet("color:#9fd6cf;font:13px 'Segoe UI';");box->addStretch(1);box->addWidget(role);
        box->addWidget(pgn::ui::createPublicProfileButton(top));
        pgn::ui::HorizonTray shotTray(&corner,[]{return QJsonObject{};});box->addWidget(shotTray.hideButton());
        corner.show();app.processEvents();
        QPixmap shot=corner.grab();QPainter p(&shot);p.setRenderHint(QPainter::Antialiasing);
        p.fillRect(QRect(0,0,620,32),QColor("#202020"));p.setPen(QColor("#cccccc"));p.setFont(QFont("Segoe UI",9));
        p.drawText(QRect(10,0,300,32),Qt::AlignVCenter|Qt::AlignLeft,"PGN Horizon · Beta 142");
        p.setPen(QPen(QColor("#ffffff"),1));
        p.drawLine(QPointF(463,16),QPointF(473,16));                    // minimise
        p.drawRect(QRectF(509,11,10,10));                                // maximise
        p.drawLine(QPointF(555,11),QPointF(565,21));p.drawLine(QPointF(565,11),QPointF(555,21));  // close
        // Pointer on our button, which shows its hover frame and its tooltip.
        const QRect b=shotTray.hideButton()->geometry().translated(0,32);
        p.setPen(QPen(QColor("#69efc5"),1));p.setBrush(QColor("#0d4948"));p.drawRoundedRect(QRectF(b).adjusted(.5,.5,-.5,-.5),7,7);
        p.drawPixmap(QRect(b.center().x()-11,b.center().y()-11,22,22),pgn::ui::hideIcon().pixmap(QSize(40,40),QIcon::Active));
        // Its tooltip, as Horizon styles it.
        QLabel tip(pgn::ui::hideTip());tip.setWordWrap(true);tip.setFixedWidth(300);
        tip.setStyleSheet("QLabel{background:#061b22;color:#e8fffb;border:1px solid #256573;padding:8px;font:12px 'Segoe UI';}");tip.adjustSize();
        const QPixmap tp=tip.grab();QPixmap tall(shot.width(),b.bottom()+tp.height()+20);tall.fill(QColor("#05161b"));
        {QPainter q(&tall);q.drawPixmap(0,0,shot);q.drawPixmap(b.right()-tp.width()+4,b.bottom()+8,tp);}
        p.end();shot=tall;p.begin(&shot);
        p.end();shot.save(QString(argv[1])+"/tray-bouton.png");
        std::printf("button at %d,%d %dx%d\n",b.x(),b.y(),b.width(),b.height());}
    {   // Model 46A: digits roll, bars glide, a new block and another number of peers light their tile once.
        pgn::ui::HorizonTrayCard live;
        const auto sample = gallery::traySample;
        const auto still=[&]{return !live.valuesMotion().moving()&&!live.blockLight().moving()&&!live.peersLight().moving();};
        const auto shoot=[&](const char* name){if(argc>1)live.grab().save(QString(argv[1])+"/"+name+".png");};
        const auto rest=[&]{live.valuesMotion().finish();live.blockLight().finish();live.peersLight().finish();};
        live.setState(sample(976,8,2412,.40));live.setState(sample(976,8,2412,.45));require(still(),"a hidden card does not move");
        live.show();app.processEvents();require(still(),"the card opens on the last values");
        live.setState(sample(976,8,2412,.45));require(still(),"the same reading moves nothing");
        live.setState(sample(977,8,2412,.75));require(live.valuesMotion().moving()&&live.blockLight().moving()&&!live.peersLight().moving(),"a new block lights its tile");
        live.valuesMotion().hold(150);live.blockLight().hold(150);
        require(live.bars()[0]>.45&&live.bars()[0]<.75&&live.bars()[1]==.31,"the bar is on its way to the reading");shoot("tray-bloc");rest();
        require(live.bars()[0]==.75,"the bar ends on the reading");
        live.setState(sample(977,9,2412,.97));require(live.peersLight().moving()&&!live.blockLight().moving(),"another peer lights its tile");
        live.valuesMotion().hold(190);live.peersLight().hold(190);shoot("tray-pair");rest();
        live.setState(sample(977,9,2418,.04));live.valuesMotion().hold(160);shoot("tray-ticket-1");live.valuesMotion().hold(560);shoot("tray-ticket-2");
        require(live.bars()[0]<=.04,"a new ticket starts from nothing");rest();
        QImage image(live.size(),QImage::Format_ARGB32_Premultiplied);QElapsedTimer spent;spent.start();
        for(int i=0;i<200;++i)live.render(&image);
        std::printf("tray card: %lld us each\n",static_cast<long long>(spent.nsecsElapsed()/200/1000));
        live.hide();live.setState(sample(978,7,2418,.06));require(still(),"hidden, the values are simply there");
        require(PaintsAtRest::during(&live,1000)==0,"a closed card is never painted");
        // Open, the light of the state and the end of the curve breathe, as before 46A. Without animations nothing does.
        Quiet::on=true;live.show();
        require(PaintsAtRest::during(&live,1000)==0,"without animations an open card is painted at rest");
        live.setState(sample(979,7,2418,.08));require(still(),"without animations the values are simply there");
        live.hide();Quiet::on=false;
    }
    if(QSystemTrayIcon::isSystemTrayAvailable()){tray.hideToTray();require(!window.isVisible(),"the button hides the window");tray.restore();require(window.isVisible(),"the icon brings it back");}
    else require(!tray.hideButton()->isEnabled(),"without a notification area the button cannot lose the window");
    std::printf("PASS tray: hide button, live card values, no-sample safety\n");
    return 0;
}
