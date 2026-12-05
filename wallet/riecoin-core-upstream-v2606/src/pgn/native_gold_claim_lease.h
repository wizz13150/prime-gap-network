#pragma once

#include <hash.h>
#include <pgn/native_compact_gold_audit_wire.h>

namespace pgn::core::compact_gold_audit {

struct GoldLeaseEpochReference {
    uint256 identity;
    uint64_t ordinal{};
    bool operator==(const GoldLeaseEpochReference&) const = default;
};

struct GoldClaimLease {
    uint64_t deadline{};
    CScript issuer;
    std::array<unsigned char, 16> generation{};
    std::vector<unsigned char> signature;
    std::optional<GoldLeaseEpochReference> epoch;
};

inline constexpr size_t GoldClaimLeaseOverhead{64 + 32 + sizeof(uint64_t)};

inline GoldClaimLease ReadGoldClaimLease(DataStream& stream, ScriptWorkBudget budget)
{
    GoldClaimLease lease;
    stream >> lease.deadline;
    lease.issuer = wire_detail::ReadScript(stream, budget.script_bytes);
    stream >> lease.generation;
    lease.signature = wire_detail::ReadBytes(stream, budget.signature_bytes);
    if (!stream.empty()) {
        if (stream.size() != 32 + sizeof(uint64_t)) throw std::ios_base::failure("Invalid epoch lease suffix");
        GoldLeaseEpochReference ref;
        stream >> ref.identity >> ref.ordinal;
        if (ref.identity.IsNull()) throw std::ios_base::failure("Empty epoch lease identity");
        lease.epoch = ref;
    }
    return lease;
}

inline void WriteGoldClaimLease(DataStream& stream, const GoldClaimLease& lease)
{
    stream << lease.deadline << lease.issuer << lease.generation << lease.signature;
    if (lease.epoch) stream << lease.epoch->identity << lease.epoch->ordinal;
}

inline uint256 GoldClaimLeaseBinding(const GoldClaimLease& lease)
{
    DataStream encoded;
    WriteGoldClaimLease(encoded, lease);
    auto digest = TaggedHash("PGN/GOLD/EARLY-AUDIT-LEASE/1");
    digest.write(std::span<const std::byte>{encoded.data(), encoded.size()});
    return digest.GetSHA256();
}

} // namespace pgn::core::compact_gold_audit
