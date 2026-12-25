// Copyright (c) 2026 The PGN developers. MIT.
// What the chain owes on top of a block: the gaps listed by the reports whose audits it knows. Alex, 24 Dec 2026: a
// payment is made to an address, whatever happens; a miner claims nothing. Nothing new is stored but one fact per
// paying block: the debts are read again from the reports and the audits the chain already holds.
#pragma once

#include <logging.h>
#include <pgn/branch_index.h>
#include <pgn/canonical_encoding.h>
#include <pgn/candidate_block_science.h>
#include <pgn/native_autonomous_deposits.h>
#include <pgn/native_early_gold_accepted_history.h>
#include <pgn/ticket_start_target.h>

#include <algorithm>
#include <atomic>
#include <memory>
#include <optional>
#include <string_view>
#include <tuple>
#include <vector>

namespace pgn::core {

inline constexpr std::string_view DuePaymentDomain{"PGN/DUE-GOLD-PAYMENT/1"};

struct DueGold {
    uint256 request;
    CScript owner;
    RangeContract range;
    Integer lower, gap;
    uint256 gap_id;
    const CBlockIndex* placed;  // the block that holds the report
    const CBlockIndex* audited; // the block that holds its audits
};

struct DueRosette {
    VerifiedGoldRosetteClaim owed;
    Integer lower, gap;
};

struct DuePayments {
    std::optional<DueGold> gold;     // the next block pays this one, and can be no other block
    std::vector<DueRosette> rosettes; // the next block pays these too, whoever makes it
};

// Written by each block that pays a due Gold.
inline uint256 DuePaymentFactKey(const uint256& chain, const uint256& block)
{
    return (HashWriter{TaggedHash("PGN/GOLD/DUE-PAYMENT/1")} << chain << block).GetHash();
}

// The report and the gap, readable by anyone: domain, request, lower prime, gap. The first paid output names the owner.
inline std::vector<unsigned char> DuePaymentPayload(const DueGold& due)
{
    const EncodingLimits limits{0, 256, 32, 0};
    detail::Writer payload{{}, limits};
    payload.domain(DuePaymentDomain);
    payload.raw({due.request.begin(), due.request.end()});
    payload.integer(due.lower);
    payload.integer(due.gap);
    return payload.data;
}

// The earliest time allowed after the block before it: every node builds the same block. A run of them moves the median by
// one second every six blocks; one too far ahead of the clock waits (ChainstateManager::DuePaymentBlock).
inline int64_t DuePaymentTime(const CBlockIndex& parent)
{
    return std::max<int64_t>(parent.GetBlockTime(), parent.GetMedianTimePast() + 1);
}

// A gap the audits of a block give a right to, paid or not.
struct AuditedGap {
    uint256 request;
    CScript owner;
    RangeContract range;
    Integer lower, gap;
    uint256 gap_id;
    std::optional<GoldRosetteTier> tier; // none: a Gold
    int32_t placed;                      // the height of the report
};
using AuditedGaps = KeptByBlock<AuditedGap, 16384>;

// The gaps of the reports whose audits stand in carrier, in the order they are paid. The branch of carrier fixes them.
// No gap comes twice: a list is in strict order, and a block settles one report per range (ticket_unique_from).
// Null: this node lacks a part of its own history, named in its log.
inline AuditedGaps::Receipts ReadAuditedGaps(const CCoinsView& view, const CBlockIndex& tip, const CBlockIndex& carrier,
    const NativeRequestHistoryArchive& history, const NativeBlockScienceBudget& budget, const ChainRangePolicy& ranges)
{
    using namespace compact_gold_audit;
    auto& kept = AuditedGaps::Instance();
    if (auto gaps = kept.Find(carrier.GetBlockHash())) return gaps;
    const auto missing = [&](std::string_view what) { // once: the node asks again every second
        static std::atomic<int32_t> told{0};
        if (told.exchange(carrier.nHeight) != carrier.nHeight) LogError("PGN: the payments due after block %d cannot be read: %s", carrier.nHeight, what);
        return AuditedGaps::Receipts{};
    };
    const auto& chain = ranges.Chain();
    const auto rules = GoldChainRulesFor(chain);
    const auto& manager = *history.BlockSource();
    const auto receipts = ReadAcceptedEarlyGoldReceipts(manager, view, history, tip, carrier);
    if (!receipts) return missing("its audits");

    std::vector<const GoldClaim*> reports;
    for (const auto& receipt : *receipts) reports.push_back(&receipt.receipt.terms.report);
    std::ranges::sort(reports, [](const auto* a, const auto* b) {
        return std::tie(a->request, a->owner) < std::tie(b->request, b->owner);
    });
    const WireBudget wire{budget.maximum_payload_bytes, budget.maximum_coinbase_outputs, budget.signature};
    const auto& pool = ranges.Definition();
    std::vector<AuditedGap> audited;
    for (const auto* report : reports) {
        if (!report->lease || !PayableGapsCarried(rules, report->lease->deadline)) continue;
        const bool batch_member = report->proof.report_index != 0 || !report->proof.report_path.empty();
        const auto fact = view.GetPgnFact(batch_member ? AutonomousTicketDepositKey(chain, *report)
                                                       : GoldPhysicalClaimKey(chain, report->range));
        const auto* placed = fact ? BranchIndex(carrier, manager.m_blockman.LookupBlockIndex(fact->block)) : nullptr;
        if (!placed || !placed->pprev) return missing("the place of a report");
        const auto stored = history.Load(view, tip, placed->nHeight, budget.schedule.archive);
        if (!stored.block || !stored.block->Coinbase()) return missing("the block of a report");
        std::optional<PayableGaps> gaps;
        for (const auto& output : stored.block->Coinbase()->vout) {
            if (!IsAutonomousDeposit(output.scriptPubKey, true)) continue;
            auto deposit = ReadAutonomousDeposit(output, wire, true, &report->request);
            if (!deposit || deposit->report.owner != report->owner ||
                deposit->report.proof.count_root != report->proof.count_root) continue;
            gaps = std::move(deposit->gaps);
            break;
        }
        if (!gaps) return missing("the gaps of a report");
        const auto started = TicketStartBlock(rules, *placed->pprev, report->lease->deadline);
        const auto* start_block = placed->pprev->GetAncestor(started.value_or(placed->pprev->nHeight));
        const auto science = ReadChainSciencePolicy(view, *start_block, history, budget.schedule.archive, budget.policy,
            &budget.schedule, &budget.signature, ReplayCacheStorage::MemoryOnly, &tip).policy;
        if (!science) return missing("the target of a report");
        const auto& evidence = science->Definition().evidence;
        const auto ticket = (HashWriter{TaggedHash("PGN/TICKET-LANE-TICKET/1")} << report->request).GetHash();
        const Integer start = TicketRangeStart(pool, report->range);
        Integer end = start + pool.width;
        if (pool.limit && end > *pool.limit) end = *pool.limit;
        for (const auto& gap : *gaps) {
            const Integer lower = start + gap.offset, size = Integer{gap.half} * 2;
            // The highest of the four targets it meets: the Gold's, then one less for each colour.
            for (int below = 0; below < 4; ++below) {
                if (compareMerit(lower, size, evidence.target_numerator - below * evidence.target_denominator,
                                 evidence.target_denominator, evidence.accuracy, evidence.arithmetic) !=
                    MeritDecision::Meets) continue;
                audited.push_back({report->request, report->owner, {ToHash(ticket), start, end - start, PartitionCount},
                                   lower, size, ScientificGapFactKey(lower, size, evidence.encoding),
                                   below ? std::optional{GoldRosetteTier(below - 1)} : std::nullopt, placed->nHeight});
                break;
            }
        }
    }
    auto gaps = std::make_shared<const std::vector<AuditedGap>>(std::move(audited));
    kept.Keep(carrier.GetBlockHash(), gaps);
    return gaps;
}

// tip is the block of view. It may stand after parent: a payment made after parent does not count, so a past block is read
// again as it was judged.
// Empty optional: this node lacks a part of its own history. The debts of an accepted block never fail otherwise.
inline std::optional<DuePayments> ReadDuePayments(const CCoinsView& view, const CBlockIndex& parent,
    const NativeRequestHistoryArchive& history, const NativeBlockScienceBudget& budget, const ChainRangePolicy& ranges,
    const CBlockIndex* view_tip = nullptr)
{
    const auto& chain = ranges.Chain();
    if (!PayableGapsKnown(GoldChainRulesFor(chain), parent.GetBlockTime())) return DuePayments{};
    const auto* manager = history.BlockSource();
    if (!manager) return {};
    // A paying block holds no audit: the debts left are those of the last block that is not one.
    const auto* carrier = &parent;
    while (carrier->pprev && view.GetPgnFact(DuePaymentFactKey(chain, carrier->GetBlockHash()))) carrier = carrier->pprev;
    if (carrier->nHeight <= 0) return DuePayments{};
    const auto gaps = ReadAuditedGaps(view, view_tip ? *view_tip : parent, *carrier, history, budget, ranges);
    if (!gaps) return {};
    const auto paid = [&](const uint256& key) {
        const auto fact = view.GetPgnFact(key);
        return fact && BranchIndex(parent, manager->m_blockman.LookupBlockIndex(fact->block));
    };
    DuePayments due;
    for (const auto& gap : *gaps) {
        // The first block after the audits has paid the rosettes, and one Gold is paid at a time.
        if (gap.tier ? carrier != &parent : due.gold.has_value()) continue;
        // Paid already: the Gold of its own block, or a near miss claimed before this rule.
        if (paid(gap.gap_id) || paid(GoldRosetteFactKey(chain, gap.gap_id))) continue;
        if (gap.tier)
            due.rosettes.push_back({{gap.request, {gap.gap_id, *gap.tier, gap.owner}}, gap.lower, gap.gap});
        else
            due.gold = DueGold{gap.request, gap.owner, gap.range, gap.lower, gap.gap, gap.gap_id,
                               parent.GetAncestor(gap.placed), carrier};
    }
    return due;
}

} // namespace pgn::core
