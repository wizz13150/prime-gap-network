// Copyright (c) 2026 The PGN developers. MIT.
// RPC-only immutable history anchor/cache. Never used by consensus/admission.
#pragma once
#include <pgn/native_leaderboard.h>
#include <chain.h>
#include <coins.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <functional>
#include <memory>
#include <mutex>
#include <vector>

namespace pgn::core {
// Capture actual authenticated state while locked. This is deliberately NOT
// a UTXO/fact registry snapshot: it provides only the head needed to verify
// immutable archived coinbase proofs against their real captured block index.
// A fact is read in the live registry, under cs_main: since tickets keep the difficulty of their start, the audits of
// a block are counted from where each ticket was placed. Without it, the blocks that an earlier run of this node had
// accepted after the kept projection could not be read, and the leaderboard stayed an error after a restart. A fact
// never changes on its branch, and the reader refuses one that was placed outside the branch of the anchor.
class LeaderboardHistoryAnchorView final : public CoinsViewEmpty {
public:
    using FactReader = std::function<std::optional<FactClaim>(const uint256&)>;
private:
    const FactHead head_;
    const FactReader facts_;
    LeaderboardHistoryAnchorView(FactHead head,FactReader facts):head_(std::move(head)),facts_(std::move(facts)){}
public:
    static std::unique_ptr<LeaderboardHistoryAnchorView> Capture(const CCoinsView& view,const CBlockIndex& anchor,FactReader facts){
        AssertLockHeld(cs_main);
        const auto head=view.GetPgnFactHead();
        if(!head||!head->Valid()||head->tip!=anchor.GetBlockHash()||view.GetBestBlock()!=head->tip||!anchor.IsValid(BLOCK_VALID_SCRIPTS))
            throw std::runtime_error("Authenticated leaderboard anchor capture failed");
        return std::unique_ptr<LeaderboardHistoryAnchorView>(new LeaderboardHistoryAnchorView(*head,std::move(facts)));
    }
    uint256 GetBestBlock()const override{return head_.tip;}
    std::optional<FactHead> GetPgnFactHead()const override{return head_;}
    std::optional<FactClaim> GetPgnFact(const uint256& fact)const override{AssertLockHeld(cs_main);return facts_(fact);}
    void BatchWrite(CoinsViewCacheCursor&,const uint256&)override{throw std::logic_error("Leaderboard history anchor is read-only");}
};
inline bool LeaderboardAnchorCanonical(const NativeLeaderboardSnapshot& snapshot,const CChain& active){
    AssertLockHeld(cs_main);
    const auto* block=active[snapshot.height];
    return block&&block->GetBlockHash()==snapshot.tip;
}
class LeaderboardSnapshotCache {
    std::mutex mutex_;
    std::vector<std::shared_ptr<const NativeLeaderboardSnapshot>> kept_; // newest first
    std::timed_mutex build_mutex_;
    std::atomic<int> waiting_{0};
    static bool Matches(const std::shared_ptr<const NativeLeaderboardSnapshot>& value,const void* state,const uint256& genesis,const CChain& active){
        return value&&value->chainstate==state&&value->genesis==genesis&&LeaderboardAnchorCanonical(*value,active);
    }
public:
    static constexpr int MaximumWaiters = 2;
    // One request builds. At most two others wait for it, for a bounded time;
    // the rest are answered at once, so a long build never holds the node's
    // HTTP workers (they all waited here on 23 Dec 2026). Empty = busy.
    std::unique_lock<std::timed_mutex> Builder(std::chrono::milliseconds patience){
        std::unique_lock builder(build_mutex_,std::try_to_lock);
        if(builder)return builder;
        if(waiting_.fetch_add(1)<MaximumWaiters)(void)builder.try_lock_for(patience);
        waiting_.fetch_sub(1);
        return builder;
    }
    std::shared_ptr<const NativeLeaderboardSnapshot> Get(const void* state,const uint256& tip,const uint256& genesis,const CChain& active,LeaderboardUTCWindow window={}){
        AssertLockHeld(cs_main);std::lock_guard guard(mutex_);
        for(const auto& value:kept_)if(Matches(value,state,genesis,active)&&value->tip==tip&&value->window==window)return value;
        return {};
    }
    // The newest canonical projection of this window, or else the newest of
    // any window (its bindings still serve). At rest each of the five periods
    // keeps at most old+new, never an all-time catalogue: with two places for
    // all of them, five periods asked in turn rebuilt each other for ever.
    std::shared_ptr<const NativeLeaderboardSnapshot> BeginBuild(const void* state,const uint256& genesis,const CChain& active,LeaderboardUTCWindow window={}){
        AssertLockHeld(cs_main);std::lock_guard guard(mutex_);
        std::erase_if(kept_,[&](const auto& value){return !Matches(value,state,genesis,active);});
        const auto same=std::find_if(kept_.begin(),kept_.end(),[&](const auto& value){return value->window==window;});
        if(same==kept_.end())return kept_.empty()?nullptr:kept_.front();
        const auto keep=*same;
        std::erase_if(kept_,[&](const auto& value){return value!=keep&&value->window==window;});
        return keep;
    }
    void Publish(std::shared_ptr<const NativeLeaderboardSnapshot> value,const CChain& active){
        AssertLockHeld(cs_main);
        if(!LeaderboardAnchorCanonical(*value,active))throw std::runtime_error("Leaderboard snapshot reset: anchor was reorganized");
        std::lock_guard guard(mutex_);
        std::erase_if(kept_,[&](const auto& old){return !Matches(old,value->chainstate,value->genesis,active)||
            (old->tip==value->tip&&old->window==value->window);});
        kept_.insert(kept_.begin(),std::move(value));
        std::array<int,5> periods{};
        std::erase_if(kept_,[&](const auto& old){return ++periods[old->window.utc_start?1+size_t(old->window.period):0]>2;});
    }
};
} // namespace pgn::core
