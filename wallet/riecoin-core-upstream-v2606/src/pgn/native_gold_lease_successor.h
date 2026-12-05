// Distributed under the MIT software license, see COPYING.
#pragma once

#include <pgn/native_gold_lease_handover.h>

namespace pgn::core::compact_gold_audit {

inline constexpr std::string_view GoldLeaseSuccessorTag{"PGN-GOLD-LEASE-SUCCESSOR-1"};

inline bool HasGoldLeaseSuccessor(const CTransaction& coinbase)
{
    return std::ranges::any_of(coinbase.vout, [](const auto& output) {
        CScript::const_iterator cursor;
        opcodetype opcode;
        return wire_detail::IsTag(output.scriptPubKey, cursor, opcode, GoldLeaseSuccessorTag);
    });
}

inline std::optional<std::vector<unsigned char>> ReadGoldLeaseSuccessorDescriptor(
    const CTransaction& coinbase, size_t maximum_bytes)
{
    std::optional<std::vector<unsigned char>> descriptor;
    for (const auto& output : coinbase.vout) {
        const auto& script = output.scriptPubKey;
        CScript::const_iterator cursor;
        opcodetype opcode;
        if (!wire_detail::IsTag(script, cursor, opcode, GoldLeaseSuccessorTag)) continue;
        if (descriptor || output.nValue != 0 || opcode != GoldLeaseSuccessorTag.size() ||
            static_cast<size_t>(script.end() - cursor) > maximum_bytes + 5) return {};
        descriptor.emplace();
        if (!script.GetOp(cursor, opcode, *descriptor) || cursor != script.end() ||
            !CheckMinimalPush(*descriptor, opcode) || descriptor->size() > maximum_bytes) return {};
    }
    return descriptor;
}

inline CScript BuildGoldLeaseSuccessorScript(const GoldLeaseHandover& successor)
{
    return CScript{} << OP_RETURN << std::vector<unsigned char>{GoldLeaseSuccessorTag.begin(), GoldLeaseSuccessorTag.end()}
        << successor.descriptor;
}

inline std::optional<GoldLeaseHandover> DeriveGoldLeaseSuccessor(const GoldLeaseHandover& current,
    const uint256& parent, const audit_opening_candidate::VerifiedTicketLanes& plan,
    std::span<const CScript> native_authorities, size_t maximum_bytes, ScriptWorkBudget scripts)
{
    const auto& prior = current.policy.epoch;
    if (!prior.first_range_68 || !prior.end_range_68 || prior.identity.IsNull() || parent.IsNull() ||
        parent == prior.checkpoint || prior.chain != plan.Chain() || prior.anchor != plan.Anchor() ||
        prior.lanes != plan.Actors().size() || prior.rounds != plan.OrdinaryRounds() || !prior.width ||
        !GoldEpochFitsNativePlan(prior, plan) || !current.policy.Authorizes(plan.Actors()) ||
        native_authorities.empty()) return {};
    const auto first = *prior.end_range_68;
    const auto limit = std::min(GoldComplete68BitRanges(prior.chain),
        plan.FirstOrdinaryRange() + uint64_t(prior.lanes) * prior.rounds);
    if (first >= limit) return {};
    const auto end = first + std::min(first - *prior.first_range_68, limit - first);

    const auto script_less = [](const CScript& a, const CScript& b) {
        return std::ranges::lexicographical_compare(a, b);
    };
    if (!std::ranges::is_sorted(native_authorities, script_less) ||
        std::ranges::adjacent_find(native_authorities) != native_authorities.end()) return {};
    std::vector<CScript> roster(native_authorities.begin(), native_authorities.end());
    if (roster.size() > prior.width) {
        std::vector<std::pair<uint256, CScript>> ranked;
        ranked.reserve(roster.size());
        for (auto& issuer : roster) {
            HashWriter rank{TaggedHash("PGN/GOLD/LEASE-SUCCESSOR-ROSTER/1")};
            ranked.emplace_back((rank << prior.identity << issuer).GetHash(), std::move(issuer));
        }
        const auto rank_less = [&](const auto& a, const auto& b) {
            return a.first == b.first ? script_less(a.second, b.second) : a.first < b.first;
        };
        std::partial_sort(ranked.begin(), ranked.begin() + prior.width, ranked.end(), rank_less);
        roster.clear();
        for (size_t i = 0; i < prior.width; ++i) roster.push_back(std::move(ranked[i].second));
        std::ranges::sort(roster, script_less);
    }

    auto next = prior;
    next.checkpoint = parent;
    next.first_range_68 = first;
    next.end_range_68 = end;
    next.issuers = std::move(roster);
    auto descriptor = EncodeBoundedGoldLeaseEpoch(next);
    auto epoch = ReadGoldLeaseEpoch(descriptor, maximum_bytes, scripts);
    if (!epoch || !GoldEpochFitsNativePlan(*epoch, plan)) return {};
    return GoldLeaseHandover{GoldLeasePolicy{std::move(*epoch), current.policy.retained, current.policy.handover_signers},
        std::move(descriptor)};
}

} // namespace pgn::core::compact_gold_audit
