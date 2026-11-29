// Included inside pgn::core, after the native audit envelopes are defined.
inline constexpr std::string_view CompactAuditOpeningTag{"PGN-AUDIT-OPENINGS-1"};
inline constexpr std::string_view DetachedAuditSettlementTag{"PGN-AUDIT-SETTLEMENT-1"};
inline constexpr size_t CompactAuditOpeningMaxBytes = 1 << 20;
using CompactAuditOpeningRoot = std::array<unsigned char, 32>;

inline bool CompactAuditOpeningActive(const uint256& chain, const CBlockIndex& parent)
{
    static const auto genesis = *uint256::FromHex("710b38654faa9f45a759ef589e818839dcc775ceebe16f7830a306ed6f8fd314");
    static const auto historical_parent = *uint256::FromHex("30629f1b11075d162dedf7342b9ca733cd429f29ef558d06586777ae2b042593");
    static const auto historical_fork = *uint256::FromHex("2f1be60321fada24bfbdfb47a53569c427cf96b18deac635165114ec74233b60");
    static const auto clean_test_fork = *uint256::FromHex("3f7db07f8ed1920ae4848cd2d016512a2633e0f36ca51cb862ca7b7d74864978");
    if (chain == *uint256::FromHex("6946ce3f375015d9d46be327f5039a1fd80f40a7bf0cc8c167d309232a2f66da"))
        return parent.phashBlock && parent.GetAncestor(0)->GetBlockHash() == chain;
    if (chain != genesis || !parent.phashBlock) return false;
    const auto on_branch = [&parent](int height, const uint256& hash) {
        const auto* anchor = parent.GetAncestor(height);
        return anchor && anchor->phashBlock && anchor->GetBlockHash() == hash;
    };
    return (parent.nHeight == 22585 && parent.GetBlockHash() == historical_parent) ||
        on_branch(22586, historical_fork) || on_branch(1, clean_test_fork);
}

inline bool IsAuditWitnessTag(const CScript& script, std::string_view expected)
{
    auto pos = script.begin();
    opcodetype op;
    Bytes tag;
    return script.GetOp(pos, op) && op == OP_RETURN && script.GetOp(pos, op, tag) &&
           std::equal(tag.begin(), tag.end(), expected.begin(), expected.end());
}

inline bool IsCompactAuditOpening(const CScript& script)
{
    return IsAuditWitnessTag(script, CompactAuditOpeningTag) || IsAuditWitnessTag(script, DetachedAuditSettlementTag);
}

inline bool IsDetachedAuditSettlement(const CTransaction& coinbase)
{
    return std::any_of(coinbase.vout.begin(), coinbase.vout.end(), [](const auto& out) {
        return IsAuditWitnessTag(out.scriptPubKey, DetachedAuditSettlementTag);
    });
}

inline std::optional<CompactAuditOpeningRoot> CompactAuditOpeningCommitment(const CTransaction& coinbase)
{
    std::optional<CompactAuditOpeningRoot> root;
    for (const auto& out : coinbase.vout) {
        if (IsNativeAuditScript(out.scriptPubKey)) return {};
        if (!IsCompactAuditOpening(out.scriptPubKey)) continue;
        auto pos = out.scriptPubKey.begin();
        opcodetype op;
        Bytes tag, payload;
        CompactAuditOpeningRoot value;
        if (root || out.nValue != 0 || !out.scriptPubKey.GetOp(pos, op) ||
            !out.scriptPubKey.GetOp(pos, op, tag) || !out.scriptPubKey.GetOp(pos, op, payload) ||
            pos != out.scriptPubKey.end() || payload.size() != value.size() ||
            out.scriptPubKey != (CScript{} << OP_RETURN << tag << payload)) return {};
        std::copy(payload.begin(), payload.end(), value.begin());
        root = value;
    }
    return root;
}

inline CompactAuditOpeningRoot HashCompactAuditOpenings(const uint256& chain, const uint256& parent,
    std::span<const unsigned char> witness, bool detached = false)
{
    DataStream prefix;
    prefix << std::string{detached ? "PGN_DETACHED_AUDIT_BLOCK_V1" : "PGN_AUDIT_OPENING_BATCH_V1"} << chain << parent;
    CompactAuditOpeningRoot hash;
    CSHA256{}.Write(reinterpret_cast<const unsigned char*>(prefix.data()), prefix.size())
        .Write(witness.data(), witness.size()).Finalize(hash.data());
    return hash;
}

enum class CompactAuditOpeningStatus { Absent, Waiting, Invalid, Available, Detached };

std::optional<std::vector<CTxOut>> DecodeNativeDetachedAuditOutputs(std::span<const unsigned char> witness);
bool ApplyNativeDetachedAudit(NativeAuditLedger& ledger, const CBlockIndex& parent,
    const CTransaction& coinbase, const uint256& chain, ScriptWorkBudget budget,
    std::span<const unsigned char> witness);
