// Copyright (c) 2026 The PGN developers
// MIT. Own verified-science monetary planning; NOT runtime payout activation.
#pragma once
#include <pgn/native_zero_issuance.h>
#include <consensus/merkle.h>
#include <pgn/candidate_block_science.h>
#include <pgn/native_certified_audit_settlement.h>
#include <pgn/gold_rosette_issuance.h>
namespace pgn::core {
class NativeScienceMonetaryPlan {
    uint256 m_block;
    IssuanceHistoryStep m_forward;
    ChainMonetaryPolicy m_policy;
    CScript m_recipient;
    CAmount m_gross,m_winner;
    AuditSettlementPage m_audit;
    std::optional<int32_t> m_due_height;
    NativeScienceMonetaryPlan(uint256 block,IssuanceHistoryStep forward,ChainMonetaryPolicy policy,
        CScript recipient,CAmount gross,CAmount winner,AuditSettlementPage audit,std::optional<int32_t> due_height):m_block(block),m_forward(std::move(forward)),
        m_policy(std::move(policy)),m_recipient(std::move(recipient)),m_gross(gross),m_winner(winner),m_audit(std::move(audit)),m_due_height(due_height){}
    friend std::optional<NativeScienceMonetaryPlan> PrepareNativeScienceMonetaryPlan(
        const CCoinsView&,const CBlockIndex&,const CBlock&,const VerifiedNativeBlockScience&,const ChainMonetaryPolicy&,const NativeAuditSettlementContext*);
public:
    const uint256& Block()const{return m_block;}
    const IssuanceHistoryStep& Forward()const{return m_forward;}
    const ChainMonetaryPolicy& Policy()const{return m_policy;}
    const CScript& Recipient()const{return m_recipient;}
    const AuditSettlementPage& Audit()const{return m_audit;}
    std::optional<int32_t> DueHeight()const{return m_due_height;}
    CAmount Gross()const{return m_gross;}CAmount WinnerSubsidy()const{return m_winner;}
};
inline std::optional<NativeScienceMonetaryPlan> PrepareNativeScienceMonetaryPlan(
    const CCoinsView& view,const CBlockIndex& parent,const CBlock& block,const VerifiedNativeBlockScience& science,const ChainMonetaryPolicy& policy,const NativeAuditSettlementContext* context=nullptr){
    if(!NativeMonetaryPolicyOnBranch(view,parent,policy)||block.hashPrevBlock!=parent.GetBlockHash()||
       science.Block()!=block.GetHash()||BlockMerkleRoot(block)!=block.hashMerkleRoot)return {};
    const auto& reservation=science.Science().Science().Reservation();
    const auto& reward=reservation.RewardScript();
    const auto& owner=science.Science().Science().Science().OwnerProof();
    if(reservation.Parent()!=parent.GetBlockHash()||owner.Context().chain!=policy.Chain()||
       reward.empty()||reward.IsUnspendable())return {};
    const auto before=view.GetPgnIssuanceState();
    if(!before||!before->Valid()||before->tip!=parent.GetBlockHash()||!before->partition||!before->pools||before->partition->policy!=policy.Id()||
       before->partition->ordinary_cap!=policy.Definition().ordinary_cap)return {};
    const auto total=IssuanceBudgetState::Create(before->cap,before->minted,before->promised);
    const auto ordinary=IssuanceBudgetState::Create(before->partition->ordinary_cap,before->partition->ordinary_minted,before->partition->ordinary_promised);
    if(!total||!ordinary)return {};
    CAmount gross{};std::optional<SubsidyDistributionQuote> split;
    std::optional<GoldEpochBalances> epochs=before->epochs;
    if(policy.Epochs()){
        if(!epochs){
            // A pre-epoch zero-issuance testnet can migrate only with its exact
            // authenticated empty scientific history, not an inferred zero.
            if(before->minted||before->promised||before->pools->near_miss||before->pools->audit)return {};
            for(auto* index=&parent;index&&index->nHeight>0;index=index->pprev){
                const auto step=view.GetPgnFactForward(index->GetBlockHash());
                if(!step||!step->Valid()||!index->pprev||step->before!=std::optional{FactHead{policy.Chain(),index->pprev->GetBlockHash()}}||
                   step->after!=FactHead{policy.Chain(),index->GetBlockHash()}||!step->changes.empty())return {};
            }
            epochs=GoldEpochBalances{};
        }
        if(epochs->golds==std::numeric_limits<uint64_t>::max())return {};
        const auto grant=QuoteGoldEpoch(*policy.Epochs(),epochs->golds);if(!grant)return {};
        gross=grant->gold+grant->silver+grant->bronze+grant->red+grant->audit;
        split=SubsidyDistributionQuote{grant->gold,grant->silver+grant->bronze+grant->red,grant->audit};
        epochs->silver+=grant->silver;epochs->bronze+=grant->bronze;epochs->red+=grant->red;
        ++epochs->golds;epochs->last_gold_height=parent.nHeight+1;
    }else{
        const auto quote=QuoteIssuedSupplyLinearSubsidy(policy.Definition().curve,*total,*ordinary);if(!quote)return {};
        gross=quote->maximum_unpromised_grant;split=QuoteSubsidyDistribution(gross,policy.Definition());
    }
    if(!split)return {};
    const auto total_reserved=total->Reserve(gross),ordinary_reserved=ordinary->Reserve(gross);
    if(!total_reserved||!ordinary_reserved)return {};
    const auto total_after=total_reserved->MintReserved(split->winner),ordinary_after=ordinary_reserved->MintReserved(split->winner);
    if(!total_after||!ordinary_after)return {};
    auto after=*before;after.epochs=epochs;after.tip=block.GetHash();after.minted=total_after->CumulativeMinted();after.promised=total_after->Promised();
    after.partition->ordinary_minted=ordinary_after->CumulativeMinted();after.partition->ordinary_promised=ordinary_after->Promised();
    after.pools->near_miss+=split->near_miss;after.pools->audit+=split->audit;
    auto audit=certified_audit_settlement::Prepare(view,parent,block,policy,context,after);if(!audit)return {};
    if (const auto claims= science.RosettePayout(); !claims.empty()) {
        const auto payout=ApplyGoldRosettePayout(after,claims);
        if (!payout) return {};
        for (const auto& [script,amount] : payout->payments) audit->outputs.emplace_back(amount,script);
    }
    CAmount exceptional{};
    if (const auto* epochs_policy=policy.Epochs() ? &*policy.Epochs() : nullptr) {
        const auto merit=science.GoldWinnerMerit(epochs_policy->exceptional_target_q16);
        if (merit==MeritDecision::Indeterminate) return {};
        if (merit==MeritDecision::Meets) {
            const auto& partition=*after.partition;
            const auto reserve=IssuanceBudgetState::Create(policy.Definition().exceptional_cap,
                partition.exceptional_minted,partition.exceptional_promised);
            if (!reserve) return {};
            // At exhaustion the exact bonus stops, while ordinary Gold remains valid.
            if (const auto paid=reserve->MintUnreserved(epochs_policy->exceptional)) {
                exceptional=epochs_policy->exceptional;
                after.partition->exceptional_minted=paid->CumulativeMinted();
                after.minted+=exceptional;
            }
        }
    }
    IssuanceHistoryStep forward{IssuanceDirection::Forward,IssuanceCommit{before,after}};
    if(!forward.Valid()||after.minted-before->minted+after.promised-before->promised!=gross+exceptional)return {};
    return NativeScienceMonetaryPlan{block.GetHash(),forward,policy,reward,gross+exceptional,split->winner+exceptional,*audit,science.DueHeight()};
}
// The one coinbase of a block that pays a due Gold: every node builds these same bytes, so nobody has to sign them.
inline CMutableTransaction DuePaymentCoinbase(const NativeScienceMonetaryPlan& plan,const CScript& envelope){
    CMutableTransaction coinbase;coinbase.vin.resize(1);coinbase.vin[0].prevout.SetNull();
    coinbase.vin[0].scriptSig=CScript{}<<*plan.DueHeight()<<OP_0;
    coinbase.vin[0].scriptWitness.stack={Bytes(32,0)};
    coinbase.vout.emplace_back(0,envelope);
    coinbase.vout.emplace_back(plan.WinnerSubsidy(),plan.Recipient());
    coinbase.vout.insert(coinbase.vout.end(),plan.Audit().outputs.begin(),plan.Audit().outputs.end());
    if(plan.Audit().receipt)coinbase.vout.emplace_back(0,*plan.Audit().receipt);
    // Core's commitment to a block without another transaction: a null witness root and a null nonce.
    const auto commitment=(HashWriter{}<<uint256{}<<uint256{}).GetHash();
    Bytes output{0xaa,0x21,0xa9,0xed};output.insert(output.end(),commitment.begin(),commitment.end());
    coinbase.vout.emplace_back(0,CScript{}<<OP_RETURN<<output);
    return coinbase;
}
// actual_fees MUST come only from maintained native CheckTxInputs, never an RPC,
// block sender or this arithmetic object. This check alone never writes coins.
inline bool VerifyNativeScienceCoinbase(const NativeScienceMonetaryPlan& plan,const CBlock& block,CAmount actual_fees){
    if(block.GetHash()!=plan.Block()||BlockMerkleRoot(block)!=block.hashMerkleRoot||block.vtx.empty()||!block.vtx.front()||!block.vtx.front()->IsCoinBase())return false;
    if(plan.DueHeight()&&(block.vtx.size()!=1||actual_fees!=0||block.vtx.front()->GetWitnessHash()!=
       CTransaction{DuePaymentCoinbase(plan,block.vtx.front()->vout.front().scriptPubKey)}.GetWitnessHash()))return false;
    const auto fees=QuoteNativeWinnerFees(actual_fees,plan.Policy().Definition());
    if(!fees||*fees>PGN_MAX_SUPPLY_ATOMIC-plan.WinnerSubsidy())return false;
    return VerifyAuditSettlementOutputs(plan.Audit(),*block.vtx.front(),plan.Recipient(),plan.WinnerSubsidy()+*fees);
}
}
