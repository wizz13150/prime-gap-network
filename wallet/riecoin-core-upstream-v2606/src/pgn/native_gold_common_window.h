// Read-only physical window over the same authenticated V4 lease policy on each Core.
#pragma once

#include <pgn/native_gold_lease_epoch.h>

namespace pgn::core::compact_gold_audit {

struct GoldCommonWindowSlot {
    uint64_t range,ordinal;
    CScript issuer;
    bool operator==(const GoldCommonWindowSlot&) const = default;
};

template <typename Unavailable>
std::vector<GoldCommonWindowSlot> GoldCommonWorkWindow(
    const GoldLeaseEpoch& epoch, const audit_opening_candidate::VerifiedTicketLanes& plan,
    Unavailable is_unavailable, std::optional<uint64_t> after_range = std::nullopt)
{
    std::vector<GoldCommonWindowSlot> result;
    if (!epoch.first_range_68 || !epoch.end_range_68 || epoch.width!=100 ||
        epoch.chain!=plan.Chain() || epoch.anchor!=plan.Anchor() || epoch.lanes!=plan.Actors().size() ||
        epoch.rounds!=plan.OrdinaryRounds() || !GoldEpochFitsNativePlan(epoch,plan)) return result;

    constexpr auto bucket=pgn::core::GoldTestnetWindow;
    const auto floor=plan.FirstOrdinaryRange();
    const auto domain=uint64_t(epoch.lanes)*epoch.rounds;
    std::vector<uint64_t> inverse;
    inverse.reserve(bucket);
    result.reserve(epoch.width);
    if (after_range && *after_range>=*epoch.end_range_68-1) return result;
    const auto start=after_range ? std::max(*epoch.first_range_68,*after_range+1) : *epoch.first_range_68;
    for (auto range=start; range<*epoch.end_range_68;) {
        const auto first=(range-floor)/bucket*bucket;
        const auto size=std::min(bucket,domain-first);
        if (!size) break;
        inverse.assign(size,domain);
        for (auto ordinal=first; ordinal<first+size; ++ordinal) {
            const auto mapped=plan.RangeForLane(ordinal%epoch.lanes,uint32_t(ordinal/epoch.lanes));
            if (!mapped || *mapped<floor+first || *mapped>=floor+first+size) return {};
            inverse[*mapped-floor-first]=ordinal;
        }

        const auto end=std::min(*epoch.end_range_68,floor+first+size);
        for (;range<end;++range) {
            const auto ordinal=inverse[range-floor-first];
            const auto signer=std::ranges::find_if(epoch.issuers,[&](const auto& actor) {
                return epoch.Owns(actor,ordinal);
            });
            if (signer==epoch.issuers.end() || is_unavailable(range)) continue;
            result.push_back({range,ordinal,*signer});
            if (result.size()==epoch.width) return result;
        }
    }
    return result;
}

} // namespace pgn::core::compact_gold_audit

