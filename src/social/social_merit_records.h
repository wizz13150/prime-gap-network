#pragma once
#include "social/social_chain_gold.h"
#include "social/social_data.h"
#include "social/social_timeline.h"
#include <QTimeZone>
#include <algorithm>
#include <cmath>

namespace pgn::social {
inline constexpr std::array<Window,3> MeritWindows{Window::AllTime,Window::Week,Window::Day};
inline constexpr int MeritHistoryLimit=200;

inline QString meritPeriodLabel(Window window){
    if(window==Window::AllTime)return windowLabel(window);
    return windowLabel(window).section('(',0,0).trimmed();
}

struct MeritPeriod {
    Window window{};
    qint64 start{};
    std::optional<qint64> end;
    std::optional<ChainGold> holder,previous;
    QVector<ChainCard> cards;
};

inline bool knownMerit(const ChainGold& gold){
    return gold.height>0&&gold.time>0&&!gold.block.isEmpty()&&!gold.owner.isEmpty()&&std::isfinite(gold.merit)&&gold.merit>=0;
}

inline ChainCard meritRecord(const ChainGold& gold,double beaten,Window window,
                            const QHash<QString,QPair<QString,QString>>& names){
    const auto named=names.value(gold.owner);
    ChainCard card;
    card.kind=ChainCard::Kind::MeritRecord;
    card.id=QString("card:merit:%1:%2").arg(int(window)).arg(gold.block);
    card.title=QString("Merit record · %1").arg(meritPeriodLabel(window));
    card.minerId=gold.owner;
    card.minerName=named.second;
    card.time=QDateTime::fromSecsSinceEpoch(gold.time,QTimeZone::utc());
    card.lastActivityHeight=gold.height;
    card.gap=gold.gap;
    card.merit=qRound64(gold.merit*100);
    card.beaten=qRound64(beaten*100);
    card.text=QString("Reached merit %1 · was %2 · block %3").arg(gold.merit,0,'f',2).arg(beaten,0,'f',2).arg(gold.height);
    return card;
}

// The input is one canonical read. Short periods get every Gold in their window;
// the bounded all-time stream carries the canonical merit that preceded each row.
inline std::array<MeritPeriod,3> meritPeriods(const QVector<ChainGold>& golds,qint64 now,
                                             const QHash<QString,QPair<QString,QString>>& names={}){
    std::array<MeritPeriod,3> periods;
    for(size_t i=0;i<periods.size();++i){
        auto& period=periods[i];
        period.window=MeritWindows[i];
        period.start=leaderboardWindowStart(period.window,now);
        period.end=leaderboardWindowEnd(period.window,period.start);
        const auto previousStart=period.start>0?leaderboardWindowStart(period.window,period.start-1):0;
        for(const auto& gold:golds){
            if(!knownMerit(gold))continue;
            if(gold.time<period.start){
                if(gold.time>=previousStart&&(!period.previous||gold.merit>period.previous->merit))period.previous=gold;
                continue;
            }
            if(period.end&&gold.time>=*period.end)continue;
            const double before=period.window==Window::AllTime&&gold.judged?gold.best:period.holder?period.holder->merit:-1;
            if(before>=0&&std::isfinite(before)&&gold.merit>before)
                period.cards.append(meritRecord(gold,before,period.window,names));
            if(!period.holder||gold.merit>period.holder->merit)period.holder=gold;
        }
        if(period.cards.size()>MeritHistoryLimit)period.cards.remove(0,period.cards.size()-MeritHistoryLimit);
    }
    return periods;
}
} // namespace pgn::social