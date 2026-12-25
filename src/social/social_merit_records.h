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

// One Gold that took the record of its period, and the merit it had to beat; below zero for the first of the period.
struct MeritStep { ChainGold gold;double before{-1}; };
struct MeritPeriod {
    Window window{};
    qint64 start{};
    std::optional<qint64> end;
    std::optional<ChainGold> holder,previous;
    QVector<MeritStep> steps;    // oldest first, ends with the holder
    QVector<ChainGold> others;   // the Golds of a short period that took no record
};

inline bool knownMerit(const ChainGold& gold){
    return gold.height>0&&gold.time>0&&!gold.block.isEmpty()&&!gold.owner.isEmpty()&&std::isfinite(gold.merit)&&gold.merit>=0;
}

// The input is one canonical read. Short periods get every Gold in their window;
// the bounded all-time stream carries the canonical merit that preceded each row.
inline std::array<MeritPeriod,3> meritPeriods(const QVector<ChainGold>& golds,qint64 now){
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
            // The all-time read is bounded: the store says what each Gold it returned had to beat.
            const bool whole=period.window==Window::AllTime;
            const double before=whole&&gold.judged?(std::isfinite(gold.best)?gold.best:-1):period.holder?period.holder->merit:-1;
            if(gold.merit>before)period.steps.append({gold,before});
            else if(!whole)period.others.append(gold);
            if(!period.holder||gold.merit>period.holder->merit)period.holder=gold;
        }
        if(period.steps.size()>MeritHistoryLimit)period.steps.remove(0,period.steps.size()-MeritHistoryLimit);
    }
    return periods;
}
} // namespace pgn::social