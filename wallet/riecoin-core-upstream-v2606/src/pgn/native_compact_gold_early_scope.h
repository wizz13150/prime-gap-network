// MIT. Authenticate the ticket and its audit roles at the challenge anchor.
#pragma once

#include "native_compact_gold_early_wire.h"
#include "native_compact_gold_genesis.h"
#include "native_gold_lease_epoch.h"
#include "native_gold_open_audit.h"

#include <algorithm>
#include <array>
#include <deque>
#include <map>
#include <mutex>
#include <utility>
#include <vector>

namespace pgn::core::compact_gold_audit {

// The Gold owner of each block, by block hash, for the auditor draw. A block's
// coinbase never changes, so an entry stays true on every branch; a receipt then
// reads at most the coinbases it has not seen yet instead of 288 of them.
class GoldWorkOwnerCache
{
public:
    static constexpr size_t Capacity{8192};

    // nullopt: not cached. A cached block without a Gold claim holds an empty script.
    std::optional<CScript> Find(const uint256& block) const
    {
        std::lock_guard lock{m_mutex};
        const auto found = m_owners.find(block);
        if (found == m_owners.end()) return std::nullopt;
        return found->second;
    }

    void Store(const uint256& block, const CScript& owner)
    {
        std::lock_guard lock{m_mutex};
        if (!m_owners.emplace(block, owner).second) return;
        m_order.push_back(block);
        while (m_order.size() > Capacity) {
            m_owners.erase(m_order.front());
            m_order.pop_front();
        }
    }

