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
    accrual = fragment("pgn/audit_settlement_state.h",
                       "inline std::optional<CAmount> QuoteCumulativeAuditAccrual(", "\n}\n}")
    native_cutoff = fragment("pgn/native_audit_settlement.h", "uint64_t cutoff_golds=before->epochs->golds/",
                             "}else if(!before->audit_settlement->active")
    rpc_cutoff = fragment("rpc/pgn_native.cpp", "const uint64_t cutoff = cursor ? cursor->golds",
                          "const int32_t through =")
    source = SOURCE.replace("/* HOURLY */", header).replace("/* ACCRUAL */", accrual + "\n}")
    source = source.replace("/* NATIVE */", native_cutoff + "}").replace("/* RPC */", rpc_cutoff)
    active = fragment("pgn/candidate_block_science.cpp", "bool NativeGoldFollowupsActive(",
                      "std::optional<NativeCandidateReservation> ReadAuditedGoldFollowup")
    archive = fragment("pgn/native_report_audit.h", "inline bool NativeArchiveFreeGold(",
                       "bool ApplyNativeArchiveFreeGoldAudits(")
    is_hex = fragment("util/strencodings.cpp", "bool IsHex(std::string_view str)", "\n}\n")
    source = source.replace("/* ACTIVATION */", is_hex + "\n}\n" + archive + active)
    headers = [native.CORE / "pgn" / n for n in ("gold_epoch_policy.h", "hourly_gold_target.h",
                                                   "hourly_target_quote.h", "currency_constants.h")]
    return probe("incident_payment_and_difficulty", source, headers,
                 extra=[native.CORE / n for n in ("arith_uint256.cpp", "uint256.cpp", "crypto/hex_base.cpp")])


SOURCE = r"""
#include <pgn/gold_epoch_policy.h>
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
    const CBlockIndex* GetAncestor(int h) const { return this-(nHeight-h); }
};
/* HOURLY */
// The fixtures use a public Gold genesis, no explicit deployment, no Dec 5 override.
struct Deployment {uint256 chain; int first_height;};
struct NativeBlockScienceBudget {std::optional<Deployment> gold_followups;};
bool UsesGoldTestnet(const uint256&) { return true; }
namespace compact_gold_audit { bool IsGoldTestnetDecember5Genesis(const uint256&) { return false; } }
/* ACTIVATION */
/* ACCRUAL */
struct Epochs {uint64_t golds;};
struct Done {uint64_t completed_golds; int completed_height; bool active;};
struct Snapshot {const Epochs* epochs; const Done* audit_settlement; uint256 tip;};
struct Step {const Snapshot* before; Snapshot after; bool Valid() const {return true;}};
struct View {
    const Snapshot* rows;
    auto GetPgnIssuanceForward(const uint256& hash) const {
        const auto h=hash.GetUint64(0);
        return std::optional{Step{rows+h-1,rows[h]}};
    }
};
const GoldEpochDefinition definition{1000,10,171*COIN,0,0,0,125*COIN,COIN,28U*65536U};
struct Policy {auto Epochs() const {return &definition;}} policy;
std::optional<uint64_t> weekly(const CBlockIndex& parent, const Snapshot* before, const View& view){
    const int64_t pay_seconds=604800;
    /* NATIVE */
    return cutoff_golds;
}
uint64_t projection(const Snapshot* money) {
    const Epochs* cursor = nullptr;
    /* RPC */
    return cutoff;
}
void payouts() {
    // MTP immediately before and at Monday 00:00. 13 Golds before closure, one after.
    const int64_t monday=345600+604800*2800LL;
    Done done{0,0,false};
    std::array<CBlockIndex,15> blocks{};
    Snapshot rows[15];
    Epochs epochs[15];
    for(int h=0;h<=14;++h) {
        blocks[h]={h,monday-14+h,h? &blocks[h-1]:nullptr};
        epochs[h]={uint64_t(h)};
        rows[h]={&epochs[h],&done,blocks[h].GetBlockHash()};
    }
    const View view{rows};
    for(int h:{13,14}) {
        auto actual=weekly(blocks[h],&rows[h],view).value();
        std::cout<<"close"<<h<<" "<<projection(&rows[h])<<" "<<actual<<"\n";
    }
    const auto cutoff=weekly(blocks[14],rows+14,view).value();
    const auto pot=QuoteCumulativeAuditAccrual(definition,cutoff).value();
    std::cout<<"pot "<<pot;
    for(int first:{0,3,6}) {
        auto page=SplitAuditPotPage(pot,7,first,std::min(3,7-first)).value();
        for(auto amount:page) std::cout<<" "<<amount;
    }
    done={cutoff,13,false};
    const auto replay=weekly(blocks[14],rows+14,view).value();
    std::cout<<"\nreplay "<<*QuoteCumulativeAuditAccrual(definition,replay)-pot;
    // Disconnect Monday and undo its cursor, then replay on the replacement branch.
    done={0,0,false};
    std::cout<<" "<<weekly(blocks[13],rows+13,view).value()
             <<" "<<weekly(blocks[14],rows+14,view).value()<<"\n";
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
    }).value();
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
