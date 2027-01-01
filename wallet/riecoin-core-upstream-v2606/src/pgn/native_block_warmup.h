// Copyright (c) 2026 The PGN developers. MIT.
#pragma once

#include <pgn/candidate_block_science.h>
#include <pgn/certified_gap_memory.h>
#include <pgn/gold_rosette_claim_wire.h>
#include <pgn/native_autonomous_receipt.h>
#include <pgn/native_compact_gold_kzg_carrier_preview.h>
#include <pgn/native_gold_rosette_ordered.h>

#include <algorithm>
#include <atomic>
#include <memory>
#include <optional>
#include <vector>

namespace pgn::core {

// Check the mathematics of the Gold and of the rosettes of a block that waits. What is refused or wrong here is left to the ordinary
// verification, which finds the gaps that hold in the memory of this process.
inline void WarmRosetteGaps(const CTransaction& coinbase, const NativeBlockScienceBudget& budget)
{
    auto& memory = CertifiedGapMemory::Instance();
    const auto rules = memory.LastRules();
    if (!rules) return;
    if (const auto certificate = ReadGoldCertificate(coinbase, budget, rules->encoding)) {
        (void)memory.Check(*certificate, EvidenceName::OfCertificate(*certificate), *rules);
    }
    const auto claims = ReadGoldRosetteOutputs(coinbase, {budget.maximum_payload_bytes, budget.maximum_coinbase_outputs,
        budget.maximum_payload_bytes, budget.maximum_payload_bytes, /*allow_combined_roots=*/true});
    if (!claims) return;
    for (std::size_t index{0}; index < claims->Claims().size(); ++index) {
        if (!memory.Check(claims->Claims()[index].evidence.scientific_bytes, claims->Name(index).certificate, *rules)) return;
    }
}

// Check the signatures of the deposits and of the audits of a block on every core, before the block is judged. It
// judges nothing: a success is remembered under the hash of everything it covers, and the ordinary verification,
// which still runs whole and in order, finds it there. A failure stops the warm-up and is left to that verification.
// Without a pool, the calling thread does it all: that is how a block that waits its turn is made ready.
inline void WarmBlockProofs(const CBlock& block, const uint256& chain, const NativeBlockScienceBudget& budget,
                            NativeGoldRosetteWork* work)
{
    using namespace compact_gold_audit;
    using namespace compact_gold_audit::kzg_preview;
    if (block.m_pgn_proofs_warm || (work && !work->CanDispatch()) || !NativeArchiveFreeGold(chain) || block.vtx.empty() ||
        block.vtx.front()->vin.empty()) return;
    const auto& coinbase = *block.vtx.front();
    if (!work) WarmRosetteGaps(coinbase, budget);
    std::vector<const CTxOut*> deposits;
    for (const auto& output : coinbase.vout) {
        if (IsAutonomousDeposit(output.scriptPubKey)) deposits.push_back(&output);
    }
    std::vector<Bytes> receipts;
    bool whole{true}; // the audits are one batch in its only form, as ReadPrivateGoldBatchWire asks
    const auto& stack = coinbase.vin.front().scriptWitness.stack;
    if (stack.size() == 2 && IsCompactEarlyReceipt(stack[1])) {
        receipts.emplace_back(stack[1].begin(), stack[1].end());
    } else if (stack.size() == 2 && IsCompactEarlyBatch(stack[1])) {
        try {
            DataStream wire{std::as_bytes(std::span{stack[1]}.subspan(CompactEarlyBatchTag.size()))};
            const auto size = ReadCompactSize(wire);
            if (size > 2500 || size > wire.size() / 96) return;
            for (uint64_t index = 0; index < size; ++index) {
                receipts.push_back(wire_detail::ReadBytes(wire, budget.maximum_script_bytes));
            }
            whole = size >= 2 && wire.empty() && stack[1].size() <= MAX_BLOCK_SERIALIZED_SIZE;
        } catch (const std::ios_base::failure&) {
            return;
        }
    }
    const auto count = deposits.size() + receipts.size();
    if (count < 2) return;
    const WireBudget deposit_wire{budget.maximum_payload_bytes, budget.maximum_coinbase_outputs, budget.signature};
    const WireBudget receipt_wire{budget.maximum_script_bytes, 1, budget.signature};
    const auto rules = GoldChainRulesFor(chain);
    std::vector<std::optional<GoldClaim>> read(deposits.size());
    std::vector<std::optional<VerifiedPrivateGoldReceipt>> audited(receipts.size());
    const auto warm = [&](size_t index) {
        if (index < deposits.size()) {
            auto& report = read[index];
            report = ReadAutonomousDeposit(*deposits[index], deposit_wire);
            return report && VerifyAutonomousReportSignature(chain, *report, deposit_wire.scripts) &&
                (!rules.SelfReservation() || !report->lease ||
                 VerifyGoldSelfReservation(chain, rules, report->request, report->range, report->owner, *report->lease,
                                           deposit_wire.scripts));
        }
        const auto& wire = receipts[index - deposits.size()];
        const auto receipt = DecodeCompactEarlyReceipt(wire, receipt_wire);
        if (!receipt || !receipt->autonomous) return receipt.has_value();
        const auto& proof = receipt->terms.report.proof;
        const auto identity = ReportIdentity({ToHash(chain), ToHash(receipt->terms.report.request)},
                                             proof.count_root, proof.scientific_root);
        const auto sample = AutonomousSample(chain, receipt->terms, identity);
        if (!VerifyAutonomousReportSignature(chain, receipt->terms.report, budget.signature) ||
            !VerifyAutonomousSampleAnswers(chain, identity, *receipt, sample.indices, budget.signature)) return false;
        if (EncodeCompactEarlyReceipt(*receipt, receipt_wire) == wire) {
            audited[index - deposits.size()] = VerifiedPrivateGoldReceipt{*receipt, sample};
        }
        return true;
    };
    const auto keep_receipts = [&] {
        if (!whole || audited.empty()) return;
        std::vector<VerifiedPrivateGoldReceipt> all;
        all.reserve(audited.size());
        for (auto& receipt : audited) {
            if (!receipt || (!all.empty() &&
                !(all.back().receipt.terms.report.request < receipt->receipt.terms.report.request))) return;
            all.push_back(std::move(*receipt));
        }
        ReadyReceipts().Keep(coinbase.GetWitnessHash().ToUint256(), receipt_wire,
                             std::make_shared<const std::vector<VerifiedPrivateGoldReceipt>>(std::move(all)));
    };
    const auto keep = [&] {
        keep_receipts();
        if (read.empty() || !std::ranges::all_of(read, [](const auto& report) { return report.has_value(); })) return;
        std::vector<GoldClaim> whole;
        whole.reserve(read.size());
        for (auto& report : read) whole.push_back(std::move(*report));
        ReadyDeposits().Keep(coinbase.GetHash().ToUint256(), deposit_wire,
                             std::make_shared<const std::vector<GoldClaim>>(std::move(whole)));
    };
    if (!work) {
        // The signature that binds the report of the Gold to the block before this one.
        if (const auto gold = ReadGoldClaim(coinbase, deposit_wire)) {
            const auto identity = ReportIdentity({ToHash(chain), ToHash(gold->request)},
                                                 gold->proof.count_root, gold->proof.scientific_root);
            (void)VerifyScriptWork({chain, uint256{identity}, block.hashPrevBlock}, gold->owner,
                                   gold->proof.owner_signature, budget.signature);
        }
        for (size_t index{0}; index < count && warm(index); ++index) {}
        keep();
        return;
    }
    std::atomic<size_t> next{0};
    NativeGoldRosetteWork::Scope caller;
    work->RunWindow(std::min(work->Width(), count), [&](size_t) noexcept {
        try {
            for (size_t index; (index = next.fetch_add(1)) < count;) {
                if (!warm(index)) next.store(count);
            }
        } catch (...) {
            next.store(count);
        }
    });
    keep();
}

} // namespace pgn::core
