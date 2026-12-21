// Horizon beside the clock: the hide button, the live card and its values (Alex, 21 Dec 2026, task 30).
#include "ui/horizon_tray.h"
#include <QMainWindow>
#include <QPolygonF>
#include <cmath>
#include <cstdio>
#include <cstdlib>

static void require(bool ok,const char* what){if(!ok){std::printf("FAIL %s\n",what);std::exit(1);}}

int main(int argc,char** argv){
    QApplication app(argc,argv);
    QMainWindow window;window.resize(800,500);window.show();
    int samples=0;double rate=1234567;
    pgn::ui::HorizonTray tray(&window,[&]{++samples;return QJsonObject{
        {"mining_control",QJsonObject{{"desired_on",true}}},
        {"ticket",QJsonObject{{"phase","Searching"},{"ticket_number",2412},{"average_rate",rate},{"positions",640},{"positions_total",1000}}},
        {"network",QJsonObject{{"height",536},{"peers",4},{"status","GOLD TESTNET · UP TO DATE"}}},
        {"hardware",QJsonObject{{"devices",QJsonArray{QJsonObject{{"utilization_percent",97}}}}}},
        {"live",QJsonObject{{"miner_message","Range 18 of 64 · candidate sieve"}}}};});
    require(tray.hideButton()&&tray.hideButton()->objectName()=="pgn-hide-to-tray","the hide button exists");
    tray.showCard(QRect(900,1040,24,24));
    auto* card=tray.card();
    require(card->isVisible()&&samples==1,"hovering shows the card with a fresh sample");
    const auto& s=card->state();
    require(s.status=="MINING"&&s.live,"a working miner reads MINING");
    bool ticket=false,speed=false,height=false;
    for(const auto& row:s.rows){speed|=row.label=="Speed"&&row.value=="1.23M/s";height|=row.label=="Chain height"&&row.value=="536";}
    ticket=s.ticket=="#2,412"&&s.phase=="Searching";require(ticket&&speed&&height,"ticket, speed and height read in the card");
    require(qAbs(s.progress-0.64)<1e-9,"the bar is the ticket progress");
    bool load=false;for(const auto& row:s.rows)load|=row.label=="GPU 0 load"&&row.value=="97 %";require(load,"the card's load stays as a line");
    require(qAbs(pgn::ui::trayCardState(QJsonObject{},0.25).progress-0.25)<1e-9,"the rail of tab 01 wins");
    require(pgn::ui::trayCardState(QJsonObject{}).status=="PAUSED","no sample reads PAUSED, never a crash");
    if(argc>2)card->setMark(QPixmap(QString(argv[2])));
    for(int i=0;i<40;++i){rate=1.1e6+2.5e5*std::sin(i/4.0)+i*4000;tray.showCard(QRect(900,1040,24,24));}
    if(argc>1)card->grab().save(QString(argv[1])+"/tray-card.png");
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
    if(QSystemTrayIcon::isSystemTrayAvailable()){tray.hideToTray();require(!window.isVisible(),"the button hides the window");tray.restore();require(window.isVisible(),"the icon brings it back");}
    else require(!tray.hideButton()->isEnabled(),"without a notification area the button cannot lose the window");
    std::printf("PASS tray: hide button, live card values, no-sample safety\n");
    return 0;
}
