// Copyright (c) 2026 The PGN developers. MIT.
#pragma once
#include <algorithm>
#include <cstdint>
#include <iterator>
#include <stdexcept>
#include <vector>

namespace pgn::core::network_display {
// Keep the current ten-minute reading common to the day and week views.
// The first historical point covers the window ending there, too.
inline bool SharedWindow(unsigned limit,int64_t span,int64_t window){
    return limit>2&&window>600&&window==(span+limit-2)/(limit-1);
}
inline std::vector<int64_t> Times(int64_t start,int64_t now,unsigned limit,int64_t span,int64_t window){
    const int64_t step=std::max(int64_t(1),(now-start+limit-2)/(limit-1));
    std::vector<int64_t> times;
    if(SharedWindow(limit,span,window)&&step>600){
        for(int64_t t=now-600;t>=start&&times.size()+1<limit;t-=window)times.push_back(t);
        std::reverse(times.begin(),times.end());
    }else{
        for(int64_t t=((start+step-1)/step)*step;t<now;t+=step)times.push_back(t);
        if(times.size()>=limit)times.erase(times.begin());
    }
    times.push_back(now);
    return times;
}

template<typename Count>
class Rates {
public:
    struct Sample {Count reported{},audited{};int64_t seconds{};};
private:
    struct Totals {
        Count reported{},audited{};
        void Add(const Count& n,bool qualified){reported+=n;if(qualified)audited+=n;}
    };
    struct Edge {
        int64_t time;
        size_t sample;
        bool end;
        int32_t first{},last{};
        int64_t elapsed{},duration{};
        Totals previous{},batch{};
    };
    std::vector<Edge> edges;
    std::vector<Sample> samples;
public:
    // Preserve the V1 MTP grid and identities. Match sample age relative to the
    // tip on the header clock, where the work between two blocks is observed.
    template<typename Index>
    Rates(const Index& tip,int64_t origin,const std::vector<int64_t>& times,int64_t window,int64_t span,unsigned limit)
        :samples(times.size()){
        const int64_t tip_time=tip.GetBlockTime();
        const bool shared=SharedWindow(limit,span,window);
        for(size_t i=0;i<times.size();++i){
            const auto end=tip_time-(times.back()-times[i]);
            const auto width=shared&&(i+1==times.size()||times.size()==1||times[1]-times[0]<=600)?int64_t(600):window;
            const auto begin=std::max(origin,end-width);
            if(end<=begin)continue;
            samples[i].seconds=end-begin;
            edges.push_back({begin,i,false});
            edges.push_back({end,i,true});
        }
        std::sort(edges.begin(),edges.end(),[](const Edge& a,const Edge& b){return a.time<b.time;});
        // Read ancestry once, folding equal or reversed dates into one closed
        // interval at the most recent date. Empty blocks still delimit work.
        auto n=edges.size();
        auto last=tip.nHeight;
        int64_t until=tip_time;
        for(const auto* block=&tip;n&&block->nHeight>0;block=block->pprev){
            if(!block->pprev)throw std::runtime_error("Metrics ancestry unavailable");
            const int64_t from=block->pprev->GetBlockTime();
            if(from>=until)continue;
            while(n&&edges[n-1].time>=from){
                auto& edge=edges[--n];
                edge.first=block->nHeight;edge.last=last;
                edge.elapsed=edge.time-from;edge.duration=until-from;
            }
            until=from;last=block->nHeight-1;
        }
        if(n)throw std::runtime_error("Metrics time coverage unavailable");
    }

    // One insertion per ledger report. Only the last edge of a group needs
    // its partial batch. All later intervals include the full amount.
    void Add(int32_t height,const Count& positions,bool qualified){
        auto it=std::upper_bound(edges.begin(),edges.end(),height,
            [](int32_t h,const Edge& edge){return h<edge.first;});
        if(it!=edges.end())it->previous.Add(positions,qualified);
        if(it!=edges.begin()){
            auto& here=*std::prev(it);
            if(height<=here.last)here.batch.Add(positions,qualified);
        }
    }

    std::vector<Sample> Finish() const{
        auto result=samples;
        Totals prefix;
        size_t tail=0;
        for(size_t i=0;i<edges.size();++i){
            const auto& edge=edges[i];
            tail=std::max(tail,i);
            while(tail+1<edges.size()&&edges[tail+1].first==edge.first)++tail;
            const auto& batch=edges[tail].batch;
            prefix.reported+=edge.previous.reported;prefix.audited+=edge.previous.audited;
            const Count part=batch.reported*edge.elapsed/edge.duration;
            // Allocate qualified positions inside the integer reported prefix.
            // Independent rounding can otherwise make an audited-only second.
            const Count qualified=batch.reported==0?Count{}:Count(part*batch.audited/batch.reported);
            auto& out=result[edge.sample];
            const Count reported=prefix.reported+part,audited=prefix.audited+qualified;
            if(edge.end){out.reported=reported-out.reported;out.audited=audited-out.audited;}
            else{out.reported=reported;out.audited=audited;}
        }
        return result;
    }
};
}
