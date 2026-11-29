std::optional<std::vector<CTxOut>> DecodeNativeDetachedAuditOutputs(std::span<const unsigned char> witness)
{
#ifdef PGN_PREVIEW_PLANNED_SETTLEMENT
    if(!witness.empty()&&witness.front()==0){
        const auto planned=audit_opening_candidate::DecodePlannedAuditWitness(witness,CompactAuditOpeningMaxBytes);
        if(!planned)return {};
        return DecodeNativeDetachedAuditOutputs(planned->openings);
    }
#endif
    try {
        DataStream stream{std::as_bytes(witness)};
        const auto count = ReadCompactSize(stream);
        if (!count || count > 256) return {};
        std::vector<CTxOut> outputs;
        for (uint64_t i = 0; i < count; ++i) {
            audit_opening_candidate::DetachedAuditReceipt receipt;
            stream >> receipt;
            for (auto& out : receipt.transcript) outputs.push_back(std::move(out));
        }
        if (stream.empty()) return outputs;
    } catch (const std::exception&) {
    }
    return {};
}

bool ApplyBranchAuditSettlement(NativeAuditLedger& ledger,const CCoinsView& view,const CBlockIndex& authenticated_tip,
    const CBlockIndex& parent,const CTransaction& coinbase,const uint256& chain,const NativeRequestHistoryArchive& history,
    const RangePolicyReadBudget& policy,const RangeScheduleBudget& schedule,ScriptWorkBudget signature,
    std::span<const unsigned char> witness)
{
#ifdef PGN_PREVIEW_PLANNED_SETTLEMENT
    if(!witness.empty()&&witness.front()==0){
        const auto range=ReadChainRangePolicy(view,authenticated_tip,history,schedule.archive,policy);
        return range.policy&&range.policy->Chain()==chain&&
            audit_opening_candidate::ApplyPlannedAuditWitness(ledger,view,authenticated_tip,parent,
                *range.policy,history,schedule,signature,witness,CompactAuditOpeningMaxBytes);
    }
#endif
    return ApplyNativeDetachedAudit(ledger,parent,coinbase,chain,signature,witness);
}

bool ApplyNativeDetachedAudit(NativeAuditLedger& ledger, const CBlockIndex& parent,
    const CTransaction& coinbase, const uint256& chain, ScriptWorkBudget budget,
    std::span<const unsigned char> witness)
{
    return audit_opening_candidate::detached_audit_detail::ApplyWitness(
        ledger, parent, coinbase, chain, budget, std::as_bytes(witness));
}

bool VerifyNativeDetachedAuditBlock(const CCoinsView& view, const CBlockIndex& parent, const CBlock& block,
    const NativeRequestHistoryArchive& archive, const RangePolicyReadBudget& policy,
    const RangeScheduleBudget& schedule, ScriptWorkBudget signature, std::span<const unsigned char> witness)
{
    auto ledger = ReadNativeAuditLedger(view, parent, archive, policy, schedule, signature);
    if (!ledger || block.vtx.empty() || !block.vtx.front()) return false;
    return ApplyBranchAuditSettlement(*ledger,view,parent,parent,*block.vtx.front(),ledger->audit_chain,
                                      archive,policy,schedule,signature,witness);
}
