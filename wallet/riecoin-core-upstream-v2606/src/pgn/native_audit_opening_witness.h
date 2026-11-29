#pragma once

#include <consensus/merkle.h>
#include <dbwrapper.h>
#include <pgn/native_report_audit.h>
#include <streams.h>

#include <algorithm>
#include <array>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <string_view>

namespace pgn::core::audit_opening_candidate {

constexpr size_t MAX_AUDIT_OPENING_OUTPUTS = 256; // Same output bound as the C3 proposal verifier.
constexpr std::string_view AUDIT_OPENING_COMMITMENT_TAG{"PGN-AUDIT-OPENINGS-1"};

// Candidate rule for reports enrolled in the new settlement policy. The stock
// verifier still checks the parent, commitments, actors and signatures.
inline bool HasCompleteAuditOpenings(std::span<const CTxOut> outputs)
{
    std::map<uint256, unsigned> openings;
    for (const auto& out : outputs) {
        const auto event = DecodeNativeAuditEnvelope(out.scriptPubKey);
        if (!event || out.nValue != 0) return false;
        if (event->action == NativeAuditAction::ReportReveal) {
            if (!openings.try_emplace(event->request, 0).second) return false;
        } else if (event->action == NativeAuditAction::Reveal) {
            const auto active = openings.find(event->request);
            if (active == openings.end() || event->slot > 1) return false;
            const unsigned slot = 1U << event->slot;
            if (active->second & slot) return false;
            active->second |= slot;
        } else {
            return false;
        }
    }
    return !openings.empty() && std::all_of(openings.begin(), openings.end(), [](const auto& entry) {
        return entry.second == 3;
    });
}

inline auto AuditOpeningCommitment(const uint256& chain, const uint256& parent,
    const std::vector<CTxOut>& witness)
{
    DataStream bytes;
    bytes << std::string{"PGN_AUDIT_OPENING_BATCH_V1"} << chain << parent << witness;
    return AuditSha({reinterpret_cast<const unsigned char*>(bytes.data()), bytes.size()});
}

inline std::optional<std::vector<CTxOut>> DecodeAuditOpeningWitness(std::span<const std::byte> bytes,
    size_t maximum_bytes)
{
    if (bytes.empty() || bytes.size() > maximum_bytes) return {};
    try {
        DataStream stream{bytes};
        const auto count = ReadCompactSize(stream);
        if (count == 0 || count > MAX_AUDIT_OPENING_OUTPUTS) return {};
        std::vector<CTxOut> witness(count);
        for (auto& output : witness) stream >> output;
        if (!stream.empty() || !HasCompleteAuditOpenings(witness)) return {};
        return witness;
    } catch (const std::exception&) {
        return {};
    }
}

inline std::vector<CTxOut> CollectCompleteAuditOpenings(std::span<const uint256> eligible_anchors,
    std::span<const CTxOut> arrivals)
{
    struct RequestOpenings {
        std::array<const CTxOut*, 3> entries{};
        bool conflicting{};
    };
    std::map<uint256, RequestOpenings> pending;
    for (const auto& out : arrivals) {
        const auto event = DecodeNativeAuditEnvelope(out.scriptPubKey);
        if (!event || out.nValue != 0 ||
            std::find(eligible_anchors.begin(), eligible_anchors.end(), event->parent) == eligible_anchors.end()) continue;
        if (event->action != NativeAuditAction::ReportReveal && event->action != NativeAuditAction::Reveal) continue;
        if (event->slot > 1) continue;
        const size_t role = event->action == NativeAuditAction::ReportReveal ? 0 : 1 + event->slot;
        auto& request = pending[event->request];
        const auto*& existing = request.entries[role];
        if (!existing) {
            existing = &out;
        } else if (existing->scriptPubKey != out.scriptPubKey) {
            request.conflicting = true;
        }
    }
    std::vector<CTxOut> batch;
    for (const auto& [request, openings] : pending) {
        if (openings.conflicting || std::any_of(openings.entries.begin(), openings.entries.end(),
                [](const auto* entry) { return entry == nullptr; })) continue;
        if (batch.size() + openings.entries.size() > MAX_AUDIT_OPENING_OUTPUTS) break;
        for (const auto* entry : openings.entries) batch.push_back(*entry);
    }
    return batch;
}

struct AuditOpeningContext {
    const CBlockIndex* index;
    const NativeAuditLedger* state;
};

template <typename Resolve>
inline bool ApplyCompleteAncestorBoundOpenings(NativeAuditLedger& ledger, const CBlockIndex& parent,
    const uint256& chain, ScriptWorkBudget budget, const std::vector<CTxOut>& outputs, Resolve resolve)
{
    if (outputs.empty() || outputs.size() > MAX_AUDIT_OPENING_OUTPUTS || !HasCompleteAuditOpenings(outputs)) return false;
    std::map<uint256, NativeReportAudit> before;
    try {
        for (const auto& item : outputs) {
            const auto event = DecodeNativeAuditEnvelope(item.scriptPubKey);
            RequireAudit(event.has_value(), "Invalid canonical audit opening");
            const auto context = resolve(event->parent);
            RequireAudit(context.has_value(), "Missing audit opening signing context");
            const auto current = ledger.find(event->request);
            RequireAudit(current != ledger.end(), "Audit opening has no current report");
            before.try_emplace(event->request, current->second);
            ApplyAncestorBoundNativeAuditOpening(ledger, *event, parent, *context->index, *context->state, chain, budget);
        }
    } catch (const std::exception&) {
        for (auto& [request, report] : before) ledger.at(request) = std::move(report);
        return false;
    }
    return true;
}


inline bool VerifyAndApplyAuditOpeningWitness(NativeAuditLedger& ledger, const CBlockIndex& parent,
    const CBlockIndex& anchor, const NativeAuditLedger& anchored_state, const uint256& chain,
    ScriptWorkBudget budget, const Digest& commitment, std::span<const std::byte> bytes, size_t maximum_bytes)
{
    const auto witness = DecodeAuditOpeningWitness(bytes, maximum_bytes);
    if (!witness || AuditOpeningCommitment(chain, parent.GetBlockHash(), *witness) != commitment) return false;
    return ApplyCompleteAncestorBoundOpenings(ledger, parent, chain, budget, *witness,
        [&](const uint256& hash) -> std::optional<AuditOpeningContext> {
            if (hash != anchor.GetBlockHash()) return {};
            return AuditOpeningContext{&anchor, &anchored_state};
        });
}

inline CScript AuditOpeningCommitmentScript(const Digest& commitment,
    std::string_view tag = AUDIT_OPENING_COMMITMENT_TAG)
{
    return CScript{} << OP_RETURN << Bytes{tag.begin(), tag.end()}
                     << Bytes{commitment.begin(), commitment.end()};
}

inline bool IsAuditOpeningCommitment(const CScript& script, std::string_view expected_tag)
{
    auto position = script.begin();
    opcodetype operation;
    Bytes tag;
    return script.GetOp(position, operation) && operation == OP_RETURN &&
           script.GetOp(position, operation, tag) &&
           std::equal(tag.begin(), tag.end(), expected_tag.begin(), expected_tag.end());
}

inline std::optional<Digest> ReadAuditOpeningCoinbaseCommitment(const CTransaction& coinbase,
    std::string_view expected_tag = AUDIT_OPENING_COMMITMENT_TAG)
{
    if (!coinbase.IsCoinBase()) return {};
    std::optional<Digest> commitment;
    for (const auto& out : coinbase.vout) {
        if (!IsAuditOpeningCommitment(out.scriptPubKey, expected_tag)) continue;
        auto position = out.scriptPubKey.begin();
        opcodetype operation;
        Bytes tag, payload;
        Digest root{};
        if (commitment || out.nValue != 0 || !out.scriptPubKey.GetOp(position, operation) ||
            !out.scriptPubKey.GetOp(position, operation, tag) || !out.scriptPubKey.GetOp(position, operation, payload) ||
            payload.size() != root.size() || position != out.scriptPubKey.end()) return {};
        std::copy(payload.begin(), payload.end(), root.begin());
        if (out.scriptPubKey != AuditOpeningCommitmentScript(root, expected_tag)) return {};
        commitment = root;
    }
    return commitment;
}

inline std::optional<Digest> ReadAuditOpeningBlockCommitment(const CBlock& block,
    std::string_view tag = AUDIT_OPENING_COMMITMENT_TAG)
{
    if (block.vtx.empty() || !block.vtx.front()) return {};
    return ReadAuditOpeningCoinbaseCommitment(*block.vtx.front(), tag);
}

inline std::optional<NativeAuditLedger> VerifyAuditOpeningBlock(const CCoinsView& view, const CBlockIndex& parent,
    const CBlock& block, const NativeRequestHistoryArchive& history, const RangePolicyReadBudget& policy,
    const RangeScheduleBudget& schedule, ScriptWorkBudget signature, std::span<const std::byte> witness,
    size_t maximum_bytes)
{
    if (block.hashPrevBlock != parent.GetBlockHash() || witness.empty() || witness.size() > maximum_bytes) return {};
    const auto commitment = ReadAuditOpeningBlockCommitment(block);
    const auto head = view.GetPgnFactHead();
    const auto decoded = DecodeAuditOpeningWitness(witness, maximum_bytes);
    if (!commitment || !head || !decoded || head->tip != parent.GetBlockHash() ||
        AuditOpeningCommitment(head->chain, parent.GetBlockHash(), *decoded) != *commitment) return {};

    struct AnchorReports {
        std::set<uint256> requests;
        const CBlockIndex* index{};
        NativeAuditLedger state;
    };
    std::map<uint256, AnchorReports> anchors;
    for (const auto& out : *decoded) {
        const auto event = DecodeNativeAuditEnvelope(out.scriptPubKey);
        if (!event || event->parent.IsNull()) return {};
        anchors[event->parent].requests.insert(event->request);
    }
    // Replay the authenticated prefix once. Retain only the reports and actor
    // memberships referenced by this witness, even when signing heads differ.
    const auto capture = [&](const NativeAuditLedger& source, const CBlockIndex& index) {
        const auto found = anchors.find(index.GetBlockHash());
        if (found == anchors.end()) return true;
        auto& anchor = found->second;
        anchor.index = &index;
        anchor.state.audit_chain = source.audit_chain;
        anchor.state.audit_operator_rules = source.audit_operator_rules;
        const auto keep_actor = [&](const CScript& script) {
            const Bytes key{script.begin(), script.end()};
            const auto member = source.participants.find(key);
            if (member != source.participants.end()) anchor.state.participants.insert(*member);
        };
        for (const auto& request : anchor.requests) {
            const auto report = source.find(request);
            if (report == source.end()) return false;
            anchor.state.insert(*report);
            keep_actor(report->second.owner);
            for (const auto& job : report->second.jobs) {
                if (job) keep_actor(job->actor);
            }
        }
        return true;
    };
    auto ledger = anchors.size() == 1 && anchors.contains(parent.GetBlockHash())
        ? ReadNativeAuditLedger(view, parent, history, policy, schedule, signature)
        : ReadNativeAuditLedgerWithBlockHook(view, parent, history, policy, schedule, signature,
            [&](const NativeAuditLedger& state, const CBlockIndex& index, const VerifiedNativeRequestBlock&) {
                return capture(state, index);
            });
    if (!ledger || !capture(*ledger, parent) ||
        !ApplyCompleteAncestorBoundOpenings(*ledger, parent, head->chain, signature, *decoded,
            [&](const uint256& hash) -> std::optional<AuditOpeningContext> {
                const auto& anchor = anchors.at(hash);
                if (!anchor.index) return {};
                return AuditOpeningContext{anchor.index, &anchor.state};
            })) return {};
    return ledger;
}

// An out-of-band store for complete, verified witnesses. The key identifies
// immutable bytes; loading the bytes does not grant chain authority.
class AuditOpeningWitnessArchive {
public:
    AuditOpeningWitnessArchive(const fs::path& path, size_t cache_bytes) :
        m_db(DBParams{.path = path, .cache_bytes = cache_bytes}) {}

