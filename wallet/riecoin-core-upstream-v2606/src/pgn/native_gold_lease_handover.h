// MIT. A branch-scoped transfer of independently signed legacy ticket lanes.
#pragma once

#include <pgn/native_gold_lease_epoch.h>
#include <set>

namespace pgn::core::compact_gold_audit {

inline constexpr std::string_view GoldLeaseHandoverTag{"PGN-GOLD-LEASE-HANDOVER-1"};

struct GoldLeasePolicy {
    GoldLeaseEpoch epoch;
    std::map<uint256, std::set<uint256>> retained;
    std::vector<CScript> handover_signers;
    bool genesis_authority{false};

    bool Authorizes(std::span<const CScript> legacy_actors) const
    {
        if (genesis_authority) {
            if (!IsPrivateDerivedV4Genesis(epoch.chain) || epoch.anchor != epoch.chain ||
                epoch.checkpoint != epoch.chain || epoch.first_range_68 != 0 ||
                !handover_signers.empty() || !retained.empty() || !epoch.occupied.empty() ||
                epoch.reusable_lanes.size() != legacy_actors.size() || epoch.lanes != legacy_actors.size() ||
                !std::ranges::equal(epoch.issuers, legacy_actors)) return false;
            for (size_t lane = 0; lane < legacy_actors.size(); ++lane) {
                if (epoch.reusable_lanes[lane] != lane) return false;
            }
            return true;
        }
        if (epoch.reusable_lanes.size() != handover_signers.size()) return false;
        for (size_t index = 0; index < handover_signers.size(); ++index) {
            const auto lane = epoch.reusable_lanes[index];
            if (lane >= legacy_actors.size() || legacy_actors[lane] != handover_signers[index]) return false;
        }
        return true;
    }

    bool KeepsLegacyLane(std::optional<size_t> lane) const
    {
        return lane && !epoch.reusable_lanes.empty() &&
            !std::ranges::binary_search(epoch.reusable_lanes, *lane);
    }

