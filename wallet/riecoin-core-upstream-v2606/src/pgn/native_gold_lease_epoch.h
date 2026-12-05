#pragma once

#include <pgn/native_gold_claim_lease.h>
#include <pgn/native_gold_ticket_assignment.h>
#include <pgn/native_ticket_lanes.h>

namespace pgn::core::compact_gold_audit {

inline bool IsGoldTestnetDecember5Genesis(const uint256& chain)
{
    static const auto authorized = uint256::FromHex("7fb1c946a860bba3202a2ff1624bc13eb957d6221a73b168dd216cd2ccdb870b").value();
    return chain == authorized;
}

inline bool IsPrivateDerivedV4Genesis(const uint256& chain)
{
    static const auto authorized = uint256::FromHex("42cb3b161536136ae224564dbbf02f760c8f79866f7bf4da5e28c7db338b0dbc").value();
    return chain == authorized || IsGoldTestnetDecember5Genesis(chain);
}

inline uint64_t GoldComplete68BitRanges(const uint256& chain)
{
    static const auto legacy = (((Integer{1} << 68) - Integer{"150000000000000000000"}) /
        Integer{"200000000000000"}).convert_to<uint64_t>();
    static const auto fresh = (((Integer{1} << 68) - Integer{"150000000000000000000"}) /
        Integer{"250000000000000"}).convert_to<uint64_t>();
    return IsPrivateDerivedV4Genesis(chain) ? fresh : legacy;
}

struct GoldLeaseEpoch {
    uint256 chain, anchor, checkpoint, identity;
    uint32_t lanes{}, rounds{}, width{};
    std::vector<CScript> issuers;
    std::vector<uint64_t> occupied;
    std::vector<uint32_t> reusable_lanes;
    std::optional<uint64_t> first_range_68;
    std::optional<uint64_t> end_range_68; // Exclusive bound of the V4 issuer's physical capacity.