bool ApplyBranchAuditSettlement(NativeAuditLedger&, const CCoinsView&, const CBlockIndex& authenticated_tip,
    const CBlockIndex& parent, const CTransaction&, const uint256&, const NativeRequestHistoryArchive&,
    const RangePolicyReadBudget&, const RangeScheduleBudget&, ScriptWorkBudget, std::span<const unsigned char>);
bool VerifyNativeDetachedAuditBlock(const CCoinsView& view, const CBlockIndex& parent, const CBlock& block,
    const NativeRequestHistoryArchive& archive, const RangePolicyReadBudget& policy,
    const RangeScheduleBudget& schedule, ScriptWorkBudget signature, std::span<const unsigned char> witness);

struct NativeAuditInputs {
    CompactAuditOpeningStatus status;
    std::span<const CTxOut> legacy;
    std::vector<CTxOut> compact;
    Bytes detached{};

    std::span<const CTxOut> Outputs() const
    {
        return status == CompactAuditOpeningStatus::Absent ? legacy : std::span<const CTxOut>{compact};
    }

    bool Ready() const
    {
        return status == CompactAuditOpeningStatus::Absent || status == CompactAuditOpeningStatus::Available ||
            status == CompactAuditOpeningStatus::Detached;
    }
};

inline NativeAuditInputs ReadNativeAuditInputs(const CTransaction& coinbase, const uint256& chain,
    const CBlockIndex& parent, const NativeRequestHistoryArchive& history)
{
    if (std::none_of(coinbase.vout.begin(), coinbase.vout.end(), [](const auto& out) {
            return IsCompactAuditOpening(out.scriptPubKey);
        }) || !CompactAuditOpeningActive(chain, parent))
        return {CompactAuditOpeningStatus::Absent, coinbase.vout, {}};
    const auto root = CompactAuditOpeningCommitment(coinbase);
    if (!root) return {CompactAuditOpeningStatus::Invalid, {}, {}};
    auto witness = history.LoadCompactAuditOpenings(chain, *root);
    const bool detached = IsDetachedAuditSettlement(coinbase);
    if (!witness || witness->empty() || witness->size() > CompactAuditOpeningMaxBytes ||
        HashCompactAuditOpenings(chain, parent.GetBlockHash(), *witness, detached) != *root)
        return {CompactAuditOpeningStatus::Waiting, {}, {}};
    if (detached) {
        auto outputs = DecodeNativeDetachedAuditOutputs(*witness);
        if (!outputs) return {CompactAuditOpeningStatus::Invalid, {}, {}};
        return {CompactAuditOpeningStatus::Detached, {}, std::move(*outputs), std::move(*witness)};
    }
    try {
        DataStream stream{std::span<const unsigned char>{*witness}};
        const auto count = ReadCompactSize(stream);
        if (count == 0 || count > 256 || count % 3 != 0) return {CompactAuditOpeningStatus::Invalid, {}, {}};
        std::vector<CTxOut> outputs(count);
        std::set<uint256> requests;
        constexpr std::array actions{NativeAuditAction::ReportReveal, NativeAuditAction::Reveal, NativeAuditAction::Reveal};
        constexpr std::array<uint8_t, 3> slots{0, 0, 1};
        uint256 request;
        for (size_t i = 0; i < outputs.size(); ++i) {
            stream >> outputs[i];
            const auto event = DecodeNativeAuditEnvelope(outputs[i].scriptPubKey);
            const auto part = i % 3;
            if (!event || outputs[i].nValue || event->parent != parent.GetBlockHash() ||
                event->action != actions[part] || event->slot != slots[part])
                return {CompactAuditOpeningStatus::Invalid, {}, {}};
            if (part == 0) {
                request = event->request;
                if (!requests.insert(request).second) return {CompactAuditOpeningStatus::Invalid, {}, {}};
            } else if (event->request != request) {
                return {CompactAuditOpeningStatus::Invalid, {}, {}};
            }
        }
        if (!stream.empty()) return {CompactAuditOpeningStatus::Invalid, {}, {}};
        return {CompactAuditOpeningStatus::Available, {}, std::move(outputs)};
    } catch (const std::exception&) {
        return {CompactAuditOpeningStatus::Invalid, {}, {}};
    }
}

inline void RequireFreshCompactOpening(const NativeAuditLedger& ledger, const NativeAuditEvent& event)
{
    if (event.action != NativeAuditAction::ReportReveal) return;
    const auto found = ledger.find(event.request);
    RequireAudit(found != ledger.end() && !found->second.expected &&
        std::all_of(found->second.jobs.begin(), found->second.jobs.end(), [](const auto& job) {
            return job && job->stage == NativeAuditJob::Committed && !job->commitment.empty();
        }), "Compact opening must close a previously undisclosed report with both commitments");
}