    bool AllowsLegacyLease(const uint256& request, const GoldClaimLease& lease,
                           std::optional<size_t> lane) const
    {
        if (lease.epoch) return false;
        if (KeepsLegacyLane(lane)) return true;
        const auto found = retained.find(request);
        if (found == retained.end()) return false;
        DataStream encoded;
        WriteGoldClaimLease(encoded, lease);
        const auto bytes = std::span{reinterpret_cast<const unsigned char*>(encoded.data()), encoded.size()};
        return found->second.contains(*uint256::FromHex(HexStr(AuditSha(bytes))));
    }
};

struct GoldLeaseHandover {
    GoldLeasePolicy policy;
    std::vector<uint8_t> descriptor;
};

inline bool HasGoldLeaseHandover(const CTransaction& coinbase)
{
    return std::ranges::any_of(coinbase.vout, [](const auto& output) {
        CScript::const_iterator cursor;
        opcodetype opcode;
        return wire_detail::IsTag(output.scriptPubKey, cursor, opcode, GoldLeaseHandoverTag);
    });
}

inline std::optional<GoldLeaseHandover> ReadGoldLeaseHandover(const CTransaction& coinbase,
    const uint256& parent, const audit_opening_candidate::VerifiedTicketLanes& legacy,
    size_t max_bytes, ScriptWorkBudget budget)
{
    std::optional<std::vector<uint8_t>> payload;
    for (const auto& output : coinbase.vout) {
        CScript::const_iterator cursor;
        opcodetype opcode;
        const auto& script = output.scriptPubKey;
        if (!wire_detail::IsTag(script, cursor, opcode, GoldLeaseHandoverTag)) continue;
        if (payload || output.nValue != 0 || opcode != GoldLeaseHandoverTag.size() ||
            static_cast<size_t>(script.end() - cursor) > max_bytes + 5) return {};
        payload.emplace();
        if (!script.GetOp(cursor, opcode, *payload) || cursor != script.end() ||
            !CheckMinimalPush(*payload, opcode) || payload->size() > max_bytes) return {};
    }
    if (!payload) return {};

    try {
        DataStream stream{std::as_bytes(std::span{*payload})};
        auto descriptor = wire_detail::ReadBytes(stream, max_bytes);
        auto epoch = ReadGoldLeaseEpoch(descriptor, max_bytes, budget);
        if (!epoch || epoch->chain != legacy.Chain() || epoch->anchor != legacy.Anchor() ||
            epoch->checkpoint != parent || epoch->lanes != legacy.Actors().size() ||
            epoch->rounds != legacy.OrdinaryRounds() || epoch->reusable_lanes.empty() ||
            (epoch->first_range_68 && *epoch->first_range_68 >= GoldComplete68BitRanges(epoch->chain)) ||
            !GoldEpochFitsNativePlan(*epoch, legacy)) return {};

        constexpr size_t record_size = 64;
        const bool multiple_proofs = epoch->first_range_68.has_value();
        const auto inventory_size = ReadCompactSize(stream);
        const auto records = inventory_size / record_size;
        if (inventory_size > stream.size() || inventory_size % record_size ||
            records < epoch->occupied.size() || (!multiple_proofs && records != epoch->occupied.size())) return {};
        std::vector<uint8_t> inventory(inventory_size);
        stream.read(std::as_writable_bytes(std::span{inventory}));

        GoldLeasePolicy policy{std::move(*epoch), {}, {}};
        std::string previous_request, previous_digest;
        for (size_t offset = 0; offset < inventory.size(); offset += record_size) {
            const auto entry = std::span{inventory}.subspan(offset, record_size);
            const auto request_hex = HexStr(entry.first(32));
            const auto digest_hex = HexStr(entry.last(32));
            const auto request = uint256::FromHex(request_hex).value();
            const auto digest = uint256::FromHex(digest_hex).value();
            if (request.IsNull() || digest.IsNull() || request_hex < previous_request ||
                (request_hex == previous_request && (!multiple_proofs || digest_hex <= previous_digest))) return {};
            policy.retained[request].insert(digest);
            previous_request = request_hex;
            previous_digest = digest_hex;
        }
        if (policy.retained.size() != policy.epoch.occupied.size()) return {};
        std::set<uint256> mapped;
        for (const auto ordinal : policy.epoch.occupied) {
            const auto lane = ordinal % policy.epoch.lanes;
            if (policy.KeepsLegacyLane(lane)) return {};
            const auto range = legacy.RangeForLane(lane, uint32_t(ordinal / policy.epoch.lanes));
            if (!range) return {};
            const auto request = legacy.RequestIdentity(*range);
            if (!policy.retained.contains(request) || (multiple_proofs && !mapped.insert(request).second)) return {};
        }

        constexpr char domain[]{"PGN/GOLD/LEASE-HANDOVER-INVENTORY/1"};
        std::vector<uint8_t> transcript(std::begin(domain), std::end(domain));
        const auto identity = AuditSha(descriptor);
        const auto inventory_digest = AuditSha(inventory);
        transcript.insert(transcript.end(), identity.begin(), identity.end());
        transcript.insert(transcript.end(), inventory_digest.begin(), inventory_digest.end());
        const auto challenge = uint256::FromHex(HexStr(AuditSha(transcript))).value();
        if (ReadCompactSize(stream) != policy.epoch.reusable_lanes.size()) return {};
        for (const auto lane : policy.epoch.reusable_lanes) {
            const auto& signer = legacy.Actors()[lane];
            const auto signature = wire_detail::ReadBytes(stream, budget.signature_bytes);
            if (!VerifyScriptWork({legacy.Chain(), challenge, parent}, signer, signature, budget).proof) return {};
            policy.handover_signers.push_back(signer);
        }
        if (!stream.empty()) return {};
        return GoldLeaseHandover{std::move(policy), std::move(descriptor)};
    } catch (const std::ios_base::failure&) {
        return {};
    }
}

} // namespace pgn::core::compact_gold_audit
