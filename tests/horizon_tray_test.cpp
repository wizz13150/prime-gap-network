// Horizon beside the clock: the hide button, the live card and its values (Alex, 21 Dec 2026, task 30).
#include "ui/horizon_tray.h"
#include <QMainWindow>
#include <cstdio>
#include <cstdlib>

static void require(bool ok,const char* what){if(!ok){std::printf("FAIL %s\n",what);std::exit(1);}}

int main(int argc,char** argv){
    QApplication app(argc,argv);
    QMainWindow window;window.resize(800,500);window.show();
    int samples=0;double rate=1234567;
    pgn::ui::HorizonTray tray(&window,[&]{++samples;return QJsonObject{
        {"mining_control",QJsonObject{{"desired_on",true}}},
        {"ticket",QJsonObject{{"phase","Searching"},{"ticket_number",2412},{"average_rate",rate}}},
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
    for(const auto& row:s.rows){ticket|=row.label=="Ticket"&&row.value=="#2,412";speed|=row.label=="Speed"&&row.value=="1.23M/s";height|=row.label=="Chain height"&&row.value=="536";}
    require(ticket&&speed&&height,"ticket, speed and height read in the card");
    require(s.loads==QList<int>{97},"the card shows the card's load");
    require(pgn::ui::trayCardState(QJsonObject{}).status=="PAUSED","no sample reads PAUSED, never a crash");
    if(argc>1)card->grab().save(QString(argv[1])+"/tray-card.png");
    if(QSystemTrayIcon::isSystemTrayAvailable()){tray.hideToTray();require(!window.isVisible(),"the button hides the window");tray.restore();require(window.isVisible(),"the icon brings it back");}
    else require(!tray.hideButton()->isEnabled(),"without a notification area the button cannot lose the window");
    std::printf("PASS tray: hide button, live card values, no-sample safety\n");
    return 0;
}
