"""Compile the real hourly target and payment arithmetic against an in-memory block index.

Core's RPC and native settlement entry points require the entire chainstate. Feed their
cutoff expressions verbatim to a tiny fixture. An upstream change of shape must fail
compilation or extraction outside expectedFailure, never silently keep an old formula.
"""
from functools import lru_cache
from incident_gold_probe import probe

import incident_native as native


def fragment(path, begin, end):
    text = (native.CORE / path).read_text(encoding="utf-8")
    start = text.index(begin)
    return text[start:text.index(end, start)]


@lru_cache(maxsize=1)
def observations():
    header = (native.CORE / "pgn/gold_hourly_target.h").read_text(encoding="utf-8")
    # Replace only the header defining CBlockIndex. Do not copy the target calculation.
    header = header.replace("#include <chain.h>", "").replace("#pragma once", "")
    native_cutoff = fragment("pgn/native_audit_settlement.h", "const auto pay_seconds=GoldChainRulesFor(",
                             "const auto page=ApplyAuditSettlementPageLazy(")
    rpc_window = fragment("rpc/pgn_native.cpp", "struct RpcAuditWindow ", "RPCMethod getpgnauditpaymentstate()")
    rpc_cutoff = fragment("rpc/pgn_native.cpp", "const auto& state = *money->audit_settlement;",
                          "UniValue out{UniValue::VOBJ};")
    header += fragment("pgn/native_audit_settlement.h", "constexpr int64_t AuditPayPeriod(", "inline std::optional<AuditSettlementPage> PrepareNative")
    source = SOURCE.replace("/* HOURLY */", header).replace("/* RPC WINDOW */", rpc_window)
    source = source.replace("/* NATIVE */", native_cutoff).replace("/* RPC */", rpc_cutoff)
    active = fragment("pgn/candidate_block_science.cpp", "bool NativeGoldFollowupsActive(",
                      "std::optional<NativeCandidateReservation> ReadAuditedGoldFollowup")
    archive = fragment("pgn/native_report_audit.h", "inline bool NativeArchiveFreeGold(",
                       "bool ApplyNativeArchiveFreeGoldAudits(")
    is_hex = fragment("util/strencodings.cpp", "bool IsHex(std::string_view str)", "\n}\n")
    source = source.replace("/* ACTIVATION */", is_hex + "\n}\n" + archive + active)
    headers = [native.CORE / "pgn" / n for n in ("gold_epoch_policy.h", "hourly_gold_target.h",
                                                   "hourly_target_quote.h", "currency_constants.h",
                                                   "audit_settlement_state.h", "gold_chain_rules.h")]
    return probe("incident_payment_and_difficulty", source, headers,
                 extra=[native.CORE / n for n in ("arith_uint256.cpp", "uint256.cpp", "crypto/hex_base.cpp")])