    bool Owns(const CScript& issuer, uint64_t ordinal) const
    {
        if (ordinal >= uint64_t(lanes) * rounds || issuers.empty() ||
            std::ranges::binary_search(occupied, ordinal)) return false;
        auto index = ordinal;
        if (!reusable_lanes.empty()) {
            const auto lane = ordinal % lanes;
            const auto position = std::ranges::lower_bound(reusable_lanes, lane);
            if (position == reusable_lanes.end() || *position != lane) return false;
            index = ordinal / lanes * reusable_lanes.size() + (position - reusable_lanes.begin());
        }
        return issuers[index % issuers.size()] == issuer;
    }
};

inline std::vector<unsigned char> EncodeBoundedGoldLeaseEpoch(const GoldLeaseEpoch& epoch)
{
    if (!epoch.first_range_68 || !epoch.end_range_68) return {};
    DataStream wire, encoded_roster, encoded_occupied, encoded_lanes;
    constexpr char domain[]{"PGN/GOLD/LEASE-EPOCH/4"};
    wire.write(std::as_bytes(std::span{domain}));
    for (const auto& issuer : epoch.issuers) encoded_roster << issuer;
    for (const auto ordinal : epoch.occupied) encoded_occupied << ordinal;
    for (const auto lane : epoch.reusable_lanes) encoded_lanes << lane;
    const auto bytes = [](const DataStream& stream) {
        const auto* data = reinterpret_cast<const unsigned char*>(stream.data());
        return stream.empty() ? std::vector<unsigned char>{} : std::vector<unsigned char>{data, data + stream.size()};
    };
    wire << epoch.chain << epoch.anchor << epoch.checkpoint << epoch.lanes << epoch.rounds << epoch.width
         << *epoch.first_range_68 << *epoch.end_range_68
         << bytes(encoded_roster) << bytes(encoded_occupied) << bytes(encoded_lanes);
    return bytes(wire);
}

inline std::optional<GoldLeaseEpoch> ReadGoldLeaseEpoch(std::span<const unsigned char> bytes,
    size_t max_bytes, ScriptWorkBudget budget)
{
    constexpr char domain[]{"PGN/GOLD/LEASE-EPOCH/1"};
    constexpr char partition_domain[]{"PGN/GOLD/LEASE-EPOCH/2"};
    constexpr char frontier_domain[]{"PGN/GOLD/LEASE-EPOCH/3"};
    constexpr char bounded_domain[]{"PGN/GOLD/LEASE-EPOCH/4"};
    static_assert(sizeof(domain) == sizeof(partition_domain) && sizeof(domain) == sizeof(frontier_domain)
                  && sizeof(domain) == sizeof(bounded_domain));
    if (bytes.size() > max_bytes || bytes.size() <= sizeof(domain)) return {};
    const bool bounded = std::equal(std::begin(bounded_domain), std::end(bounded_domain), bytes.begin());
    const bool frontier = bounded || std::equal(std::begin(frontier_domain), std::end(frontier_domain), bytes.begin());
    const bool restricted = frontier || std::equal(std::begin(partition_domain), std::end(partition_domain), bytes.begin());
    if (!restricted && !std::equal(std::begin(domain), std::end(domain), bytes.begin())) return {};
    try {
        DataStream stream{std::as_bytes(bytes.subspan(sizeof(domain)))};
        GoldLeaseEpoch epoch;
        stream >> epoch.chain >> epoch.anchor >> epoch.checkpoint >> epoch.lanes >> epoch.rounds >> epoch.width;
        if (epoch.chain.IsNull() || epoch.anchor.IsNull() || epoch.checkpoint.IsNull() ||
            !epoch.lanes || !epoch.rounds || !epoch.width) return {};
        if (frontier) {
            uint64_t first_range;
            stream >> first_range;
            if (!UsesGoldTestnet(epoch.chain)) return {};
            epoch.first_range_68 = first_range;
            if (bounded) {
                uint64_t end_range;
                stream >> end_range;
                if (end_range <= first_range || end_range > GoldComplete68BitRanges(epoch.chain) ||
                    end_range - first_range > uint64_t(epoch.lanes) * epoch.rounds) return {};
                epoch.end_range_68 = end_range;
            }
        }
        const auto issuer_bytes = wire_detail::ReadBytes(stream, max_bytes);
        const auto occupied_size = ReadCompactSize(stream);
        if (occupied_size > stream.size() || occupied_size % sizeof(uint64_t) ||
            (!restricted && occupied_size != stream.size())) return {};

        DataStream issuers{std::as_bytes(std::span{issuer_bytes})};
        while (!issuers.empty()) {
            auto script = wire_detail::ReadScript(issuers, budget.script_bytes);
            if (script.empty() || script.IsUnspendable() ||
                (!epoch.issuers.empty() && !std::ranges::lexicographical_compare(epoch.issuers.back(), script))) return {};
            epoch.issuers.push_back(std::move(script));
        }
        if (epoch.issuers.empty()) return {};
        for (size_t offset = 0; offset < occupied_size; offset += sizeof(uint64_t)) {
            uint64_t ordinal;
            stream >> ordinal;
            if (ordinal >= uint64_t(epoch.lanes) * epoch.rounds ||
                (!epoch.occupied.empty() && ordinal <= epoch.occupied.back())) return {};
            epoch.occupied.push_back(ordinal);
        }
        if (restricted) {
            const auto size = ReadCompactSize(stream);
            if (size != stream.size() || !size || size % sizeof(uint32_t)) return {};
            while (!stream.empty()) {
                uint32_t lane;
                stream >> lane;
                if (lane >= epoch.lanes || (!epoch.reusable_lanes.empty() && lane <= epoch.reusable_lanes.back()))
                    return {};
                epoch.reusable_lanes.push_back(lane);
            }
        }
        epoch.identity = *uint256::FromHex(HexStr(AuditSha(bytes)));
        return epoch;
    } catch (const std::ios_base::failure&) {
        return {};
    }
}

inline bool GoldEpochFitsNativePlan(const GoldLeaseEpoch& epoch,
    const audit_opening_candidate::VerifiedTicketLanes& plan)
{
    const auto floor = plan.FirstOrdinaryRange();
    if (!epoch.end_range_68) return !epoch.first_range_68 || *epoch.first_range_68 == floor;
    if (!epoch.first_range_68 || *epoch.first_range_68 < floor || *epoch.end_range_68 <= *epoch.first_range_68)
        return false;
    return *epoch.end_range_68 - floor <= uint64_t(epoch.lanes) * epoch.rounds;
}

inline std::optional<uint64_t> GoldEpochRange(const GoldLeaseEpoch& epoch,
    const audit_opening_candidate::VerifiedTicketLanes& plan, uint64_t ordinal, const CScript& issuer)
{
    if (epoch.chain != plan.Chain() || epoch.anchor != plan.Anchor() || epoch.lanes != plan.Actors().size() ||
        epoch.rounds != plan.OrdinaryRounds() || !epoch.Owns(issuer, ordinal)) return {};
    const auto range = plan.RangeForLane(ordinal % epoch.lanes, uint32_t(ordinal / epoch.lanes));
    if (!GoldEpochFitsNativePlan(epoch, plan)) return {};
    if (epoch.first_range_68 && range &&
        (*range < *epoch.first_range_68 || *range >= epoch.end_range_68.value_or(GoldComplete68BitRanges(epoch.chain)))) return {};
    return range;
}

inline std::optional<GoldTicketAssignment> VerifyGoldEpochLease(const GoldLeaseEpoch& epoch,
    const audit_opening_candidate::VerifiedTicketLanes& plan, uint64_t ordinal, const CScript& owner,
    const GoldClaimLease& lease, uint64_t range_end, ScriptWorkBudget budget)
{
    const auto range = GoldEpochRange(epoch, plan, ordinal, lease.issuer);
    if (!range) return {};
    GoldTicketAssignment assignment{plan.RequestIdentity(*range), *range, lease.deadline,
                                    owner, lease.issuer, lease.generation};
    if (!VerifyGoldTicketAssignment(plan.Chain(), epoch.identity, range_end, epoch.issuers,
                                    assignment, lease.signature, budget)) return {};
    return assignment;
}

} // namespace pgn::core::compact_gold_audit
