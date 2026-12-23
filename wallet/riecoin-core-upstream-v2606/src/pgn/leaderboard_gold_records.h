// Copyright (c) 2026 The PGN developers. MIT.
// What one accepted Gold block tells the leaderboard, read once. Projection only: never consensus or admission.
#pragma once
#include <pgn/leaderboard_rosettes.h>
#include <script/script.h>
#include <uint256.h>
#include <cstdint>
#include <map>
#include <memory>
#include <utility>
#include <vector>

namespace pgn::core {
struct LeaderboardGoldRecord {
    CScript owner;
    int32_t identity_height{};
    uint64_t gap{};
    LeaderboardGapMerit merit;
    uint8_t tier{};
    MeritDecision q{MeritDecision::Below};
};
using LeaderboardBlockRecords = std::shared_ptr<const std::vector<LeaderboardGoldRecord>>;

// A block hash fixes its ancestors, so its records never change. Each calendar
// period used to work out the exact logarithms of the whole chain again
// (node of 23 Dec 2026, 00:28: every HTTP worker waiting for them); now a
// period only adds up records. Used by the single builder alone, bounded to
// one month of blocks: an older block is simply read again.
class LeaderboardGoldRecordCache {
    std::map<int32_t,std::pair<uint256,LeaderboardBlockRecords>> blocks_;
public:
    static constexpr size_t MaximumBlocks = 4608;
    LeaderboardBlockRecords Find(int32_t height,const uint256& hash)const{
        const auto found=blocks_.find(height);
        return found!=blocks_.end()&&found->second.first==hash?found->second.second:nullptr;
    }
    void Keep(int32_t height,const uint256& hash,LeaderboardBlockRecords records){
        blocks_.insert_or_assign(height,std::pair{hash,std::move(records)});
        while(blocks_.size()>MaximumBlocks)blocks_.erase(blocks_.begin());
    }
    size_t Size()const{return blocks_.size();}
    template<class Visit> void ForEach(Visit&& visit)const{for(const auto& [height,block]:blocks_)visit(height,block.first,*block.second);}
};
} // namespace pgn::core
