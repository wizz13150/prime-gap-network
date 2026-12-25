#include "social/social_merit_records.h"
#include <iostream>

using namespace pgn::social;

int main(){
    const auto require=[](bool pass,const char* description){
        if(!pass){std::cerr<<description<<'\n';std::exit(1);}
    };
    const auto monday=QDateTime(QDate(2026,12,28),QTime(0,0),QTimeZone::utc()).toSecsSinceEpoch();
    const auto gold=[](int height,qint64 timestamp,double merit,double best,QString block={}){
        ChainGold value;
        value.height=height;value.time=timestamp;value.owner="miner";value.merit=merit;value.best=best;value.judged=true;
        value.block=block.isEmpty()?QString::number(height):block;
        return value;
    };
    const QVector<ChainGold> prefix{gold(1,monday-86401,35,-1),gold(2,monday-1,36,35)};
    auto periods=meritPeriods(prefix,monday,{});
    require(periods[0].cards.size()==1&&periods[0].holder->height==2,"all-time champion and strict improvement");
    require(periods[1].start==monday&&periods[2].start==monday,"UTC Monday rollover");
    require(!periods[1].holder&&periods[1].previous->height==2&&!periods[2].holder&&periods[2].previous->height==2,
            "empty periods retain previous champions");

    auto chain=prefix;
    chain<<gold(3,monday+10,25,36)<<gold(4,monday+9,27,36)<<gold(5,monday+10,27,36);
    chain<<gold(6,monday+86400,24,36)<<gold(7,monday+86401,26,36)<<gold(8,monday+86401,28,36,"0");
    periods=meritPeriods(chain,monday+86402,{});
    require(periods[0].holder->height==2&&periods[0].cards.size()==1,"local records do not change global record");
    require(periods[1].cards.size()==2&&periods[1].cards.first().lastActivityHeight==4&&periods[1].holder->height==8,
            "week follows chain order and suppresses ties");
    require(periods[2].cards.size()==2&&periods[2].cards.first().lastActivityHeight==7&&periods[2].previous->height==4,
            "day resets its baseline at midnight UTC");
    TimelineInput thread;
    thread.cards=periods[2].cards;
    thread.meritWindow=Window::Day;
    const auto rows=timeline(thread);
    require(rows.size()==2&&rows[0].cardHeight==7&&rows[1].cardHeight==8,"equal-time records follow height");
    require(rows[0].recordWindow==Window::Day,"Today cards carry the daily record period to the renderer");

    const auto orphan=periods[2].cards.last().id;
    chain.last()=gold(8,monday+86401,25,36,"replacement");
    periods=meritPeriods(chain,monday+86402,{});
    require(periods[2].cards.size()==1&&periods[2].cards.last().id!=orphan&&periods[2].holder->height==7,
            "reorganisation drops an orphan card");
    require(periods[1].holder->height==4&&periods[1].cards.size()==1,"reorganisation restores week champion");
    return 0;
}
