// MIT. Recover the active lease authority from a verified ancestor.
#pragma once

#include <pgn/native_compact_gold_genesis.h>
#include <pgn/native_gold_lease_successor.h>
#include <consensus/consensus.h>

#include <memory>

namespace pgn::core::compact_gold_audit {

inline uint256 GoldLeaseHandoverFactKey(const uint256& chain)
{
    HashWriter writer{TaggedHash("PGN/GOLD/LEASE-HANDOVER-FACT/1")};
    return (writer << chain).GetHash();
}

struct GoldLeasePolicyState {
    bool available{};
    std::shared_ptr<const GoldLeaseHandover> handover;
    std::optional<int32_t> carrier_height{};

    const GoldLeasePolicy* Policy() const { return handover ? &handover->policy : nullptr; }
};

inline const audit_opening_candidate::VerifiedTicketLanes* ReadGoldLeaseCarrierPlan(
    const CCoinsView& view, const CBlockIndex& tip, const CBlockIndex& target, const GoldLeasePolicyState& state,
    const NativeRequestHistoryArchive& history, const ChainRangePolicy& policy, RequestHistoryArchiveBudget archive,
    ScriptWorkBudget scripts, GoldPlanCache& plans)
{
    const auto* lease = state.Policy();
    if (!state.available || !lease) return nullptr;
    const auto* carrier = state.carrier_height ? target.GetAncestor(*state.carrier_height) : nullptr;
    const CBlockIndex* plan_target = carrier ? carrier->pprev : nullptr;
    if (!state.carrier_height && lease->genesis_authority) {
        const auto* genesis = target.GetAncestor(0);
        if (genesis && genesis->phashBlock && lease->epoch.checkpoint == genesis->GetBlockHash())
            plan_target = genesis;
    }
    if (!plan_target) return nullptr;
    const auto* plan = ReadGoldPlanAt(view, tip, *plan_target, history, archive, policy, scripts, plans);
    if (!plan || plan->Anchor() != lease->epoch.anchor || !GoldEpochFitsNativePlan(lease->epoch,*plan)) return nullptr;
    return plan;
}

inline uint256 GoldLeaseEpochIdentityFactKey(const uint256& chain, const uint256& identity)
{
    HashWriter writer{TaggedHash("PGN/GOLD/LEASE-EPOCH-IDENTITY-FACT/1")};
    return (writer << chain << identity).GetHash();
}

inline GoldLeasePolicyState ReadGoldLeaseCarrier(const CCoinsView& view, const CBlockIndex& tip,
    const CBlockIndex& carrier, const NativeRequestHistoryArchive& history, const ChainRangePolicy& policy,
    RequestHistoryArchiveBudget archive, ScriptWorkBudget scripts, size_t maximum_bytes,
    bool allow_successor = true)
{
    if (!carrier.pprev || !carrier.phashBlock || !carrier.pprev->phashBlock) return {};
    const auto block = history.Load(view, tip, carrier.nHeight, archive).block;
    if (!block || block->Block() != carrier.GetBlockHash() || !block->Coinbase()) return {};
    GoldPlanCache plans;
    const auto* plan = ReadGoldPlanAt(view, tip, *carrier.pprev, history, archive, policy, scripts, plans);
    if (!plan) return {};
    const auto& coinbase = *block->Coinbase();
    if (!HasGoldLeaseSuccessor(coinbase)) {
        auto handover = ReadGoldLeaseHandover(coinbase, carrier.pprev->GetBlockHash(), *plan,
            maximum_bytes, scripts);
        if (!handover) return {};
        return {true, std::make_shared<GoldLeaseHandover>(std::move(*handover)), carrier.nHeight};
    }
    if (!allow_successor || HasGoldLeaseHandover(coinbase)) return {};
    auto descriptor = ReadGoldLeaseSuccessorDescriptor(coinbase, maximum_bytes);
    auto epoch = descriptor ? ReadGoldLeaseEpoch(*descriptor, maximum_bytes, scripts) : std::nullopt;
    if (!epoch || !epoch->end_range_68 || !epoch->first_range_68 || epoch->chain != plan->Chain() ||
        epoch->anchor != plan->Anchor() || epoch->checkpoint != carrier.pprev->GetBlockHash() ||
        epoch->lanes != plan->Actors().size() || epoch->rounds != plan->OrdinaryRounds() ||
        !GoldEpochFitsNativePlan(*epoch, *plan)) return {};
    const auto identity = view.GetPgnFact(GoldLeaseEpochIdentityFactKey(policy.Chain(), epoch->identity));
    if (identity != std::optional{FactClaim{EncodeGoldPlanHeight(carrier.nHeight), carrier.GetBlockHash()}}) return {};

    const auto origin = view.GetPgnFact(GoldLeaseHandoverFactKey(policy.Chain()));
    if (!origin) return {};
    const auto encoded = ReadLE32(origin->work.begin());
    if (encoded < 2 || encoded - 1 >= uint32_t(carrier.nHeight) ||
        origin->work != EncodeGoldPlanHeight(int32_t(encoded - 1))) return {};
    const auto* initial = carrier.GetAncestor(int32_t(encoded - 1));
    if (!initial || !initial->phashBlock || initial->GetBlockHash() != origin->block) return {};
    auto first = ReadGoldLeaseCarrier(view, tip, *initial, history, policy, archive, scripts, maximum_bytes, false);
    const auto* inherited = first.Policy();
    if (!inherited || !inherited->epoch.end_range_68 || *epoch->first_range_68 < *inherited->epoch.end_range_68 ||
        epoch->anchor != inherited->epoch.anchor || epoch->width != inherited->epoch.width ||
        epoch->occupied != inherited->epoch.occupied || epoch->reusable_lanes != inherited->epoch.reusable_lanes ||
        !inherited->Authorizes(plan->Actors())) return {};
    return {true, std::make_shared<GoldLeaseHandover>(GoldLeaseHandover{
        GoldLeasePolicy{std::move(*epoch), inherited->retained, inherited->handover_signers}, std::move(*descriptor)}),
        carrier.nHeight};
}

inline GoldLeasePolicyState ReadPrivateGenesisLeasePolicy(
    const CCoinsView& view, const CBlockIndex& tip, const NativeRequestHistoryArchive& history,
    const ChainRangePolicy& policy, RequestHistoryArchiveBudget archive, ScriptWorkBudget scripts,
    size_t maximum_bytes)
{
    if (!IsPrivateDerivedV4Genesis(policy.Chain())) return {true, {}};
    const auto& bounds = policy.Definition();
    if (bounds.origin != Integer{"150000000000000000000"} ||
        bounds.width != Integer{"250000000000000"} || bounds.selection_window != 100) return {};
    const auto* genesis = tip.GetAncestor(0);
    if (!genesis || !genesis->phashBlock || genesis->GetBlockHash() != policy.Chain()) return {};
    const auto plan = ReadVerifiedGenesisPlan(view, tip, history, archive, policy, scripts);
    if (!plan || plan->Anchor() != genesis->GetBlockHash() || plan->FirstOrdinaryRange() != 0 ||
        plan->Actors().size() < 2 || plan->Actors().size() > bounds.selection_window) return {};
    const auto lanes = static_cast<uint32_t>(plan->Actors().size());
    const auto end = GoldComplete68BitRanges(plan->Chain());
    GoldLeaseEpoch initial{plan->Chain(), plan->Anchor(), genesis->GetBlockHash(), {},
        lanes, plan->OrdinaryRounds(), bounds.selection_window, plan->Actors(), {}, {}, 0, end};
    for (uint32_t lane = 0; lane < lanes; ++lane) initial.reusable_lanes.push_back(lane);
    auto descriptor = EncodeBoundedGoldLeaseEpoch(initial);
    auto verified = ReadGoldLeaseEpoch(descriptor, maximum_bytes, scripts);
    if (!verified || !GoldEpochFitsNativePlan(*verified, *plan)) return {};
    // Genesis itself establishes the roster. No retirement, legacy grants or
    // coinbase carrier are invented. The epoch is derived only after its hash.
    return {true, std::make_shared<GoldLeaseHandover>(GoldLeaseHandover{
        GoldLeasePolicy{std::move(*verified), {}, {}, true}, std::move(descriptor)}), std::nullopt};
}

inline GoldLeasePolicyState ReadGoldLeasePolicyAt(const CCoinsView& view, const CBlockIndex& tip,
    const CBlockIndex& target, const NativeRequestHistoryArchive& history, const ChainRangePolicy& policy,
    RequestHistoryArchiveBudget archive, ScriptWorkBudget scripts,
    size_t maximum_bytes = MAX_BLOCK_WEIGHT / WITNESS_SCALE_FACTOR)
{
    const auto& chain = policy.Chain();
    if (!UsesGoldTestnet(chain)) return {true, {}};
    const auto head = view.GetPgnFactHead();
    if (!head || head->chain != chain || !tip.phashBlock || view.GetBestBlock() != tip.GetBlockHash() ||
        head->tip != tip.GetBlockHash() || target.nHeight < 0 || !target.phashBlock ||
        tip.GetAncestor(target.nHeight) != &target) return {};
    const auto state = GoldPlanStateAt(view, tip, target, chain);
    if (!state) return {};
    int32_t carrier_height{};
    std::optional<uint256> legacy_carrier;
    if (state->lease_carrier_height) {
        carrier_height = *state->lease_carrier_height;
    } else {
        const auto fact = view.GetPgnFact(GoldLeaseHandoverFactKey(chain));
        if (!fact) return ReadPrivateGenesisLeasePolicy(view, tip, history, policy, archive, scripts, maximum_bytes);
        const auto encoded = ReadLE32(fact->work.begin());
        if (encoded < 2 || encoded - 1 > uint32_t(tip.nHeight) ||
            fact->work != EncodeGoldPlanHeight(int32_t(encoded - 1))) return {};
        carrier_height = int32_t(encoded - 1);
        legacy_carrier = fact->block;
        if (target.nHeight < carrier_height) return {true, {}};
    }
    const auto* carrier = target.GetAncestor(carrier_height);
    if (!carrier || !carrier->pprev || !carrier->phashBlock || !carrier->pprev->phashBlock ||
        (legacy_carrier && carrier->GetBlockHash() != *legacy_carrier)) return {};
    return ReadGoldLeaseCarrier(view, tip, *carrier, history, policy, archive, scripts, maximum_bytes);
}

inline GoldLeasePolicyState ReadGoldLeasePolicyByIdentityAt(const CCoinsView& view, const CBlockIndex& tip,
    const CBlockIndex& target, const uint256& identity, const NativeRequestHistoryArchive& history,
    const ChainRangePolicy& policy, RequestHistoryArchiveBudget archive, ScriptWorkBudget scripts,
    size_t maximum_bytes = MAX_BLOCK_WEIGHT / WITNESS_SCALE_FACTOR)
{
    const auto& chain = policy.Chain();
    const auto head = view.GetPgnFactHead();
    if (!UsesGoldTestnet(chain) || identity.IsNull() || !head || head->chain != chain || !tip.phashBlock ||
        head->tip != tip.GetBlockHash() || head->tip != view.GetBestBlock() || target.nHeight < 0 ||
        !target.phashBlock || tip.GetAncestor(target.nHeight) != &target) return {};
    const auto fact = view.GetPgnFact(GoldLeaseEpochIdentityFactKey(chain, identity));
    if (!fact) {
        const auto active = ReadGoldLeasePolicyAt(view, tip, target, history, policy, archive, scripts, maximum_bytes);
        if (!active.available) return {};
        if (active.Policy() && active.Policy()->epoch.identity == identity) return active;
        // A pre-index first carrier can still be resolved by its original immutable fact.
        const auto origin = view.GetPgnFact(GoldLeaseHandoverFactKey(chain));
        if (!origin) return {true, {}};
        const auto encoded = ReadLE32(origin->work.begin());
        if (encoded < 2 || encoded - 1 > uint32_t(tip.nHeight) ||
            origin->work != EncodeGoldPlanHeight(int32_t(encoded - 1))) return {};
        if (encoded - 1 > uint32_t(target.nHeight)) return {true, {}};
        const auto* initial = target.GetAncestor(int32_t(encoded - 1));
        if (!initial || !initial->phashBlock || initial->GetBlockHash() != origin->block) return {};
        const auto first = ReadGoldLeaseCarrier(view, tip, *initial, history, policy, archive, scripts, maximum_bytes, false);
        if (!first.available) return {};
        return first.Policy() && first.Policy()->epoch.identity == identity ? first : GoldLeasePolicyState{true, {}};
    }
    const auto encoded = ReadLE32(fact->work.begin());
    if (encoded < 2 || encoded - 1 > uint32_t(std::numeric_limits<int32_t>::max()) ||
        fact->work != EncodeGoldPlanHeight(int32_t(encoded - 1))) return {};
    if (encoded - 1 > uint32_t(target.nHeight)) return {true, {}};
    const auto* carrier = target.GetAncestor(int32_t(encoded - 1));
    if (!carrier || !carrier->phashBlock || carrier->GetBlockHash() != fact->block) return {};
    const auto found = ReadGoldLeaseCarrier(view, tip, *carrier, history, policy, archive, scripts, maximum_bytes);
    if (!found.Policy() || found.Policy()->epoch.identity != identity) return {};
    return found;
}

} // namespace pgn::core::compact_gold_audit
