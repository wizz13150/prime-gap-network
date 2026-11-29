#pragma once

#include "native_audit_opening_witness.h"

#include <array>
#include <span>

namespace pgn::core::audit_opening_candidate {

// Assignment 0, commitment 0, assignment 1, commitment 1, owner opening,
// answer 0 and answer 1. The owner separately acknowledges the first four
// signed envelopes before opening the report.
using DetachedAuditTranscript = std::array<CTxOut, 7>;
constexpr std::string_view DETACHED_AUDIT_COMMITMENT_TAG{"PGN-AUDIT-SETTLEMENT-1"};

struct DetachedAuditReceipt {
    int32_t signing_height{};
    DetachedAuditTranscript transcript;
    Bytes owner_release;

    SERIALIZE_METHODS(DetachedAuditReceipt, obj)
    {
        READWRITE(obj.signing_height);
        for (auto& event : obj.transcript) READWRITE(event);
        READWRITE(obj.owner_release);
    }
};

inline Digest DetachedAuditBlockCommitment(const uint256& chain, const uint256& parent,
    std::span<const std::byte> witness)
{
    DataStream prefix;
    prefix << std::string{"PGN_DETACHED_AUDIT_BLOCK_V1"} << chain << parent;
    Digest root;
    CSHA256{}.Write(reinterpret_cast<const unsigned char*>(prefix.data()), prefix.size())
        .Write(reinterpret_cast<const unsigned char*>(witness.data()), witness.size()).Finalize(root.data());
    return root;
}

inline uint256 DetachedAuditReleaseIdentity(const uint256& chain, const uint256& anchor,
    const uint256& report_root, const DetachedAuditTranscript& transcript)
{
    DataStream message;
    message << std::string{"PGN_DETACHED_AUDIT_RELEASE_V1"} << chain << anchor << report_root;
    for (const auto& out : std::span{transcript}.first<4>()) message << out;
    return *uint256::FromHex(HexStr(AuditSha({reinterpret_cast<const unsigned char*>(message.data()), message.size()})));
}

// Private candidate for a successful closure. The input ledger belongs to
// the proposed block parent and comes from authenticated native replay.
inline bool ApplyDetachedAuditTranscript(NativeAuditLedger& ledger, const CBlockIndex& parent,
    const CBlockIndex& signing_head, const uint256& chain, ScriptWorkBudget budget,
    const DetachedAuditTranscript& transcript, const Bytes& owner_release,
    const VerifiedGenesisAuditSeed* genesis_seed=nullptr)
{
    using Action = NativeAuditAction;
    constexpr std::array actions{Action::Assign, Action::Commit, Action::Assign, Action::Commit,
                                 Action::ReportReveal, Action::Reveal, Action::Reveal};
    constexpr std::array<uint8_t, actions.size()> slots{0, 0, 1, 1, 0, 0, 1};
    const auto* anchor = parent.GetAncestor(signing_head.nHeight);
    if (!anchor || anchor->GetBlockHash() != signing_head.GetBlockHash() ||
        ledger.audit_chain != chain || owner_release.empty()) return false;

    std::array<NativeAuditEvent, actions.size()> events;
    for (size_t i = 0; i < events.size(); ++i) {
        const auto& out = transcript[i];
        auto event = DecodeNativeAuditEnvelope(out.scriptPubKey);
        if (!event || out.nValue != 0 || event->action != actions[i] ||
            event->slot != slots[i] || event->parent != anchor->GetBlockHash() ||
            (i != 0 && event->request != events[0].request)) return false;
        events[i] = std::move(*event);
    }
    const auto report = ledger.find(events[0].request);
    if (report == ledger.end() || report->second.jobs[0] || report->second.jobs[1] ||
        report->second.expected ||
        (genesis_seed ? report->second.report.height != parent.nHeight :
            report->second.report.height >= anchor->nHeight)) return false;
    const auto& context = report->second;
    const auto identity = DetachedAuditReleaseIdentity(chain, anchor->GetBlockHash(),
                                                       context.report.commitment.root, transcript);
    if (!VerifyScriptWork({chain, identity, anchor->GetBlockHash()}, context.owner, owner_release, budget).proof) return false;

    auto before = context;
    try {
        // Stock validation checks selection and signatures. Its lease is
        // derived from the signing head, so delaying settlement cannot renew it.
        for (const auto& event : std::span{events}.first<4>()) {
            if (genesis_seed)
                native_audit_opening_detail::ApplyAtSigningParent(ledger, event, parent, *anchor, chain, budget, genesis_seed);
            else ApplyNativeAuditEvent(ledger, event, *anchor, chain, budget);
        }
        for (const auto& job : report->second.jobs) {
            RequireAudit(job && !NativeAuditAssignmentExpired(*job, parent.nHeight, parent.GetMedianTimePast()),
                         "Detached audit transcript expired before settlement");
        }
        for (const auto& event : std::span{events}.subspan<4>()) {
            native_audit_opening_detail::ApplyAtSigningParent(ledger, event, parent, *anchor, chain, budget, genesis_seed);
        }
        RequireAudit(NativeAuditReportQualified(ledger, report->second), "Detached audit did not qualify");
    } catch (const std::exception&) {
        report->second = std::move(before);
        return false;
    }
    return true;
}

namespace detached_audit_detail {

// The caller owns a scratch replay ledger and discards it on failure.
inline bool ApplyWitness(NativeAuditLedger& ledger, const CBlockIndex& parent,
    const CTransaction& coinbase, const uint256& chain, ScriptWorkBudget signature,
    std::span<const std::byte> witness)
{
    for (const auto& out : coinbase.vout) {
        if (IsNativeAuditScript(out.scriptPubKey)) return false;
    }
    try {
        DataStream stream{witness};
        const auto count = ReadCompactSize(stream);
        constexpr size_t minimum_receipt_bytes = sizeof(int32_t) +
            std::tuple_size_v<DetachedAuditTranscript> * (sizeof(CAmount) + 1) + 1;
        if (count == 0 || count > stream.size() / minimum_receipt_bytes) return false;
        std::set<uint256> seen;
        for (uint64_t i = 0; i < count; ++i) {
            DetachedAuditReceipt receipt;
            stream >> receipt;
            const auto first = DecodeNativeAuditEnvelope(receipt.transcript.front().scriptPubKey);
            if (receipt.signing_height < 0 || receipt.signing_height > parent.nHeight ||
                !first || !seen.insert(first->request).second) return false;
            const auto* anchor = parent.GetAncestor(receipt.signing_height);
            if (!anchor || !ApplyDetachedAuditTranscript(ledger, parent, *anchor, chain, signature,
                    receipt.transcript, receipt.owner_release)) return false;
        }
        return stream.empty();
    } catch (const std::exception&) {
        return false;
    }
}

} // namespace detached_audit_detail

inline bool ApplyConfirmedDetachedAudit(NativeAuditLedger& ledger, const CBlockIndex& prior,
    const VerifiedNativeRequestBlock& entry, ScriptWorkBudget signature, const AuditOpeningWitnessArchive* proofs,
    size_t maximum_bytes)
{
    const auto& coinbase = *entry.Coinbase();
    if (std::none_of(coinbase.vout.begin(), coinbase.vout.end(), [](const auto& out) {
            return IsAuditOpeningCommitment(out.scriptPubKey, DETACHED_AUDIT_COMMITMENT_TAG);
        })) return true;
    if (!proofs) return false;
    const auto root = ReadAuditOpeningCoinbaseCommitment(coinbase, DETACHED_AUDIT_COMMITMENT_TAG);
    if (!root) return false;
    const auto& chain = entry.Chain();
    const auto stored = proofs->Read(chain, *root, maximum_bytes);
    if (!stored) return false;
    const auto witness = std::as_bytes(std::span{*stored});
    return *root == DetachedAuditBlockCommitment(chain, prior.GetBlockHash(), witness) &&
        detached_audit_detail::ApplyWitness(ledger, prior, coinbase, chain, signature, witness);
}

inline std::optional<NativeAuditLedger> ReadDetachedAuditLedger(const CCoinsView& view, const CBlockIndex& parent,
    const NativeRequestHistoryArchive& history, const RangePolicyReadBudget& policy,
    const RangeScheduleBudget& schedule, ScriptWorkBudget signature,
    const AuditOpeningWitnessArchive* proofs, size_t maximum_bytes)
{
    const auto head = view.GetPgnFactHead();
    if (!head || head->tip != parent.GetBlockHash()) return {};
    return ReadNativeAuditLedgerWithBlockHook(view, parent, history, policy, schedule, signature,
        [&](NativeAuditLedger& ledger, const CBlockIndex& prior, const VerifiedNativeRequestBlock& entry) {
            return ApplyConfirmedDetachedAudit(ledger, prior, entry, signature, proofs, maximum_bytes);
        });
}

inline std::optional<NativeAuditLedger> AuditOpeningWitnessArchive::ReadDetachedIncremental(const CCoinsView& view,
    const CBlockIndex& parent, const NativeRequestHistoryArchive& history, const RangePolicyReadBudget& policy,
    const RangeScheduleBudget& schedule, ScriptWorkBudget signature, size_t maximum_bytes, size_t* replayed_blocks) const
{
    using namespace native_audit_replay_detail;
    if (replayed_blocks) *replayed_blocks = 0;
    auto result = ReadIncremental(view, parent, history, policy, schedule, signature, m_detached_replay, maximum_bytes,
        [&](NativeAuditLedger& ledger, const CBlockIndex& prior, const VerifiedNativeRequestBlock& entry, NoExtraState&) {
            if (replayed_blocks) ++*replayed_blocks;
            return ApplyConfirmedDetachedAudit(ledger, prior, entry, signature, this, maximum_bytes);
        }, [](const NoExtraState&) -> std::optional<size_t> { return 0; },
        16 * 1024 * 1024, ReplayCacheStorage::MemoryOnly);
    if (!result) return {};
    return std::move(result->audits);
}

enum class DetachedAuditBlockStatus {
    NoCommitment,
    WaitingForWitness,
    WrongWitness,
    HistoryUnavailable,
    InvalidCandidate,
    Verified
};

struct DetachedAuditBlockCheck {
    DetachedAuditBlockStatus status;
    std::optional<Digest> commitment;
    std::optional<NativeAuditLedger> ledger;
};

inline DetachedAuditBlockCheck CheckDetachedAuditBlock(const CCoinsView& view, const CBlockIndex& parent,
    const CBlock& block, const NativeRequestHistoryArchive& history, const RangePolicyReadBudget& policy,
    const RangeScheduleBudget& schedule, ScriptWorkBudget signature, std::span<const std::byte> witness,
    size_t maximum_bytes, const AuditOpeningWitnessArchive* proofs = nullptr)
{
    if (!parent.phashBlock || block.hashPrevBlock != parent.GetBlockHash() ||
        block.vtx.empty() || !block.vtx.front() ||
        !block.vtx.front()->IsCoinBase() ||
        std::any_of(block.vtx.begin(), block.vtx.end(), [](const auto& tx) { return !tx; })) {
        return {DetachedAuditBlockStatus::InvalidCandidate, {}, {}};
    }
    bool mutated = false;
    if (BlockMerkleRoot(block, &mutated) != block.hashMerkleRoot || mutated)
        return {DetachedAuditBlockStatus::InvalidCandidate, {}, {}};
    if (std::none_of(block.vtx.front()->vout.begin(), block.vtx.front()->vout.end(), [](const auto& out) {
            return IsAuditOpeningCommitment(out.scriptPubKey, DETACHED_AUDIT_COMMITMENT_TAG);
        })) return {DetachedAuditBlockStatus::NoCommitment, {}, {}};
    const auto head = view.GetPgnFactHead();
    const auto root = ReadAuditOpeningBlockCommitment(block, DETACHED_AUDIT_COMMITMENT_TAG);
    if (!root) return {DetachedAuditBlockStatus::InvalidCandidate, {}, {}};
    if (!head || !head->Valid() || !parent.IsValid(BLOCK_VALID_SCRIPTS) ||
        head->tip != parent.GetBlockHash() || view.GetBestBlock() != head->tip)
        return {DetachedAuditBlockStatus::HistoryUnavailable, root, {}};
    if (witness.empty()) return {DetachedAuditBlockStatus::WaitingForWitness, root, {}};
    if (witness.size() > maximum_bytes ||
        *root != DetachedAuditBlockCommitment(head->chain, parent.GetBlockHash(), witness))
        return {DetachedAuditBlockStatus::WrongWitness, root, {}};
    auto ledger = proofs ? proofs->ReadDetachedIncremental(view, parent, history, policy, schedule, signature,
                                               maximum_bytes)
                         : ReadDetachedAuditLedger(view, parent, history, policy, schedule, signature,
                                               nullptr, maximum_bytes);
    if (!ledger) return {DetachedAuditBlockStatus::HistoryUnavailable, root, {}};
    if (!detached_audit_detail::ApplyWitness(*ledger, parent, *block.vtx.front(),
            head->chain, signature, witness))
        return {DetachedAuditBlockStatus::InvalidCandidate, root, {}};
    return {DetachedAuditBlockStatus::Verified, root, std::move(ledger)};
}

inline std::optional<NativeAuditLedger> VerifyDetachedAuditBlock(const CCoinsView& view, const CBlockIndex& parent,
    const CBlock& block, const NativeRequestHistoryArchive& history, const RangePolicyReadBudget& policy,
    const RangeScheduleBudget& schedule, ScriptWorkBudget signature, std::span<const std::byte> witness,
    size_t maximum_bytes, const AuditOpeningWitnessArchive* proofs = nullptr)
{
    return CheckDetachedAuditBlock(view, parent, block, history, policy, schedule, signature,
                                   witness, maximum_bytes, proofs).ledger;
}

inline std::optional<NativeAuditLedger> AuditOpeningWitnessArchive::VerifyAndStoreDetached(const CCoinsView& view,
    const CBlockIndex& parent, const CBlock& block, const NativeRequestHistoryArchive& history,
    const RangePolicyReadBudget& policy, const RangeScheduleBudget& schedule, ScriptWorkBudget signature,
    std::span<const std::byte> witness, size_t maximum_bytes)
{
    auto state = VerifyDetachedAuditBlock(view, parent, block, history, policy, schedule, signature,
                                         witness, maximum_bytes, this);
    if (!state) return {};
    const auto root = ReadAuditOpeningBlockCommitment(block, DETACHED_AUDIT_COMMITMENT_TAG);
    if (!root || !StoreImmutable(state->audit_chain, *root, witness)) return {};
    return state;
}

inline std::optional<Bytes> AuditOpeningWitnessArchive::ReadConfirmedDetached(const CCoinsView& view,
    const CBlockIndex& tip, int height, const CBlock& block, size_t maximum_bytes) const
{
    const auto scope = ConfirmedScope(view, tip, height, block, DETACHED_AUDIT_COMMITMENT_TAG);
    if (!scope) return {};
    const auto& [chain, root] = *scope;
    auto witness = Read(chain, root, maximum_bytes);
    if (!witness || DetachedAuditBlockCommitment(chain, block.hashPrevBlock,
            std::as_bytes(std::span{*witness})) != root) return {};
    return witness;
}

} // namespace pgn::core::audit_opening_candidate
