// MIT. Native branch binding for compact Gold audit proofs.
#pragma once

#include "native_compact_gold_audit_wire.h"

#include <chain.h>
#include <coins.h>
#include <hash.h>
#include <pgn/request_history_archive.h>

namespace pgn::core::compact_gold_audit {

inline constexpr std::string_view ReportBatchTag{"PGN-GOLD-AUDIT-REPORTS-1"};

inline uint256 GoldSeedFactKey(const uint256& chain, const uint256& block)
{
    HashWriter writer{TaggedHash("PGN/GOLD/AUDIT-SEED-FACT/1")};
    return (writer << chain << block).GetHash();
}

inline CScript BuildReportBatchRootScript(const Hash& root)
{
    if (uint256{root}.IsNull()) throw std::invalid_argument("Missing Gold audit report root");
    return CScript{} << OP_RETURN << std::vector<uint8_t>{ReportBatchTag.begin(),ReportBatchTag.end()}
                     << std::vector<uint8_t>{root.begin(),root.end()};
}

inline std::optional<Hash> ReadReportBatchRoot(const CTransaction& coinbase)
{
    std::optional<Hash> result;
    for (const auto& output : coinbase.vout) {
        const auto& script = output.scriptPubKey;
        CScript::const_iterator cursor;
        opcodetype op;
        if (!wire_detail::IsTag(script,cursor,op,ReportBatchTag)) continue;
        std::vector<uint8_t> root;
        if (result || output.nValue != 0 || op != ReportBatchTag.size() ||
            size_t(script.end()-cursor) != 1+sizeof(Hash) ||
            !script.GetOp(cursor,op,root) || op != sizeof(Hash) || root.size() != sizeof(Hash) ||
            cursor != script.end()) return {};
        Hash digest;
        std::copy(root.begin(),root.end(),digest.begin());
        if (uint256{digest}.IsNull()) return {};
        result = digest;
    }
    return result;
}

struct BranchAnchors {
    uint256 report_parent;
    uint256 report_block;
    uint256 seed_block;
    uint256 seed_material;
    Hash report_root;
};

// This reads a coinbase authenticated by the local chain and a derived fact
// recorded when the seed's exact Gold proof was accepted. Neither input is
// supplied by a remote gateway. The seed is determined by Gold mathematics,
// so alternate header times or transaction order cannot change the sample.
inline std::optional<BranchAnchors> ReadBranchAnchors(const CCoinsView& view,
    const CBlockIndex& authenticated_tip, const CBlockIndex& parent, const NativeRequestHistoryArchive& history,
    RequestHistoryArchiveBudget archive, const ReceiptEntry& entry)
{
    const auto head = view.GetPgnFactHead();
    if (!head || !head->Valid() || !authenticated_tip.phashBlock || head->tip != authenticated_tip.GetBlockHash() ||
        head->tip != view.GetBestBlock() || parent.nHeight < 0 || parent.nHeight > authenticated_tip.nHeight ||
        authenticated_tip.GetAncestor(parent.nHeight) != &parent ||
        entry.report_height <= 0 || int64_t(entry.seed_height) != int64_t(entry.report_height)+1 ||
        entry.seed_height > parent.nHeight) return {};
    const auto* report = parent.GetAncestor(entry.report_height);
    const auto* seed = parent.GetAncestor(entry.seed_height);
    if (!report || !seed || !report->pprev || !report->pprev->phashBlock || !report->phashBlock || !seed->phashBlock ||
        seed->pprev != report || !report->IsValid(BLOCK_VALID_SCRIPTS) || !seed->IsValid(BLOCK_VALID_SCRIPTS)) return {};
    const auto stored = history.Load(view,authenticated_tip,entry.report_height,archive).block;
    if (!stored || !stored->Coinbase() || stored->Block() != report->GetBlockHash() || stored->Chain() != head->chain)
        return {};
    const auto root = ReadReportBatchRoot(*stored->Coinbase());
    const auto seed_claim = view.GetPgnFact(GoldSeedFactKey(head->chain,seed->GetBlockHash()));
    if (!root || !seed_claim || seed_claim->work.IsNull() || seed_claim->block != seed->GetBlockHash()) return {};
    return BranchAnchors{report->pprev->GetBlockHash(),report->GetBlockHash(),seed->GetBlockHash(),
                         seed_claim->work,*root};
}

} // namespace pgn::core::compact_gold_audit

