// Copyright (c) 2026 The PGN developers. MIT.
// What the chain owes on top of a block: the gaps listed by the reports whose audits it knows. Alex, 24 Dec 2026: a
// payment is made to an address, whatever happens; a miner claims nothing. Nothing new is stored but one fact per
// paying block: the debts are read again from the reports and the audits the chain already holds.
#pragma once

#include <pgn/branch_index.h>
#include <pgn/canonical_encoding.h>
#include <pgn/candidate_block_science.h>
#include <pgn/native_autonomous_deposits.h>
#include <pgn/native_early_gold_accepted_history.h>
#include <pgn/ticket_start_target.h>

#include <algorithm>
#include <optional>
#include <set>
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

// One second after the block before it: every node builds the same block, and nobody waits.
inline int64_t DuePaymentTime(const CBlockIndex& parent)
{
    return std::max<int64_t>(parent.GetBlockTime(), parent.GetMedianTimePast()) + 1;
}

// tip is the block of view. It may stand after parent: a payment made after parent does not count, so a past block is read
// again as it was judged.
// Empty optional: this node lacks a part of its own history. The debts of an accepted block never fail otherwise.
inline std::optional<DuePayments> ReadDuePayments(const CCoinsView& view, const CBlockIndex& parent,
    const NativeRequestHistoryArchive& history, const NativeBlockScienceBudget& budget, const ChainRangePolicy& ranges,
    const CBlockIndex* view_tip = nullptr)
{
    using namespace compact_gold_audit;
    const auto& tip = view_tip ? *view_tip : parent;
    const auto& chain = ranges.Chain();
    const auto rules = GoldChainRulesFor(chain);
    if (!PayableGapsKnown(rules, parent.GetBlockTime())) return DuePayments{};
    const auto* manager = history.BlockSource();
    if (!manager) return {};
    // A paying block holds no audit: the debts left are those of the last block that is not one.
    const auto* carrier = &parent;
    while (carrier->pprev && view.GetPgnFact(DuePaymentFactKey(chain, carrier->GetBlockHash()))) carrier = carrier->pprev;
    if (carrier->nHeight <= 0) return DuePayments{};
    const auto receipts = ReadAcceptedEarlyGoldReceipts(*manager, view, history, tip, *carrier);
    if (!receipts) return {};

    std::vector<const GoldClaim*> reports;
    for (const auto& receipt : *receipts) reports.push_back(&receipt.receipt.terms.report);
    std::ranges::sort(reports, [](const auto* a, const auto* b) {
        return std::tie(a->request, a->owner) < std::tie(b->request, b->owner);
    });
    const WireBudget wire{budget.maximum_payload_bytes, budget.maximum_coinbase_outputs, budget.signature};
    const auto& pool = ranges.Definition();
    const auto paid = [&](const uint256& key) {
        const auto fact = view.GetPgnFact(key);
        return fact && BranchIndex(parent, manager->m_blockman.LookupBlockIndex(fact->block));
    };
    DuePayments due;
    std::set<uint256> seen;
    for (const auto* report : reports) {
        if (!report->lease || !PayableGapsCarried(rules, report->lease->deadline)) continue;
        const bool batch_member = report->proof.report_index != 0 || !report->proof.report_path.empty();
        const auto fact = view.GetPgnFact(batch_member ? AutonomousTicketDepositKey(chain, *report)
                                                       : GoldPhysicalClaimKey(chain, report->range));
        const auto* placed = fact ? BranchIndex(parent, manager->m_blockman.LookupBlockIndex(fact->block)) : nullptr;
        if (!placed || !placed->pprev) return {};
        const auto stored = history.Load(view, tip, placed->nHeight, budget.schedule.archive);
        if (!stored.block || !stored.block->Coinbase()) return {};
        std::optional<PayableGaps> gaps;
        for (const auto& output : stored.block->Coinbase()->vout) {
            if (!IsAutonomousDeposit(output.scriptPubKey, true)) continue;
            auto deposit = ReadAutonomousDeposit(output, wire, true);
            if (!deposit || deposit->report.request != report->request || deposit->report.owner != report->owner ||
                deposit->report.proof.count_root != report->proof.count_root) continue;
            gaps = std::move(deposit->gaps);
            break;
        }
        if (!gaps) return {};
        const auto started = TicketStartBlock(rules, *placed->pprev, report->lease->deadline);
        const auto* start_block = placed->pprev->GetAncestor(started.value_or(placed->pprev->nHeight));
        const auto science = ReadChainSciencePolicy(view, *start_block, history, budget.schedule.archive, budget.policy,
            &budget.schedule, &budget.signature, ReplayCacheStorage::MemoryOnly, &tip).policy;
        if (!science) return {};
        const auto& evidence = science->Definition().evidence;
        const auto ticket = (HashWriter{TaggedHash("PGN/TICKET-LANE-TICKET/1")} << report->request).GetHash();
        const Integer start = TicketRangeStart(pool, report->range);
        Integer end = start + pool.width;
        if (pool.limit && end > *pool.limit) end = *pool.limit;
        const auto meets = [&](const PayableGap& gap, int tier) {
            return compareMerit(start + gap.offset, Integer{gap.half} * 2,
                                evidence.target_numerator - tier * evidence.target_denominator, evidence.target_denominator,
                                evidence.accuracy, evidence.arithmetic) == MeritDecision::Meets;
        };
        for (const auto& gap : *gaps) {
            const Integer lower = start + gap.offset, size = Integer{gap.half} * 2;
            const auto id = ScientificGapFactKey(lower, size, evidence.encoding);
            // Paid already: the Gold of its own block, or a gap listed by two reports.
            if (paid(id) || paid(GoldRosetteFactKey(chain, id)) || !seen.insert(id).second) continue;
            if (meets(gap, 0)) {
                if (!due.gold)
                    due.gold = DueGold{report->request, report->owner, {ToHash(ticket), start, end - start, PartitionCount},
                                       lower, size, id, placed, carrier};
                continue;
            }
            if (carrier != &parent) continue; // the first block after the audits has paid them
            for (const auto tier : {GoldRosetteTier::Silver, GoldRosetteTier::Bronze, GoldRosetteTier::Rust}) {
                if (!meets(gap, 1 + int(tier))) continue;
                due.rosettes.push_back({{report->request, {id, tier, report->owner}}, lower, size});
                break;
            }
        }
    }
    return due;
}

} // namespace pgn::core
