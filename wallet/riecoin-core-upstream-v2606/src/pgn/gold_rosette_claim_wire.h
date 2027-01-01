// Copyright (c) 2026 The PGN developers. MIT.
#pragma once

#include "gold_rosette_claim.h"
#include <pgn/canonical_encoding.h>
#include <pgn/evidence_name.h>
#include <pgn/recent_readings.h>
#include <primitives/transaction.h>

#include <array>
#include <memory>
#include <optional>
#include <tuple>
#include <vector>

namespace pgn::core {
struct GoldRosetteClaimProof {
    uint256 request;
    EncodedCommittedGapEvidence evidence;
    std::optional<std::pair<Digest,Digest>> opened_roots{};

    auto Order() const {
        return std::tie(request, evidence.inclusion.index, evidence.record_index);
    }
};

struct GoldRosetteClaimBudget {
    uint64_t payload_bytes;
    uint64_t claims;
    uint64_t segment_bytes;
    uint64_t scientific_bytes;
    bool allow_combined_roots{};
    bool operator==(const GoldRosetteClaimBudget&) const = default;
};

namespace rosette_wire {
inline constexpr std::string_view Domain{"PGN/GOLD-ROSETTE-CLAIMS/1"};
inline constexpr std::string_view CombinedDomain{"PGN/GOLD-ROSETTE-CLAIMS/2"};
inline constexpr uint32_t CombinedRootFlag{uint32_t{1}<<31};
inline constexpr std::string_view CoinbaseTag{"PGN-GOLD-ROSETTE-CLAIMS-1"};
inline constexpr size_t MaximumBranch = 32;

inline void WriteField(detail::Writer& out, const Bytes& bytes, uint64_t maximum)
{
    detail::encodingRequire(!bytes.empty() && bytes.size() <= maximum, "Invalid claim proof field");
    out.count(bytes.size());
    out.raw(bytes);
}

inline Bytes ReadField(detail::Reader& in, uint64_t maximum)
{
    const auto size = in.count();
    detail::encodingRequire(size > 0 && size <= maximum && size <= in.data.size() - in.position,
                            "Invalid claim proof field");
    const auto bytes = in.data.subspan(in.position, size);
    in.position += size;
    return {bytes.begin(), bytes.end()};
}
}

inline std::optional<Bytes> EncodeGoldRosetteClaims(
    std::span<const GoldRosetteClaimProof> claims, GoldRosetteClaimBudget budget)
{
    using namespace rosette_wire;
    if (claims.empty() || claims.size() > budget.claims) return {};
    const bool combined=std::ranges::any_of(claims,[](const auto& item){return item.opened_roots.has_value();});
    if(combined&&!budget.allow_combined_roots)return {};
    try {
        const EncodingLimits limits{0, budget.payload_bytes, 0, 0};
        detail::Writer out{{}, limits};
        out.domain(combined?CombinedDomain:Domain);
        out.count(claims.size());
        const GoldRosetteClaimProof* previous = nullptr;
        for (const auto& claim : claims) {
            const auto& proof = claim.evidence;
            if (claim.request.IsNull() || (previous && !(previous->Order() < claim.Order())) ||
                (proof.inclusion.index&CombinedRootFlag) ||
                proof.inclusion.siblings.size() > MaximumBranch) return {};
            out.raw({claim.request.begin(), claim.request.size()});
            out.little(proof.inclusion.index|(claim.opened_roots?CombinedRootFlag:0), 4);
            out.count(proof.record_index);
            out.count(proof.inclusion.siblings.size());
            for (const auto& sibling : proof.inclusion.siblings) out.raw(sibling);
            WriteField(out, proof.segment_bytes, budget.segment_bytes);
            WriteField(out, proof.scientific_bytes, budget.scientific_bytes);
            if(const auto& roots=claim.opened_roots){
                if(roots->first==Digest{}||roots->second==Digest{})return {};
                out.raw(roots->first);
                out.raw(roots->second);
            }
            previous = &claim;
        }
        return std::move(out.data);
    } catch (const std::invalid_argument&) {
        return {};
    }
}

inline std::optional<std::vector<GoldRosetteClaimProof>> DecodeGoldRosetteClaims(
    std::span<const uint8_t> bytes, GoldRosetteClaimBudget budget)
{
    using namespace rosette_wire;
    if (bytes.size() > budget.payload_bytes) return {};
    try {
        const EncodingLimits limits{0, budget.payload_bytes, 0, 0};
        detail::Reader in{bytes, limits};
        const bool combined=bytes.size()>CombinedDomain.size()&&
            std::ranges::equal(bytes.first(CombinedDomain.size()),CombinedDomain);
        if(combined&&!budget.allow_combined_roots)return {};
        in.domain(combined?CombinedDomain:Domain);
        const auto count = in.count();
        // Request, segment index, four CompactSize values and two nonempty fields.
        constexpr size_t MinClaimSize = 32 + 4 + 4 + 2;
        if (count == 0 || count > budget.claims || count > (bytes.size() - in.position) / MinClaimSize) return {};
        std::vector<GoldRosetteClaimProof> claims;
        claims.reserve(count);
        for (uint64_t i = 0; i < count; ++i) {
            GoldRosetteClaimProof claim;
            claim.request = uint256{in.digest()};
            auto& proof = claim.evidence;
            const uint32_t encoded_index=in.little(4);
            const bool opens_root=(encoded_index&CombinedRootFlag)!=0;
            if(opens_root&&!combined)return {};
            proof.inclusion.index = encoded_index&~CombinedRootFlag;
            proof.record_index = in.count();
            const auto branches = in.count();
            if (branches > MaximumBranch || branches > (bytes.size() - in.position) / 32) return {};
            proof.inclusion.siblings.reserve(branches);
            for (uint64_t sibling = 0; sibling < branches; ++sibling) proof.inclusion.siblings.push_back(in.digest());
            proof.segment_bytes = ReadField(in, budget.segment_bytes);
            proof.scientific_bytes = ReadField(in, budget.scientific_bytes);
            if(opens_root){
                const auto legacy=in.digest(), membership=in.digest();
                if(legacy==Digest{}||membership==Digest{})return {};
                claim.opened_roots.emplace(legacy,membership);
            }
            if (claim.request.IsNull() || (!claims.empty() && !(claims.back().Order() < claim.Order()))) return {};
            claims.push_back(std::move(claim));
        }
        if (in.position != bytes.size()) return {};
        return claims;
    } catch (const std::invalid_argument&) {
        return {};
    }
}

inline std::optional<CScript> BuildGoldRosetteOutput(
    std::span<const GoldRosetteClaimProof> claims, GoldRosetteClaimBudget budget)
{
    const auto payload = EncodeGoldRosetteClaims(claims, budget);
    if (!payload) return {};
    const auto tag = rosette_wire::CoinbaseTag;
    return CScript{} << OP_RETURN << Bytes{tag.begin(), tag.end()} << *payload;
}

// Empty is a valid coinbase without rosettes. Null means a malformed or repeated claim output.
inline std::optional<std::vector<GoldRosetteClaimProof>> DecodeGoldRosetteOutputs(
    const CTransaction& coinbase, GoldRosetteClaimBudget budget)
{
    std::vector<GoldRosetteClaimProof> result;
    if (!coinbase.IsCoinBase()) return {};
    const auto tag = rosette_wire::CoinbaseTag;
    for (const auto& output : coinbase.vout) {
        const auto& script = output.scriptPubKey;
        auto cursor = script.begin();
        opcodetype op;
        Bytes value;
        if (script.empty() || script.front() != OP_RETURN || !script.GetOp(cursor, op) ||
            !script.GetOp(cursor, op, value) || !std::ranges::equal(value, tag)) continue;
        if (!result.empty() || output.nValue != 0 || script.size() > budget.payload_bytes + tag.size() + 8 ||
            !script.GetOp(cursor, op, value) || cursor != script.end()) return {};
        auto claims = DecodeGoldRosetteClaims(value, budget);
        if (!claims || BuildGoldRosetteOutput(*claims, budget) != script) return {};
        result = std::move(*claims);
    }
    return result;
}

// The claims of a coinbase with the name of the evidence of each. Nothing in it can change, so a name stays true.
class GoldRosetteReading {
public:
    explicit GoldRosetteReading(std::vector<GoldRosetteClaimProof> claims) : m_claims{std::move(claims)}
    {
        m_names.reserve(m_claims.size());
        for (const auto& claim : m_claims) m_names.push_back(EvidenceName::Of(claim.evidence));
    }
    const std::vector<GoldRosetteClaimProof>& Claims() const { return m_claims; }
    const EvidenceName& Name(std::size_t index) const { return m_names.at(index); }

private:
    std::vector<GoldRosetteClaimProof> m_claims;
    std::vector<EvidenceName> m_names;
};

// One block asks for its own claims and for those of its parent twice each. Null means a malformed or repeated claim
// output, as in DecodeGoldRosetteOutputs.
inline std::shared_ptr<const GoldRosetteReading> ReadGoldRosetteOutputs(const CTransaction& coinbase, GoldRosetteClaimBudget budget)
{
    static RecentReadings<GoldRosetteClaimBudget, GoldRosetteReading> recent;
    const uint256& id = coinbase.GetHash().ToUint256();
    if (auto known = recent.Find(id, budget)) return known;
    auto claims = DecodeGoldRosetteOutputs(coinbase, budget);
    if (!claims) return nullptr;
    auto reading = std::make_shared<const GoldRosetteReading>(std::move(*claims));
    recent.Keep(id, budget, reading);
    return reading;
}

inline std::optional<GoldRosetteClaim> VerifyGoldRosetteClaimProof(
    const uint256& authenticated_request, const ScientificFactContext& context,
    const GoldRosetteClaimProof& proof, const EvidenceName& name, const CScript& recipient)
{
    if (proof.request != authenticated_request) return {};
    if(const auto& roots=proof.opened_roots){
        if(CombinedGoldScientificRoot(roots->first,roots->second)!=context.report_root)return {};
        auto legacy=context;
        legacy.report_root=roots->first;
        return VerifyGoldRosetteEvidence(legacy,proof.evidence,name,recipient);
    }
    return VerifyGoldRosetteEvidence(context, proof.evidence, name, recipient);
}
}