SOURCE = r"""
#include <pgn/gold_epoch_policy.h>
#include <pgn/audit_settlement_state.h>
#include <pgn/gold_chain_rules.h>
#include <iostream>
#include <array>
using namespace pgn::core;
#include <uint256.h>

struct CBlockIndex {
    int nHeight{};
    int64_t mtp{};
    const CBlockIndex* pprev{};
    int64_t GetBlockTime() const { return mtp; }
    int64_t GetMedianTimePast() const { return mtp; }
    uint256 GetBlockHash() const { return uint256(uint8_t(nHeight)); }
    const CBlockIndex* GetAncestor(int h) const { return h<0||h>nHeight ? nullptr : this-(nHeight-h); }
};
/* HOURLY */
// The fixtures use a public Gold genesis, no explicit deployment, no Dec 5 override.
struct Deployment {uint256 chain; int first_height;};
struct NativeBlockScienceBudget {std::optional<Deployment> gold_followups;};
bool UsesGoldTestnet(const uint256&) { return true; }
namespace compact_gold_audit { bool IsGoldTestnetDecember5Genesis(const uint256&) { return false; } }
/* ACTIVATION */
struct Epochs {uint64_t golds;};
struct Pools {CAmount audit;};
struct Snapshot {const Epochs* epochs; const AuditSettlementBalances* audit_settlement; uint256 tip; const Pools* pools;};
struct Step {const Snapshot* before; Snapshot after; bool Valid() const {return true;}};
struct CCoinsView {
    const Snapshot* rows;
    std::optional<Step> GetPgnIssuanceForward(const uint256& hash) const {
        const auto h=hash.GetUint64(0);
        if(!h || h>14) return {};
        return Step{rows+h-1,rows[h]};
    }
};
const GoldEpochDefinition definition{1000,10,171*COIN,0,0,0,125*COIN,COIN,28U*65536U};
struct Policy {
    uint256 chain;
    auto Epochs() const {return &definition;}
    const auto& Chain() const {return chain;}
};
const Policy weekly{*uint256::FromHex("61589578f155ffb8dd337592e76a11519a726e7154845296afd6a4e18180b37c")};
const Policy historic{*uint256::FromHex("093328ec9407c5dcc8ded42988d83b83e9bb20310c7bb9ede44045299e1ef0d5")};
struct NativeCutoff {uint64_t golds; int32_t height;};
std::optional<NativeCutoff> settlement(const CBlockIndex& parent, const Snapshot* before,
                                      const CCoinsView& view, const Policy& policy=weekly){
    /* NATIVE */
    return NativeCutoff{cutoff_golds,cutoff_height};
}
/* RPC WINDOW */
constexpr int RPC_MISC_ERROR=-1;
struct JSONRPCError {int code; const char* message;};
struct Projection {uint64_t golds; int32_t height; CAmount pot;};
Projection projection(const CBlockIndex& tip, const Snapshot* money, const CCoinsView& coins,
                      const Policy& selected=weekly) {
    struct {const Policy* policy;} policy{&selected};
    /* RPC */
    return {cutoff,through,pot};
}
void payouts() {
    // MTP immediately before and at Monday 00:00. 13 Golds before closure, one after.
    const int64_t monday=345600+604800*2800LL;
    AuditSettlementBalances done{};
    done.grouped=true;
    Pools pools{QuoteCumulativeAuditAccrual(definition,14).value()};
    std::array<CBlockIndex,15> blocks{};
    Snapshot rows[15];
    Epochs epochs[15];
    for(int h=0;h<=14;++h) {
        blocks[h]={h,monday-14+h,h? &blocks[h-1]:nullptr};
        epochs[h]={uint64_t(h)};
        rows[h]={&epochs[h],&done,blocks[h].GetBlockHash(),&pools};
    }
    const CCoinsView view{rows};
    const auto rpc=[&](int h){return projection(blocks[h],rows+h,view);};
    const auto native=[&](int h){return settlement(blocks[h],rows+h,view).value();};
    for(int h:{13,14}) {
        const auto actual=native(h);
        const auto projected=rpc(h);
        std::cout<<"close"<<h<<" "<<projected.golds<<" "<<actual.golds<<" "
                 <<projected.height<<" "<<actual.height<<" "<<projected.pot<<"\n";
    }
    const auto cutoff=native(14).golds;
    const auto pot=QuoteCumulativeAuditAccrual(definition,cutoff).value();
    std::cout<<"pot "<<pot;
    for(int first:{0,3,6}) {
        auto page=SplitAuditPotPage(pot,7,first,std::min(3,7-first)).value();
        for(auto amount:page) std::cout<<" "<<amount;
    }
    done={cutoff,13,pot,{},true};
    const auto replay=native(14).golds;
    std::cout<<"\nreplay "<<*QuoteCumulativeAuditAccrual(definition,replay)-pot;
    // Disconnect Monday and undo its cursor, then replay on the replacement branch.
    const auto paid=rpc(14);
    done={0,0,0,{},true};
    std::cout<<" "<<native(13).golds<<" "<<native(14).golds<<"\n";
    std::cout<<"rpc_replay "<<paid.pot<<" "<<rpc(13).golds<<" "<<rpc(14).golds<<"\n";
    done={cutoff,13,0,{},true}; // Closed without recipients, the reserve must wait.
    const auto waiting=rpc(14);
    std::cout<<"waiting "<<waiting.golds<<" "<<waiting.height<<" "<<waiting.pot<<"\n";
    // On another branch, the first five Golds closed a week earlier.
    for(int h=0;h<=5;++h) blocks[h].mtp-=604800;
    const auto retained=QuoteCumulativeAuditAccrual(definition,5).value();
    done={5,5,retained,{},true};
    pools.audit-=retained;
    const auto next=rpc(14);
    std::cout<<"next "<<next.golds<<" "<<native(14).golds<<" "<<next.pot<<"\n";
    pools.audit+=retained;
    done={0,0,0,{},true};
    const auto old=projection(blocks[14],rows+14,view,historic);
    std::cout<<"historic "<<old.golds<<" "<<settlement(blocks[14],rows+14,view,historic)->golds
             <<" "<<old.height<<" "<<old.pot<<"\n";
    const auto rejected=[&]{
        try { rpc(14); return false; } catch(const JSONRPCError&) { return true; }
    };
    // Blocks 8 and 13 carry no Gold. Sunday's last Gold is #11 at height 12.
    for(int h=8;h<=14;++h) epochs[h].golds-=h<13 ? 1 : 2;
    pools.audit=QuoteCumulativeAuditAccrual(definition,12).value();
    const auto gap=rpc(14);
    std::cout<<"gap "<<gap.golds<<" "<<native(14).golds<<" "<<gap.height<<" "
             <<native(14).height<<" "<<gap.pot<<"\n";
    rows[13].tip=uint256(99);
    std::cout<<"bad_history "<<rejected()<<" "<<!settlement(blocks[14],rows+14,view)<<"\n";
    // A continuation is anchored at its own Gold, even across a later Monday.
    done.active=AuditSettlementActive{5,7,3,5,blocks[5].GetBlockHash(),uint256(7),retained,retained/2};
    const auto active=rpc(14);
    done.active->cutoff=uint256(99);
    std::cout<<"active "<<active.golds<<" "<<active.height<<" "<<active.pot<<" "<<rejected()<<"\n";
}
void target(const char* label, std::array<uint64_t,6> counts) {
    using namespace pgn::core::hourly_gold;
    std::array<CBlockIndex,9> blocks{};
    const auto hour=36000;
    for(int h=1;h<=7;++h) blocks[h]={h,hour-Lead-(7-h)*Ten,&blocks[h-1]};
    blocks[8]={8,hour,&blocks[7]};
    int calls=0;
    uint64_t total=0;
    auto result=Quote(blocks[8],55U*32768U,64U*65536U,[&](const CBlockIndex& b) {
        const auto count=counts.at(b.nHeight-2);
        total+=count;
        ++calls;
        return count;
    }, false).value();
    std::cout<<label<<" "<<calls<<" "<<total<<" "<<result.target_tenths<<" "<<result.header_q16<<"\n";
}
int main(){
    const CBlockIndex parent{72,0,nullptr};
    const auto genesis=*uint256::FromHex("093328ec9407c5dcc8ded42988d83b83e9bb20310c7bb9ede44045299e1ef0d5");
    std::cout<<"followups "<<NativeGoldFollowupsActive(genesis,parent,{})
             <<" "<<NativeGoldFollowupsActive(uint256(1),parent,{})<<"\n";
    payouts();
    target("spread",{7,7,7,7,7,7});
    target("early",{12,30,0,0,0,0});
    target("late",{0,0,0,0,12,30});
}
"""
