#pragma once

#include <pgn/native_test_bip322.h>
#include <pgn/native_audit_settlement.h>
#include <txdb.h>
#include "native_detached_audit_transcript.h"
#include "native_ticket_lanes.h"

namespace pgn::core::test {

using namespace audit_opening_candidate;

template <typename MakeBlock>
void CheckAuditOfLaneReport(CCoinsViewDB& coins, CBlockIndex& parent, NativeAuditLedger ledger,
    const ChainRangePolicy& range_policy, ScriptWorkBudget budget, MakeBlock make_block)
{
    struct MountedBlock {
        CBlock block;
        uint256 hash;
        CBlockIndex index;
        CCoinsViewCache view;

        MountedBlock(CBlock proposed, CBlockIndex& parent, CCoinsViewDB& coins, const uint256& chain) :
            block{std::move(proposed)}, hash{block.GetHash()}, index{block}, view{&coins}
        {
            index.phashBlock = &hash;
            index.pprev = &parent;
            index.nHeight = parent.nHeight + 1;
            index.nStatus = BLOCK_VALID_SCRIPTS;
            index.BuildSkip();
            view.SetBestBlock(hash);
            view.StagePgnFactCommit({{}, FactHead{chain, hash}, {}});
        }
    };
    const auto& chain = range_policy.Chain();
    const auto miner = known(1);
    const auto actor = GetScriptForDestination(WitnessV0KeyHash(miner.GetPubKey()));
    const auto mark = [](const Digest& root, std::string_view tag) {
        return std::vector<CTxOut>{CTxOut{0, AuditOpeningCommitmentScript(root, tag)}};
    };
    const TicketLanePlan plan{1, 1, parent.nHeight + 3, {actor}};
    const auto plan_root = TicketLanePlanRoot(plan, chain, parent.GetBlockHash());
    MountedBlock lane_anchor{make_block(parent, mark(plan_root, TICKET_LANE_PLAN_TAG), 1600), parent, coins, chain};
    const auto lanes = VerifiedTicketLanes::Verify(lane_anchor.view, lane_anchor.index, lane_anchor.index.nHeight,
        lane_anchor.block, plan, range_policy.Definition().slots.convert_to<uint64_t>());
    need(lanes && lanes->Range(actor, 0) == std::optional<uint64_t>{1}, "Native lane could not derive the next range");
    const auto request = lanes->RequestIdentity(1);
    const auto ticket_value = lanes->TicketIdentity(1);
    const auto ticket = HexStr({ticket_value.begin(), ticket_value.size()});
    const auto& pool = range_policy.Definition();
    const Integer start = pool.origin + pool.width;
    const Integer end = start + pool.width;
    UniValue report{UniValue::VOBJ}, computed{UniValue::VOBJ}, counts{UniValue::VARR};
    for (unsigned i = 0; i < 100; ++i) counts.push_back("0");
    computed.pushKV("schema", "PGN_HORIZON_COMPUTED_REPORT_V1");
    computed.pushKV("start", start.str());
    computed.pushKV("end", end.str());
    computed.pushKV("positions", pool.width.str());
    computed.pushKV("ticket_id", ticket);
    computed.pushKV("counts", counts);
    computed.pushKV("best", UniValue{UniValue::VARR});
    report.pushKV("schema", "PGN_NETWORK_RANGE_REPORT_V1");
    report.pushKV("genesis", chain.GetHex());
    report.pushKV("request_id", request.GetHex());
    report.pushKV("ticket", ticket);
    report.pushKV("commitment_nonce", std::string(64, 'c'));
    report.pushKV("computed", computed);
    const auto report_json = report.write();
    const Bytes owner_body{report_json.begin(), report_json.end()};
    const auto root = *uint256::FromHex(HexStr(AuditSha(owner_body)));
    const auto owner_challenge = ScriptWorkChallenge({chain, lanes->ReportIdentity(1, root), lane_anchor.hash},
                                                      actor, budget);
    need(owner_challenge.has_value(), "Lane report has no native signing challenge");
    const std::array reports{TicketLaneReport{1, 0, actor, root, sign(*owner_challenge, miner)}};
    MountedBlock batch_anchor{make_block(lane_anchor.index, mark(TicketReportBatchRoot(reports, chain, lane_anchor.hash),
        TICKET_REPORT_BATCH_TAG), 1601), lane_anchor.index, coins, chain};
    const auto batch = VerifiedTicketReportBatch::Verify(batch_anchor.view, batch_anchor.index, batch_anchor.index.nHeight,
        batch_anchor.block, *lanes, reports, {}, budget);
    need(batch.has_value(), "Native lane report batch failed verification");
    MountedBlock seed{make_block(batch_anchor.index, {CTxOut{0, CScript{} << OP_RETURN}}, 1602),
                      batch_anchor.index, coins, chain};
    const auto audit = batch->MakeAuditReport(seed.view, seed.index, range_policy, 1);
    const auto challenge = batch->AuditChallenge(seed.index, 1);
    need(audit && challenge && audit->range.start == start && audit->range.length == pool.width &&
         audit->report.commitment.request == request && ledger.emplace(request, *audit).second,
         "Native audit could not reconstruct the assigned range and exact report");
    const auto envelope = [&](unsigned scalar, NativeAuditAction action, uint8_t slot, Bytes body) {
        const auto key = known(scalar);
        const auto signer = GetScriptForDestination(WitnessV0KeyHash(key.GetPubKey()));
        NativeAuditEvent event{request, seed.hash, action, slot, 0, signer, std::move(body)};
        const auto id = NativeAuditWorkIdentity(chain, root, event);
        const auto signing_challenge = ScriptWorkChallenge({chain, id, seed.hash}, signer, budget);
        need(signing_challenge.has_value(), "Lane audit envelope lacks signing challenge");
        event.signature = sign(*signing_challenge, key);
        const auto script = BuildNativeAuditEnvelope(event);
        need(script.has_value(), "Lane audit envelope did not encode");
        return CTxOut{0, *script};
    };
    DetachedAuditTranscript proof;
    proof[4] = envelope(1, NativeAuditAction::ReportReveal, 0, owner_body);
    for (uint8_t slot = 0; slot < 2; ++slot) {
        UniValue body{UniValue::VOBJ}, indices{UniValue::VARR}, audit_counts{UniValue::VARR};
        for (const auto index : challenge->partitions[slot]) {
            indices.push_back(uint64_t(index));
            audit_counts.push_back("0");
        }
        body.pushKV("schema", "PGN_AUDIT_ANSWER_V1");
        body.pushKV("ticket", ticket);
        body.pushKV("attempt", 0);
        body.pushKV("partitions", indices);
        body.pushKV("counts", audit_counts);
        body.pushKV("nonce", std::string(64, 'd'));
        const auto json = body.write();
        const Bytes opening{json.begin(), json.end()};
        const auto committed = AuditSha(opening);
        proof[slot * 2] = envelope(slot + 2, NativeAuditAction::Assign, slot, NativeTimedAuditAssignmentBody());
        proof[slot * 2 + 1] = envelope(slot + 2, NativeAuditAction::Commit, slot, Bytes{committed.begin(), committed.end()});
        proof[5 + slot] = envelope(slot + 2, NativeAuditAction::Reveal, slot, opening);
    }
    const auto release_id = DetachedAuditReleaseIdentity(chain, seed.hash, root, proof);
    const auto release = ScriptWorkChallenge({chain, release_id, seed.hash}, actor, budget);
    need(release && ApplyDetachedAuditTranscript(ledger, seed.index, seed.index, chain, budget, proof,
                                                 sign(*release, miner)) &&
         NativeAuditReportQualified(ledger, ledger.at(request)) &&
         NativeAuditOperatorsIndependent(ledger, ledger.at(request)), "Deterministic ticket did not settle both native audits");
    // Run the existing monetary kernel on the verified receipts. The fixture
    // Gold epoch reserves the pot before these outputs are computed.
    constexpr auto unit = PGN_ATOMIC_UNITS_PER_COIN;
    const GoldEpochDefinition rewards{200000, 10, 171 * unit, 32 * unit, 24 * unit, 8 * unit,
                                       125 * unit, 1000 * unit, 40 * 65536};
    const auto pot = QuoteCumulativeAuditAccrual(rewards, 10);
    need(pot.has_value(), "Fixture has no native audit reward accrual");
    const auto cutoff = make_block(seed.index, {CTxOut{0, CScript{} << OP_RETURN}}, 1603).GetHash();
    const auto passed_height = seed.index.nHeight + 1;
    IssuanceSnapshot balances{cutoff, PGN_MAX_SUPPLY_ATOMIC, 0, *pot,
        IssuanceBudgetPartition{lane_anchor.hash, PGN_MAX_SUPPLY_ATOMIC, 0, *pot, 0, 0},
        OrdinaryRewardPools{0, *pot}, GoldEpochBalances{10, passed_height, 0, 0, 0, 0}, AuditSettlementBalances{}};
    const auto payout = ApplyAuditSettlementPage(ledger, rewards, 2, 10, passed_height, cutoff, balances);
    const auto& checked_report = ledger.at(request);
    need(payout && payout->count == 2 && payout->outputs.size() == 2 && payout->paid == *pot &&
         payout->outputs[0].scriptPubKey == checked_report.jobs[0]->actor &&
         payout->outputs[1].scriptPubKey == checked_report.jobs[1]->actor &&
         balances.minted == *pot && balances.promised == 0,
         "Native reward kernel did not conserve the pot or pay the verified auditors");
    const auto after_payment = balances;
    const auto duplicate_payout = ApplyAuditSettlementPage(ledger, rewards, 2, 10, passed_height, cutoff, balances);
    need(duplicate_payout && duplicate_payout->outputs.empty() && balances == after_payment,
         "Previously paid detached receipts were paid twice");
    std::cout << "{\"deterministic_ticket_to_native_audit\":true,\"canonical_ticket_requests\":0,"
                 "\"standalone_audit_events\":0,\"verified_native_auditors\":2,"
                 "\"native_reserved_payout_conserved\":true,\"no_duplicate_payout\":true}\n";
}

} // namespace pgn::core::test