    std::optional<NativeAuditLedger> VerifyAndStore(const CCoinsView& view, const CBlockIndex& parent,
        const CBlock& block, const NativeRequestHistoryArchive& history, const RangePolicyReadBudget& policy,
        const RangeScheduleBudget& schedule, ScriptWorkBudget signature, std::span<const std::byte> witness,
        size_t maximum_bytes)
    {
        auto state = VerifyAuditOpeningBlock(view, parent, block, history, policy, schedule,
                                            signature, witness, maximum_bytes);
        if (!state) return {};
        const auto root = ReadAuditOpeningBlockCommitment(block);
        if (!root || !StoreImmutable(state->audit_chain, *root, witness)) return {};
        return state;
    }

    std::optional<NativeAuditLedger> VerifyAndStoreDetached(const CCoinsView& view, const CBlockIndex& parent,
        const CBlock& block, const NativeRequestHistoryArchive& history, const RangePolicyReadBudget& policy,
        const RangeScheduleBudget& schedule, ScriptWorkBudget signature, std::span<const std::byte> witness,
        size_t maximum_bytes);

    std::optional<NativeAuditLedger> ReadDetachedIncremental(const CCoinsView& view, const CBlockIndex& parent,
        const NativeRequestHistoryArchive& history, const RangePolicyReadBudget& policy,
        const RangeScheduleBudget& schedule, ScriptWorkBudget signature, size_t maximum_bytes,
        size_t* replayed_blocks = nullptr) const;