    size_t Size() const
    {
        std::lock_guard lock{m_mutex};
        return m_owners.size();
    }

private:
    mutable std::mutex m_mutex;
    std::map<uint256, CScript> m_owners;
    std::deque<uint256> m_order;
};

inline GoldWorkOwnerCache& SharedGoldWorkOwners()
{
    static GoldWorkOwnerCache cache;
    return cache;
}

inline bool OpenEarlyGoldAuditAnswers(const uint256& chain, const CBlockIndex& parent)
{
    // This fresh chain starts with the existing open answer rule.
    // Historical Gold keeps its original activation height.
    if (IsPrivateDerivedV4Genesis(chain)) return parent.nHeight >= 0;
    constexpr int32_t first_height{294};
    static const auto gold_testnet = *uint256::FromHex(
        "2a3185e952adac47d6b3859f89ebf5972bfa12ff62a5944f1d61659e2ae1d62b");
    return chain == gold_testnet && parent.nHeight >= first_height - 1;
}

inline bool EarlyGoldAnswerAllowed(const audit_opening_candidate::VerifiedTicketLanes& plan,
                                   const GoldClaim& report, const CScript& actor, bool open_answers)
{
    if (report.lease && actor == report.owner) return true;
    if (plan.Range(actor, 0)) return true;
    // The receipt still requires a valid native signature on the exact slot.
    return open_answers && actor != report.owner && !actor.empty() && !actor.IsUnspendable();
}

inline bool SameGoldReport(const GoldClaim& claimed, const GoldClaim& audited)
{
    if (claimed.request != audited.request || claimed.range != audited.range || claimed.round != audited.round ||
        claimed.owner != audited.owner || claimed.proof.count_root != audited.proof.count_root ||
        claimed.proof.scientific_root != audited.proof.scientific_root ||
        claimed.lease.has_value() != audited.lease.has_value()) return false;
    return !claimed.lease || GoldClaimLeaseBinding(*claimed.lease) == GoldClaimLeaseBinding(*audited.lease);
}

// Issuer-free chains: the claim is already on this branch, in the block just
// before the anchor (the beacon), with the same report; the two answers come
// from drawn authors (native_gold_open_audit.h). Reads the coinbases of the
// draw.work_blocks blocks before the claim, each at most once per process.
// The claim in `claimed_at` and the auditor draw on the beacon that follows it.
// Shared by block validation and getpgngoldauditdraw, so a node computes its own
// draw exactly as the chain checks it.
struct OpenGoldAudit {
    GoldClaim claim;
    GoldAuditDraw draw;
    std::optional<Hash> report_root; // The report batch root of the claim block's coinbase.
    const CBlockIndex* claimed_at{}; // The block that holds the audited report.
};

// The blocks whose report an audit anchored on `anchor` may read: the anchor itself once the audits open on the
// report's own block (ClaimAnchorActive), and the block before it for a claim older than that height. At the
// height itself both are read: the report's place under the block's root, or its Gold, tells which.
inline std::array<const CBlockIndex*, 2> AuditClaimBlocks(const CBlockIndex& anchor, const GoldChainRules& rules)
{
    const bool own = ClaimAnchorActive(rules, anchor.nHeight);
    const bool before = !own || anchor.nHeight == rules.claim_anchor_from;
    return {own ? &anchor : nullptr, before ? anchor.pprev : nullptr};
}

// audited_owner: the owner of the audited report when it is not the block's Gold (ReadOpenReportAudit).
// The draw leaves out the audited report's owner, as it leaves out the Gold's miner.
// work_end: the draw reads the Gold work of the blocks below this height; 0 is the claim block. An audit opened
// before its report's block (PriorAnchorAllowed) reads the work up to its anchor, known before that block.
// ranking: false for a caller that only judges the two answers. Once the auditors are free, any author passes whatever
// the order (GoldAuditorDrawn), and the order is not made.
inline std::optional<OpenGoldAudit> ReadOpenGoldAudit(const CCoinsView& view, const CBlockIndex& parent,
    const CBlockIndex& claimed_at, const uint256& beacon, const NativeRequestHistoryArchive& history,
    const uint256& chain, RequestHistoryArchiveBudget archive, ScriptWorkBudget signatures,
    const CScript* audited_owner = nullptr, int32_t work_end = 0, bool ranking = true)
{
    if (!claimed_at.phashBlock || parent.GetAncestor(claimed_at.nHeight) != &claimed_at) return std::nullopt;
    const WireBudget wire{MAX_BLOCK_WEIGHT / WITNESS_SCALE_FACTOR, 1, signatures};
    const auto carrier = history.Load(view, parent, claimed_at.nHeight, archive).block;
    if (!carrier || !carrier->Coinbase() || carrier->Block() != claimed_at.GetBlockHash()) return std::nullopt;
    auto claimed = ReadGoldClaim(*carrier->Coinbase(), wire);
    if (!claimed) return std::nullopt;
    const auto fact = view.GetPgnFact(GoldPhysicalClaimKey(chain, claimed->range));
    if (!fact || fact->block != claimed_at.GetBlockHash()) return std::nullopt;
    const auto rules = GoldChainRulesFor(chain).draw;
    const int32_t end = work_end > 0 ? std::min(work_end, claimed_at.nHeight) : claimed_at.nHeight;
    if (GoldAuditDraw unranked{rules}; !ranking) {
        SetSoloBootstrap(unranked, claimed_at.nHeight);
        if (rules.free_from_height > 0 && claimed_at.nHeight >= rules.free_from_height)
            return OpenGoldAudit{std::move(*claimed), std::move(unranked), ReadReportBatchRoot(*carrier->Coinbase()), &claimed_at};
    }
    const CScript& left_out = audited_owner ? *audited_owner : claimed->owner;
    // The audits of one block share a few draws. A draw depends on nothing but these five: the block names every
    // block below it, and with them their Golds.
    struct Drawn { uint256 chain, claimed_at, beacon; int32_t end; CScript owner; GoldAuditDraw draw; };
    thread_local std::vector<Drawn> recent;
    thread_local size_t oldest{0};
    for (const auto& known : recent) {
        if (known.end == end && known.beacon == beacon && known.claimed_at == claimed_at.GetBlockHash() &&
            known.owner == left_out && known.chain == chain) {
            auto root = ReadReportBatchRoot(*carrier->Coinbase());
            return OpenGoldAudit{std::move(*claimed), known.draw, std::move(root), &claimed_at};
        }
    }
    auto& owners = SharedGoldWorkOwners();
    std::vector<GoldWorkEntry> entries;
    for (int32_t height = std::max<int32_t>(1, end - rules.work_blocks); height < end; ++height) {
        const auto* index = claimed_at.GetAncestor(height);
        if (!index || !index->phashBlock) return std::nullopt;
        const auto hash = index->GetBlockHash();
        auto owner = owners.Find(hash);
        if (!owner) {
            const auto block = history.Load(view, parent, height, archive).block;
            if (!block || !block->Coinbase() || block->Block() != hash) return std::nullopt;
            const auto gold = ReadGoldClaim(*block->Coinbase(), wire);
            owner = gold ? gold->owner : CScript{};
            owners.Store(hash, *owner);
        }
        if (!owner->empty()) entries.push_back({*owner, hash});
    }
    auto draw = DrawGoldAuditors(entries, beacon, left_out, rules);
    SetSoloBootstrap(draw, claimed_at.nHeight);
    Drawn drawn{chain, claimed_at.GetBlockHash(), beacon, end, left_out, draw};
    constexpr size_t kept{32};
    if (recent.size() < kept) recent.push_back(std::move(drawn));
    else recent[std::exchange(oldest, (oldest + 1) % kept)] = std::move(drawn);
    return OpenGoldAudit{std::move(*claimed), std::move(draw), ReadReportBatchRoot(*carrier->Coinbase()), &claimed_at};
}

// The draw of an audit taken before its report is in any block (PriorAnchorAllowed): the auditors are ranked on
// `anchor`, from the Gold work of the blocks up to it, without the report's owner. Block validation computes the
// same draw once the report is placed (ReadOpenGoldAudit with work_end = anchor + 1): every Gold below the anchor
// is the same on both branches, and so is the owner left out. claim_height: the height the report would be placed
// at, for the solo rule.
inline std::optional<GoldAuditDraw> ReadPriorGoldDraw(const CCoinsView& view, const CBlockIndex& anchor,
    const NativeRequestHistoryArchive& history, const uint256& chain, RequestHistoryArchiveBudget archive,
    ScriptWorkBudget signatures, const CScript& owner, int32_t claim_height)
{
    const WireBudget wire{MAX_BLOCK_WEIGHT / WITNESS_SCALE_FACTOR, 1, signatures};
    const auto rules = GoldChainRulesFor(chain).draw;
    auto& owners = SharedGoldWorkOwners();
    std::vector<GoldWorkEntry> entries;
    const int32_t end = anchor.nHeight + 1;
    for (int32_t height = std::max<int32_t>(1, end - rules.work_blocks); height < end; ++height) {
        const auto* index = anchor.GetAncestor(height);
        if (!index || !index->phashBlock) return std::nullopt;
        const auto hash = index->GetBlockHash();
        auto found = owners.Find(hash);
        if (!found) {
            const auto block = history.Load(view, anchor, height, archive).block;
            if (!block || !block->Coinbase() || block->Block() != hash) return std::nullopt;
            const auto gold = ReadGoldClaim(*block->Coinbase(), wire);
            found = gold ? gold->owner : CScript{};
            owners.Store(hash, *found);
        }
        if (!found->empty()) entries.push_back({*found, hash});
    }
    auto draw = DrawGoldAuditors(entries, anchor.GetBlockHash(), owner, rules);
    SetSoloBootstrap(draw, claim_height);
    return draw;
}

// The open audit of `report` read in one claim block, on the anchor `anchor`. The report is either the Gold
// claimed in that block (an empty place in the batch), or, on a chain that audits every report
// (ReportAuditsActive), another report of that block's report batch: a ticket without a Gold. Such a
// report proves its place under the batch root the claim block's coinbase commits; the Gold itself is
// audited only in its own form, never a second time through the batch. The returned claim is the
// audited report and the draw leaves out its owner.
inline std::optional<OpenGoldAudit> ReadOpenReportAuditAt(const CCoinsView& view, const CBlockIndex& parent,
    const CBlockIndex& anchor, const CBlockIndex& claimed_at, const NativeRequestHistoryArchive& history,
    const uint256& chain, RequestHistoryArchiveBudget archive, ScriptWorkBudget signatures, const GoldClaim& report,
    bool prior = false, bool ranking = true)
{
    const auto& place = report.proof;
    const bool batch_member = place.report_index != 0 || !place.report_path.empty();
    auto open = ReadOpenGoldAudit(view, parent, claimed_at, anchor.GetBlockHash(), history, chain, archive,
                                  signatures, batch_member ? &report.owner : nullptr,
                                  prior ? anchor.nHeight + 1 : 0, ranking);
    if (!open) return std::nullopt;
    if (!batch_member) {
        if (!SameGoldReport(open->claim, report)) return std::nullopt;
        return open;
    }
    if (!ReportAuditsActive(GoldChainRulesFor(chain), claimed_at.nHeight) || !open->report_root ||
        open->claim.request == report.request) return std::nullopt;
    const auto identity = ReportIdentity({ToHash(chain), ToHash(report.request)},
                                         place.count_root, place.scientific_root);
    if (!VerifyReportPath(ReportOwnedLeaf(identity, report.owner), *open->report_root, place.report_index,
                          place.report_path))
        return std::nullopt;
    open->claim = report;
    return open;
}

// The open audit of `report` on the anchor `anchor`: the block before it (the beacon after the claim), or the
// anchor itself once the audits open on the report's own block (AuditClaimBlocks). Shared by block validation
// and the preview RPC. open->claimed_at names the block that holds the report.
// prior_claim: the block that holds a ticket's deposit, when its audit opened on the earlier block `anchor`
// (PriorAnchorAllowed): the ticket was audited before its block, on the tip its auditor read.
inline std::optional<OpenGoldAudit> ReadOpenReportAudit(const CCoinsView& view, const CBlockIndex& parent,
    const CBlockIndex& anchor, const NativeRequestHistoryArchive& history, const uint256& chain,
    RequestHistoryArchiveBudget archive, ScriptWorkBudget signatures, const GoldClaim& report,
    const CBlockIndex* prior_claim = nullptr, bool ranking = true)
{
    const auto rules = GoldChainRulesFor(chain);
    for (const auto* claimed_at : AuditClaimBlocks(anchor, rules)) {
        if (!claimed_at) continue;
        auto open = ReadOpenReportAuditAt(view, parent, anchor, *claimed_at, history, chain, archive, signatures,
                                          report, false, ranking);
        if (open) return open;
    }
    if (prior_claim && prior_claim->pprev &&
        PriorAnchorAllowed(rules, prior_claim->nHeight, anchor.nHeight, prior_claim->pprev->GetBlockTime(),
                           anchor.GetBlockTime()))
        return ReadOpenReportAuditAt(view, parent, anchor, *prior_claim, history, chain, archive, signatures, report,
                                     true, ranking);
    return std::nullopt;
}

// The block that holds the audited report when the receipt's two answers match the chain's draw, else nullptr.
inline const CBlockIndex* OpenEarlyAuditMatchesChain(const CCoinsView& view, const CBlockIndex& parent,
    const CBlockIndex& anchor, const NativeRequestHistoryArchive& history, const ChainRangePolicy& policy,
    RequestHistoryArchiveBudget archive, ScriptWorkBudget signatures, const EarlyAuditReceipt& receipt,
    const CBlockIndex* prior_claim = nullptr)
{
    const auto& report = receipt.report;
    if (!anchor.pprev || parent.nHeight < anchor.nHeight) return nullptr;
    const auto open = ReadOpenReportAudit(view, parent, anchor, history, policy.Chain(), archive, signatures, report,
                                          prior_claim, /*ranking=*/false);
    if (!open || open->claim.range != report.range) return nullptr;
    return GoldOpenAuditorsAllowed(open->draw, receipt.auditors, receipt.challenger, report.owner,
                                   uint32_t(parent.nHeight - anchor.nHeight)) ? open->claimed_at : nullptr;
}

// A ticket without a Gold (a place in its block's batch) is audited only when its range was open to its owner
// when that block was mined: free before the block and within reach of the highest Gold at its parent, as
// VerifyGoldClaim checks a Gold. A report already audited as a Gold is never audited again as a ticket (the
// reverse is refused in CheckEarlyGoldAuditFacts). Audit of 3b04291, 10 Dec 2026.
inline bool TicketAuditAdmitted(const CCoinsView& view, const CBlockIndex& claimed_at,
    const NativeRequestHistoryArchive& history, const uint256& chain, const GoldChainRules& rules, uint64_t first,
    const GoldClaim& report)
{
    const auto* source = history.BlockSource();
    if (!claimed_at.pprev || !rules.self_reach || !source ||
        !TicketRangeOpen(rules, report.range, claimed_at.nHeight)) return false;
    const auto before = [&](const std::optional<FactClaim>& fact) {
        if (!fact) return false;
        const auto* index = source->m_blockman.LookupBlockIndex(fact->block);
        return !index || index->nHeight < claimed_at.nHeight;
    };
    const bool closed = before(view.GetPgnFact(GoldPhysicalClaimKey(chain, report.range))) ||
                        before(view.GetPgnFact(EarlyGoldAuditRangeKey(chain, report.range)));
    const auto frontier = GoldSelfFrontierAt(view, chain, *claimed_at.pprev);
    if (!frontier || !GoldRangeInReach(first, report.range, rules.self_reach, *frontier, closed)) return false;
    const auto identity = ReportIdentity({ToHash(chain), ToHash(report.request)},
                                         report.proof.count_root, report.proof.scientific_root);
    const auto gold = view.GetPgnFact(EarlyGoldAuditRequestKey(chain, report.request));
    return !gold || gold->work != uint256{identity};
}

inline bool EarlyAuditMatchesPlan(const CCoinsView& view, const CBlockIndex& parent,
    const CBlockIndex& anchor, const NativeRequestHistoryArchive& history,
    const ChainRangePolicy& policy, RequestHistoryArchiveBudget archive, ScriptWorkBudget signatures,
    const EarlyAuditReceipt& receipt, GoldPlanCache& plans, bool open_answers,
    const CBlockIndex* prior_claim = nullptr)
{
    if (parent.GetAncestor(anchor.nHeight) != &anchor ||
        anchor.GetBlockHash() != receipt.challenge_anchor) return false;

    const auto& report = receipt.report;
    // Issuer-free chains have no lease epoch: the plan is read by request, and
    // the audit roles are drawn (OpenEarlyAuditMatchesChain) instead of enrolled.
    const auto rules = GoldChainRulesFor(policy.Chain());
    const bool self_reservation = rules.SelfReservation();
    const auto reference = report.lease && !self_reservation ? report.lease->epoch : std::nullopt;
    const auto read_lease_policy = [&](const CBlockIndex& target) {
        if (self_reservation) return GoldLeasePolicyState{true, {}};
        return reference
            ? ReadGoldLeasePolicyByIdentityAt(view, parent, target, reference->identity, history, policy, archive, signatures)
            : ReadGoldLeasePolicyAt(view, parent, target, history, policy, archive, signatures);
    };
    const auto active = read_lease_policy(parent);
    const auto challenged = read_lease_policy(anchor);
    const auto* plan = reference
        ? ReadGoldLeaseCarrierPlan(view, parent, anchor, challenged, history, policy, archive, signatures, plans)
        : ReadGoldPlanForRequest(view, parent, anchor, history, archive, policy,
            signatures, report.range, report.request, plans);
    if (!plan || !active.available || !challenged.available || parent.nHeight >= plan->LastReportHeight() ||
        !VerifyAssignedGoldClaim(report,*plan,active.Policy(),signatures) ||
        plan->RequestIdentity(report.range) != report.request) return false;
    if (self_reservation) {
        const bool ticket = report.proof.report_index != 0 || !report.proof.report_path.empty();
        if (!OpenGoldAudits(rules)) return false;
        const auto* claimed_at = OpenEarlyAuditMatchesChain(view, parent, anchor, history, policy, archive,
                                                            signatures, receipt, prior_claim);
        return claimed_at && (!ticket || TicketAuditAdmitted(view, *claimed_at, history, policy.Chain(), rules,
                                                             plan->FirstOrdinaryRange(), report));
    }
    // Issuer chains audit each report alone: a receipt never names a place in a batch there.
    if (report.proof.report_index != 0 || !report.proof.report_path.empty()) return false;
    if (!GoldClaimChallenger(report,*plan,challenged.Policy(),receipt.challenger)) return false;
    return std::ranges::all_of(receipt.auditors, [&](const CScript& actor) {
        return EarlyGoldAnswerAllowed(*plan, report, actor, open_answers);
    });
}

} // namespace pgn::core::compact_gold_audit