    std::optional<Bytes> Read(const uint256& chain, const Digest& commitment, size_t maximum_bytes) const
    {
        Bytes witness;
        if (!m_db.ReadStrict(std::pair{chain, commitment}, witness) || witness.empty() ||
            witness.size() > maximum_bytes) return {};
        return witness;
    }

    // Serving a confirmed witness is separate from admitting a proposal. An
    // orphaned entry may still be on disk but is never served as active data.
    std::optional<Bytes> ReadConfirmed(const CCoinsView& view, const CBlockIndex& tip, int height,
        const CBlock& block, size_t maximum_bytes) const
    {
        const auto scope = ConfirmedScope(view, tip, height, block, AUDIT_OPENING_COMMITMENT_TAG);
        if (!scope) return {};
        const auto& [chain, root] = *scope;
        auto witness = Read(chain, root, maximum_bytes);
        if (!witness) return {};
        const auto decoded = DecodeAuditOpeningWitness(std::as_bytes(std::span{*witness}), maximum_bytes);
        if (!decoded || AuditOpeningCommitment(chain, block.hashPrevBlock, *decoded) != root) return {};
        return witness;
    }

    std::optional<Bytes> ReadConfirmedDetached(const CCoinsView& view, const CBlockIndex& tip, int height,
        const CBlock& block, size_t maximum_bytes) const;

private:
    static std::optional<std::pair<uint256, Digest>> ConfirmedScope(const CCoinsView& view,
        const CBlockIndex& tip, int height, const CBlock& block, std::string_view tag)
    {
        const auto head = view.GetPgnFactHead();
        const auto* active = height >= 0 ? tip.GetAncestor(height) : nullptr;
        if (!tip.phashBlock || !head || !head->Valid() || head->tip != tip.GetBlockHash() ||
            head->tip != view.GetBestBlock() || !active || !active->phashBlock ||
            !active->IsValid(BLOCK_VALID_SCRIPTS) || active->GetBlockHash() != block.GetHash() ||
            std::any_of(block.vtx.begin(), block.vtx.end(), [](const auto& tx) { return !tx; })) return {};
        bool mutated = false;
        if (BlockMerkleRoot(block, &mutated) != block.hashMerkleRoot || mutated) return {};
        const auto root = ReadAuditOpeningBlockCommitment(block, tag);
        if (!root) return {};
        return std::pair{head->chain, *root};
    }

    bool StoreImmutable(const uint256& chain, const Digest& root, std::span<const std::byte> witness)
    {
        const auto key = std::pair{chain, root};
        const auto* bytes = reinterpret_cast<const unsigned char*>(witness.data());
        const Bytes incoming{bytes, bytes + witness.size()};
        Bytes existing;
        if (m_db.ReadStrict(key, existing)) return existing == incoming;
        m_db.Write(key, incoming, /*fSync=*/true);
        return true;
    }

    CDBWrapper m_db;
    mutable native_audit_replay_detail::Snapshot<native_audit_replay_detail::NoExtraState, size_t> m_detached_replay;
};

} // namespace pgn::core::audit_opening_candidate
