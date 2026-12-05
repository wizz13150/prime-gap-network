#pragma once

#include <pgn/native_audit_replay_test_helpers.h>
#include <pgn/native_test_bip322.h>
#include "native_audit_opening_witness.h"
#include "native_detached_audit_transcript.h"
#include "native_creditless_ticket_admission.h"
#include "native_ticket_lanes.h"
#include "ticket_lane_audit_fixture.h"
#include <streams.h>
#include <txdb.h>
#include <algorithm>
#include <array>
#include <chrono>
#include <ctime>
#include <fstream>
#include <iostream>
#include <span>
#include <string>

namespace pgn::core::test {

using namespace audit_opening_candidate;

template <typename MakeBlock>
void CheckDeterministicTicketLanes(CCoinsViewDB& coins, CBlockIndex& previous, const uint256& chain,
    ScriptWorkBudget budget, MakeBlock make_block)
{
    const auto sender = known(2);
    const auto actor = GetScriptForDestination(WitnessV0KeyHash(sender.GetPubKey()));
    const auto peer = GetScriptForDestination(WitnessV0KeyHash(known(3).GetPubKey()));
    TicketLanePlan plan{100, 512, previous.nHeight + 2, {actor, peer}};
    std::sort(plan.actors.begin(), plan.actors.end());
    const uint64_t domain_end = 2000;
    const auto plan_root = TicketLanePlanRoot(plan, chain, previous.GetBlockHash());
    const auto anchor = make_block(previous, {CTxOut{0, AuditOpeningCommitmentScript(plan_root,
                                               TICKET_LANE_PLAN_TAG)}}, 1590);
    const auto anchor_hash = anchor.GetHash();
    CBlockIndex anchor_index{anchor};
    anchor_index.phashBlock = &anchor_hash;
    anchor_index.pprev = &previous;
    anchor_index.nHeight = previous.nHeight + 1;
    anchor_index.nStatus = BLOCK_VALID_SCRIPTS;
    anchor_index.BuildSkip();
    CCoinsViewCache view{&coins};
    view.SetBestBlock(anchor_hash);
    view.StagePgnFactCommit({{}, FactHead{chain, anchor_hash}, {}});
    const auto first = VerifiedTicketLanes::Verify(view, anchor_index, anchor_index.nHeight, anchor, plan, domain_end);
    const auto second = VerifiedTicketLanes::Verify(view, anchor_index, anchor_index.nHeight, anchor, plan, domain_end);
    need(first && second, "Independent readers could not verify the same ticket plan");
    std::set<uint64_t> unique;
    for (uint32_t round = 0; round < plan.rounds; ++round) {
        for (const auto& miner : plan.actors) {
            const auto range = first->Range(miner, round);
            need(range && *range >= plan.first_range && *range < domain_end &&
                 range == second->Range(miner, round) && unique.insert(*range).second,
                 "Two actors were assigned overlapping ranges or readers disagreed");
        }
    }
    const auto range = first->Range(actor, 0);
    const auto root = anchor_hash; // Nonzero fixture report root.
    const auto challenge = ScriptWorkChallenge({chain, first->ReportIdentity(*range, root), anchor_hash}, actor, budget);
    need(challenge.has_value(), "Missing deterministic-ticket report challenge");
    const auto response = sign(*challenge, sender);
    need(first->VerifyReport(anchor_index, actor, 0, *range, root, response, budget) &&
         !second->VerifyReport(anchor_index, peer, 0, *range, root, response, budget) &&
         !second->VerifyReport(anchor_index, actor, 0, *range, previous.GetBlockHash(), response, budget) &&
         !second->VerifyReport(previous, actor, 0, *range, root, response, budget),
         "Another miner, report root or branch was able to use the same allocation");
    const auto extension = make_block(anchor_index, {CTxOut{0, CScript{} << OP_RETURN}}, 1591);
    const auto extension_hash = extension.GetHash();
    CBlockIndex expired{extension};
    expired.phashBlock = &extension_hash;
    expired.pprev = &anchor_index;
    expired.nHeight = anchor_index.nHeight + 1;
    expired.nStatus = BLOCK_VALID_SCRIPTS;
    expired.BuildSkip();
    auto alternate = plan;
    ++alternate.first_range;
    need(!first->VerifyReport(expired, actor, 0, *range, root, response, budget) &&
         !second->Range(actor, plan.rounds) &&
         !VerifiedTicketLanes::Verify(view, anchor_index, anchor_index.nHeight, anchor, alternate, domain_end),
         "Expired work or a modified plan was accepted");
    const auto peer_range = second->Range(peer, 0);
    const auto peer_root = previous.GetBlockHash();
    const auto peer_challenge = ScriptWorkChallenge({chain, second->ReportIdentity(*peer_range, peer_root),
                                                    anchor_hash}, peer, budget);
    need(peer_challenge.has_value(), "Missing second report challenge");
    std::array reports{
        TicketLaneReport{*range, 0, actor, root, response},
        TicketLaneReport{*peer_range, 0, peer, peer_root, sign(*peer_challenge, known(3))}};
    std::sort(reports.begin(), reports.end(), [](const auto& a, const auto& b) { return a.range < b.range; });
    const auto report_digest = TicketReportBatchRoot(reports, chain, anchor_hash);
    const auto report_anchor = make_block(anchor_index, {CTxOut{0, AuditOpeningCommitmentScript(report_digest,
                                                        TICKET_REPORT_BATCH_TAG)}}, 1592);
    const auto report_hash = report_anchor.GetHash();
    CBlockIndex report_index{report_anchor};
    report_index.phashBlock = &report_hash;
    report_index.pprev = &anchor_index;
    report_index.nHeight = anchor_index.nHeight + 1;
    report_index.nStatus = BLOCK_VALID_SCRIPTS;
    report_index.BuildSkip();
    CCoinsViewCache report_view{&coins};
    report_view.SetBestBlock(report_hash);
    report_view.StagePgnFactCommit({{}, FactHead{chain, report_hash}, {}});
    const auto report_batch = VerifiedTicketReportBatch::Verify(report_view, report_index, report_index.nHeight,
        report_anchor, *first, reports, {}, budget);
    DataStream encoded_reports;
    WriteCompactSize(encoded_reports, reports.size());
    for (const auto& report : reports) encoded_reports << report;
    const std::span report_witness{reinterpret_cast<const unsigned char*>(encoded_reports.data()),
                                   encoded_reports.size()};
    const auto decoded = DecodeTicketReportBatch(report_witness, report_witness.size());
    need(decoded && TicketReportBatchRoot(*decoded, chain, report_anchor.hashPrevBlock) ==
                    TicketReportBatchRoot(reports, chain, report_anchor.hashPrevBlock) &&
         !DecodeTicketReportBatch(report_witness.first(report_witness.size()-1), report_witness.size()) &&
         !DecodeTicketReportBatch(report_witness, report_witness.size()-1),
         "Canonical report-batch witness differs from committed bytes");
    const auto replica_batch = VerifiedTicketReportBatch::Verify(report_view, report_index, report_index.nHeight,
        report_anchor, *second, reports, {}, budget);
    need(report_batch && replica_batch && !report_batch->AuditChallenge(report_index, *range) &&
         !VerifiedTicketReportBatch::Verify(report_view, report_index, report_index.nHeight, report_anchor,
              *first, reports, {*range}, budget), "Report batch accepted a repeat or generated an early challenge");
    const auto seed = make_block(report_index, {CTxOut{0, CScript{} << OP_RETURN}}, 1593);
    const auto seed_hash = seed.GetHash();
    CBlockIndex seed_index{seed};
    seed_index.phashBlock = &seed_hash;
    seed_index.pprev = &report_index;
    seed_index.nHeight = report_index.nHeight + 1;
    seed_index.nStatus = BLOCK_VALID_SCRIPTS;
    seed_index.BuildSkip();
    const auto challenge_a = report_batch->AuditChallenge(seed_index, *range);
    const auto challenge_b = replica_batch->AuditChallenge(seed_index, *range);
    need(challenge_a && challenge_b && challenge_a->seed == seed_hash &&
         challenge_a->partitions == challenge_b->partitions &&
         challenge_a->partitions == NativeAuditPartitions(root, seed_hash) &&
         !report_batch->AuditChallenge(seed_index, plan.first_range + 5) &&
         !report_batch->AuditChallenge(expired, *range),
         "Audit used a noncanonical seed or a report absent from the commitment");
    const auto check_replacement = [&](CBlockIndex& previous, bool old_window_closed) {
        const TicketLanePlan replacement{*range, 1, previous.nHeight + 2, {peer}};
        const auto replacement_root = TicketLanePlanRoot(replacement, chain, previous.GetBlockHash());
        const auto block = make_block(previous, {CTxOut{0, AuditOpeningCommitmentScript(replacement_root,
                                                       TICKET_LANE_PLAN_TAG)}}, 1594);
        const auto hash = block.GetHash();
        CBlockIndex next{block};
        next.phashBlock = &hash;
        next.pprev = &previous;
        next.nHeight = previous.nHeight + 1;
        next.nStatus = BLOCK_VALID_SCRIPTS;
        next.BuildSkip();
        CCoinsViewCache next_view{&coins};
        next_view.SetBestBlock(hash);
        next_view.StagePgnFactCommit({{}, FactHead{chain, hash}, {}});
        const auto new_plan = VerifiedTicketLanes::Verify(next_view, next, next.nHeight, block, replacement, domain_end);
        const std::span previous_plans{&*first, 1};
        need(new_plan && new_plan->CanFollow(next, previous_plans, {}) == old_window_closed &&
             !new_plan->CanFollow(next, previous_plans, {*range}) &&
             new_plan->Range(peer, 0) == range && !new_plan->Range(actor, 0),
             "A range was reused while its previous lease or report was still valid");
    };
    check_replacement(anchor_index, false);
    check_replacement(expired, true);
    const auto with_plan = [&](CBlockIndex& parent, uint64_t range, const auto& verify) {
        const TicketLanePlan plan{range, 1, parent.nHeight + 8, {actor}};
        const auto root = TicketLanePlanRoot(plan, chain, parent.GetBlockHash());
        const auto block = make_block(parent, {CTxOut{0, AuditOpeningCommitmentScript(root, TICKET_LANE_PLAN_TAG)}}, 1595);
        const auto hash = block.GetHash();
        CBlockIndex index{block};
        index.phashBlock = &hash;
        index.pprev = &parent;
        index.nHeight = parent.nHeight + 1;
        index.nStatus = BLOCK_VALID_SCRIPTS;
        index.BuildSkip();
        CCoinsViewCache candidate{&coins};
        candidate.SetBestBlock(hash);
        candidate.StagePgnFactCommit({{}, FactHead{chain, hash}, {}});
        const auto verified = VerifiedTicketLanes::Verify(candidate, index, index.nHeight, block, plan, domain_end);
        need(verified.has_value(), "Unable to verify the overlapping-plan fixture");
        verify(index, *verified);
    };
    with_plan(seed_index, 1300, [&](CBlockIndex& older_tip, const auto& older) {
        with_plan(older_tip, 1500, [&](CBlockIndex& last_tip, const auto& last) {
            with_plan(last_tip, 1300, [&](CBlockIndex& next, const auto& reuse) {
                const std::array all{older, last};
                need(reuse.CanFollow(next, std::span{&last, 1}, {}) &&
                     !reuse.CanFollow(next, all, {}),
                     "A newer disjoint plan masked an older live lease");
            });
        });
    });
    std::cout << "{\"deterministic_ticket_lanes\":true,\"miners\":2,\"unique_ranges\":" << unique.size()
              << ",\"ticket_request_outputs\":0,\"anchored_plans\":1,\"wrong_actor_root_or_branch_refused\":true,"
                 "\"signed_reports_in_one_commitment\":2,\"challenge_waits_for_later_canonical_seed\":true,"
                 "\"duplicate_report_range_refused\":true,\"expired_unreported_range_reissued\":true,"
                 "\"still_valid_or_reported_range_not_reissued\":true,"
                 "\"older_live_plan_overlap_rejected\":true,"
                 "\"report_batch_witness_roundtrip\":true}\n";
}

template <typename MakeBlock>
void CheckCreditlessTicketAdmission(const CCoinsView& view, CBlockIndex& parent,
    const NativeRequestHistoryArchive& history, const RangePolicyReadBudget& policy,
    const RangeScheduleBudget& schedule, ScriptWorkBudget signature, MakeBlock make_block,
    const uint256& chain, const CKey& key)
{
    const auto genesis = parent.GetAncestor(0)->GetBlockHash();
    const NativeWorkDutyActivation epoch{chain, genesis, genesis, 0, parent.nHeight - 1, parent.nHeight - 1};
    std::optional<VerifiedRequestRegistry> registry;
    const RequestReplayBudget replay{schedule.maximum_blocks, schedule.maximum_requests,
                                    schedule.archive, schedule.scan};
    need(ReplayConfirmedRequestHistoryToParent(view, parent, history, registry, replay).verdict ==
             RequestReplayVerdict::AtParent && registry,
         "Creditless comparison has no authenticated request registry");

    const auto actor = GetScriptForDestination(WitnessV0KeyHash(key.GetPubKey()));
    const auto envelope = [&](const CBlockIndex& anchor) {
        TicketRequest request{chain, anchor.GetBlockHash(), anchor.nHeight, actor, actor};
        const auto id = TicketRequestIdentity(request, schedule.scan.request);
        need(id.has_value(), "Creditless request identity missing");
        const auto challenge = ScriptWorkChallenge({chain, *id, request.anchor}, actor, signature);
        need(challenge.has_value(), "Creditless request challenge missing");
        const auto encoded = BuildTicketRequestEnvelope(request, sign(*challenge, key), schedule.scan.request);
        need(encoded.envelope.has_value(), "Cannot encode a correctly signed ticket request");
        return CTxOut{0, encoded.envelope->Script()};
    };
    const auto compare = [&](const std::vector<CTxOut>& outputs) {
        return VerifyProposedTicketRequests(view, parent, *registry, make_block(parent, outputs, 1580),
                                            schedule.scan, schedule.maximum_requests);
    };
    const auto request = envelope(parent);
    const auto candidate = compare({request});
    need(candidate.batch && candidate.batch->Requests().size() == 1, "Valid signed request failed baseline checks");
    const auto historic = ReadNativeWorkDutyState(view, parent, history, policy, schedule, signature, epoch);
    need(historic.has_value(), "Comparison needs the same authenticated legacy duty state");
    const auto duty = InspectAutomaticNativeWorkDuty(historic->audits, parent, actor, historic->spent,
                                                      epoch.first_assignment_height);
    need(duty.checked.verdict == NativeDutyVerdict::AuditRequired && duty.references.size() == 1 &&
         !VerifyProposedNativeWorkDuties(view, parent, history, *candidate.batch, policy, schedule, signature, epoch),
         "Comparison failed to isolate the audit-credit gate");
    need(VerifyTicketAdmissionWithoutAuditCredits(view, parent, *candidate.batch, epoch),
         "Valid signed ticket still depends on audit credits");
    auto future = epoch;
    future.height = parent.nHeight + 2;
    auto forged = request;
    forged.scriptPubKey.back() ^= 1;
    need(!VerifyTicketAdmissionWithoutAuditCredits(view, parent, *candidate.batch, future) &&
         compare({forged}).verdict == ProposedRequestVerdict::InvalidEnvelope &&
         compare({request, request}).verdict == ProposedRequestVerdict::DuplicateRequestId &&
         compare({envelope(*parent.pprev)}).verdict == ProposedRequestVerdict::InvalidAnchor,
         "Epoch guard, signature, duplicate or anchor expiry check regressed");
    std::cout << "{\"creditless_ticket_admission\":true,\"valid_same_ticket_stock_held\":true,"
                 "\"valid_same_ticket_candidate_admitted\":true,\"forgery_duplicate_stale_refused\":true,"
                 "\"old_epoch_preserved\":true,\"gpu_work_changed\":false}\n";
}

inline bool CheckTransferredDetachedWitness(const fs::path& path, const CCoinsView& view,
    const CBlockIndex& parent, const CBlock& settlement, const NativeRequestHistoryArchive& history,
    const RangePolicyReadBudget& policy, const RangeScheduleBudget& schedule, ScriptWorkBudget signature,
    const NativeAuditLedger& expected, std::span<const std::byte> generated)
{
    const auto incoming_path = path / "detached-incoming.bin";
    if (!fs::exists(incoming_path)) {
        std::ofstream outbound{fs::PathToString(path / "detached-outgoing.bin"), std::ios::binary};
        outbound.write(reinterpret_cast<const char*>(generated.data()), generated.size());
        need(outbound.good(), "Unable to export exact detached witness");
        return false;
    }
    constexpr size_t maximum = 1 << 20;
    need(fs::is_regular_file(incoming_path) && fs::file_size(incoming_path) <= maximum,
         "Transferred detached proof exceeds test bounds");
    std::vector<std::byte> incoming(fs::file_size(incoming_path));
    std::ifstream source{fs::PathToString(incoming_path), std::ios::binary};
    source.read(reinterpret_cast<char*>(incoming.data()), incoming.size());
    need(source.good() && source.peek() == std::char_traits<char>::eof(), "Unable to read exact transferred witness");
    const auto received = VerifyDetachedAuditBlock(view, parent, settlement, history, policy, schedule,
                                                    signature, incoming, maximum);
    need(received && NativeAuditReplaySame(*received, expected), "Transferred detached proof refused by receiver");
    return true;
}

// Verify the signing anchor on the active branch. Application still needs to
// revalidate the report, both assignments and their commitments at the tip.
inline bool HasCanonicalOpeningSignature(const uint256& chain, const uint256& report_root,
    const CBlockIndex& tip, int anchor_height, const NativeAuditEvent& event, ScriptWorkBudget budget)
{
    if (event.action != NativeAuditAction::ReportReveal && event.action != NativeAuditAction::Reveal) return false;
    const auto* anchor = tip.GetAncestor(anchor_height);
    if (!anchor || event.parent.IsNull() || anchor->GetBlockHash() != event.parent) return false;
    const auto identity = NativeAuditWorkIdentity(chain, report_root, event);
    return VerifyScriptWork({chain, identity, event.parent}, event.actor, event.signature, budget).proof.has_value();
}

template <typename MakeBlock>
void CheckNativeAuditDisclosureBatch(const fs::path& path, const uint256& chain,
    CBlockIndex& parent, NativeRequestHistoryArchive& history,
    RangePolicyReadBudget policy, RangeScheduleBudget schedule, ScriptWorkBudget signature,
    MakeBlock make_block, const uint256& report_root, const std::vector<CTxOut>& disclosures)
{
    CCoinsViewDB coins{{.path = path / "disclosure-batch", .cache_bytes = 1 << 20,
        .memory_only = true, .wipe_data = false}, {}};
    CCoinsViewCache view{&coins};
    view.SetBestBlock(parent.GetBlockHash());
    view.StagePgnFactCommit({{}, FactHead{chain, parent.GetBlockHash()}, {}});
    const auto verify = [&](const std::vector<CTxOut>& outputs) {
        return VerifyProposedNativeAuditEvents(view, parent, history, make_block(parent, outputs, 1550),
            policy, schedule, signature);
    };
    need(disclosures.size() == 3 && verify(disclosures),
        "Owner disclosure and the two signed answers could not be proposed together");
    const std::vector<CTxOut> just_answers(disclosures.begin() + 1, disclosures.end());
    need(!verify(just_answers), "Unsigned owner contents were bypassed by an auditor reveal");
    auto reversed = disclosures;
    std::rotate(reversed.begin(), reversed.begin() + 1, reversed.end());
    need(!verify(reversed), "An auditor was allowed to reveal before the owner");
    const auto batch = [&](const std::vector<CTxOut>& outputs) {
        return HasCompleteAuditOpenings(outputs) && verify(outputs);
    };
    const std::vector<CTxOut> owner_only{disclosures.front()};
    const std::vector<CTxOut> partial(disclosures.begin(), disclosures.end() - 1);
    auto duplicate_slot = disclosures;
    duplicate_slot.back() = duplicate_slot[1];
    need(verify(owner_only) && verify(partial), "Stock incomplete-settlement controls changed");
    need(!batch(owner_only) && !batch(partial), "Candidate published the report without both openings");
    need(batch(disclosures), "Candidate rejected three valid and ordered openings");
    need(!batch(reversed) && !batch(duplicate_slot), "Candidate accepted unordered or repeated openings");
    const auto commitment = AuditOpeningCommitment(chain, parent.GetBlockHash(), disclosures);
    const auto verify_witness = [&](const std::vector<CTxOut>& witness, const uint256& anchor) {
        return !witness.empty() && anchor == parent.GetBlockHash() &&
               AuditOpeningCommitment(chain, anchor, witness) == commitment && batch(witness);
    };
    need(verify_witness(disclosures, parent.GetBlockHash()), "Anchored commitment lost a valid witness");
    need(!verify_witness({}, parent.GetBlockHash()) && !verify_witness(partial, parent.GetBlockHash()) &&
         !verify_witness(duplicate_slot, parent.GetBlockHash()) && !verify_witness(disclosures, uint256{}),
         "Anchored closure accepted missing, altered or differently anchored evidence");
    auto arrivals = reversed;
    arrivals.push_back(disclosures[1]);
    const std::array eligible{parent.GetBlockHash()};
    const auto collected = CollectCompleteAuditOpenings(eligible, arrivals);
    need(verify_witness(collected, parent.GetBlockHash()), "Delivery order or retry changed the committed audit batch");
    need(CollectCompleteAuditOpenings(eligible, partial).empty() &&
         CollectCompleteAuditOpenings({}, arrivals).empty(),
         "Incomplete or stale openings were forwarded for publication");
    const std::vector<CTxOut> marker{CTxOut{0, CScript{} << OP_RETURN}};
    const auto successor = make_block(parent, marker, 1551);
    const auto successor_hash = successor.GetHash();
    CBlockIndex child{successor};
    child.phashBlock = &successor_hash;
    child.pprev = &parent;
    child.nHeight = parent.nHeight + 1;
    child.nTx = 1;
    child.nStatus = BLOCK_VALID_SCRIPTS;
    child.BuildSkip();
    const auto extension = make_block(child, marker, 1552);
    const auto extension_hash = extension.GetHash();
    CBlockIndex grandchild{extension};
    grandchild.phashBlock = &extension_hash;
    grandchild.pprev = &child;
    grandchild.nHeight = child.nHeight + 1;
    grandchild.nTx = 1;
    grandchild.nStatus = BLOCK_VALID_SCRIPTS;
    grandchild.BuildSkip();
    const auto orphan = make_block(*parent.pprev, marker, 1553);
    const auto orphan_hash = orphan.GetHash();
    CBlockIndex sibling{orphan};
    sibling.phashBlock = &orphan_hash;
    sibling.pprev = parent.pprev;
    sibling.nHeight = parent.nHeight;
    sibling.BuildSkip();
    const std::array<const CBlockIndex*, 3> heads{&parent, &child, &grandchild};
    for (const auto& out : disclosures) {
        const auto opening = DecodeNativeAuditEnvelope(out.scriptPubKey);
        need(opening.has_value(), "Historical opening envelope changed");
        for (const auto* head : heads) {
            need(HasCanonicalOpeningSignature(chain, report_root, *head, parent.nHeight, *opening, signature),
                "An original signed opening was lost when the chain advanced");
        }
        need(!HasCanonicalOpeningSignature(chain, report_root, sibling, parent.nHeight, *opening, signature),
            "An opening was authorized on a branch without its signing anchor");
        need(!HasCanonicalOpeningSignature(chain, uint256{}, grandchild, parent.nHeight, *opening, signature),
            "An opening was authorized for another report root");
    }
    const auto signing_state = ReadNativeAuditLedger(view, parent, history, policy, schedule, signature);
    const auto add_empty_block = [&](const CBlockIndex& node, const CBlock& block) {
        CCoinsViewCache current{&coins};
        current.SetBestBlock(node.GetBlockHash());
        current.StagePgnFactCommit({{}, FactHead{chain, node.GetBlockHash()}, {}});
        need(history.StoreBlock(current, node, node.nHeight, block, schedule.archive) == RequestArchiveVerdict::Stored,
             "The candidate extension was not stored");
        return ReadNativeAuditLedger(current, node, history, policy, schedule, signature);
    };
    const auto intermediate = add_empty_block(child, successor);
    const auto current = add_empty_block(grandchild, extension);
    need(signing_state && intermediate && current, "An authenticated audit context is missing");
    const auto owner = DecodeNativeAuditEnvelope(disclosures.front().scriptPubKey);
    need(owner.has_value(), "Owner opening is missing");
    auto stock = *current;
    bool stock_refused = false;
    try { ApplyNativeAuditEvent(stock, *owner, grandchild, chain, signature); }
    catch (const std::exception&) { stock_refused = true; }
    need(stock_refused, "Stock suddenly accepts an opening signed for an ancestor");

    DataStream full_witness;
    full_witness << disclosures;
    const std::span<const std::byte> wire{full_witness.data(), full_witness.size()};
    const auto later_commitment = AuditOpeningCommitment(chain, grandchild.GetBlockHash(), disclosures);
    const auto commitment_script = AuditOpeningCommitmentScript(later_commitment);
    const CTxOut commitment_output{0, commitment_script};
    const auto settlement_block = make_block(grandchild, {commitment_output}, 1554);
    const auto on_chain = ReadAuditOpeningBlockCommitment(settlement_block);
    need(on_chain && *on_chain == later_commitment, "The candidate block lost its compact commitment");
    need(!ReadAuditOpeningBlockCommitment(make_block(grandchild, {commitment_output, commitment_output}, 1555)),
         "A candidate block accepted multiple opening commitments");
    const auto apply_wire = [&](NativeAuditLedger& state, const Digest& root, std::span<const std::byte> bytes) {
        return VerifyAndApplyAuditOpeningWitness(state, grandchild, parent, *signing_state, chain,
                                               signature, root, bytes, wire.size());
    };
    auto accepted = *current;
    need(apply_wire(accepted, *on_chain, wire),
         "The complete ancestor-bound settlement was refused");
    const auto& settled = accepted.at(owner->request);
    need(NativeAuditReportQualified(accepted, settled) &&
         settled.jobs[0]->passed_height == grandchild.nHeight + 1 &&
         settled.jobs[1]->passed_height == grandchild.nHeight + 1,
         "The original openings did not settle at the later candidate height");
    CCoinsViewCache tip_view{&coins};
    tip_view.SetBestBlock(grandchild.GetBlockHash());
    tip_view.StagePgnFactCommit({{}, FactHead{chain, grandchild.GetBlockHash()}, {}});
    const auto with_witness = VerifyAuditOpeningBlock(tip_view, grandchild, settlement_block,
        history, policy, schedule, signature, wire, wire.size());
    need(with_witness && NativeAuditReplaySame(*with_witness, accepted),
         "Native archive and settlement block differed from the direct settlement");
    need(!VerifyAuditOpeningBlock(tip_view, grandchild, settlement_block,
             history, policy, schedule, signature, {}, wire.size()),
         "Native archive accepted a missing witness");

    const auto sign_at = [&](const CTxOut& out, const CBlockIndex& anchor) {
        auto opening = DecodeNativeAuditEnvelope(out.scriptPubKey);
        need(opening.has_value(), "Missing opening to sign");
        for (const unsigned scalar : {1U, 2U, 3U}) {
            const auto key = known(scalar);
            if (GetScriptForDestination(WitnessV0KeyHash(key.GetPubKey())) != opening->actor) continue;
            opening->parent = anchor.GetBlockHash();
            const auto challenge = ScriptWorkChallenge({chain, NativeAuditWorkIdentity(chain, report_root, *opening),
                                                        opening->parent}, opening->actor, signature);
            need(challenge.has_value(), "Missing signature challenge");
            opening->signature = sign(*challenge, key);
            const auto script = BuildNativeAuditEnvelope(*opening);
            need(script.has_value(), "The new anchor did not encode");
            return CTxOut{0, *script};
        }
        throw std::runtime_error("Missing audit test key");
    };
    auto mixed = disclosures;
    mixed[1] = sign_at(disclosures[1], child);
    mixed[2] = sign_at(disclosures[2], grandchild);
    const std::array mixed_anchors{parent.GetBlockHash(), child.GetBlockHash(), grandchild.GetBlockHash()};
    auto mixed_arrivals = mixed;
    std::reverse(mixed_arrivals.begin(), mixed_arrivals.end());
    mixed_arrivals.push_back(mixed[1]);
    const auto canonical = CollectCompleteAuditOpenings(mixed_anchors, mixed_arrivals);
    need(canonical == mixed && CollectCompleteAuditOpenings(eligible, mixed_arrivals).empty(),
         "Collection did not preserve canonical order across different heads");
    const auto verify_mixed = [&](const std::vector<CTxOut>& openings) {
        DataStream serialized;
        serialized << openings;
        const auto root = AuditOpeningCommitment(chain, grandchild.GetBlockHash(), openings);
        const auto block = make_block(grandchild, {CTxOut{0, AuditOpeningCommitmentScript(root)}}, 1557);
        return VerifyAuditOpeningBlock(tip_view, grandchild, block, history, policy, schedule, signature,
            {serialized.data(), serialized.size()}, serialized.size());
    };
    const auto mixed_result = verify_mixed(canonical);
    need(mixed_result && NativeAuditReplaySame(*mixed_result, accepted),
         "Three genuinely signed canonical heads changed the settlement");
    auto orphaned = mixed;
    orphaned[2] = sign_at(disclosures[2], sibling);
    need(!verify_mixed(orphaned), "A correctly signed opening from another branch was accepted");
    auto premature = mixed;
    premature[0] = sign_at(disclosures[0], *parent.pprev);
    need(!verify_mixed(premature), "An opening signed before the last commitment was accepted");

    const auto first_answer = DecodeNativeAuditEnvelope(disclosures[1].scriptPubKey);
    const auto second_answer = DecodeNativeAuditEnvelope(disclosures[2].scriptPubKey);
    need(first_answer && second_answer, "Detached audit fixture needs two native answers");
    if (first_answer->actor != second_answer->actor && first_answer->actor != owner->actor &&
        second_answer->actor != owner->actor) {
        CheckDeterministicTicketLanes(coins, grandchild, chain, signature, make_block);
        const auto policy_on_branch = ReadChainRangePolicy(tip_view, grandchild, history, schedule.archive, policy);
        need(policy_on_branch.policy.has_value(), "Native range policy is missing for lane report verification");
        CheckAuditOfLaneReport(coins, grandchild, *current, *policy_on_branch.policy, signature, make_block);
        auto* briefing = parent.GetAncestor(parent.nHeight - 3);
        need(briefing, "Detached audit needs the canonical report briefing");
        std::array<CBlock, 3> empty_blocks;
        std::array<uint256, 3> empty_hashes;
        std::array<std::optional<CBlockIndex>, 3> empty_index;
        auto* tip = briefing;
        std::optional<NativeAuditLedger> undisclosed;
        for (size_t i = 0; i < empty_blocks.size(); ++i) {
            empty_blocks[i] = make_block(*tip, marker, 1561 + i);
            empty_hashes[i] = empty_blocks[i].GetHash();
            auto& next = empty_index[i].emplace(empty_blocks[i]);
            next.phashBlock = &empty_hashes[i];
            next.pprev = tip;
            next.nHeight = tip->nHeight + 1;
            next.nTx = 1;
            next.nStatus = BLOCK_VALID_SCRIPTS;
            next.BuildSkip();
            tip = &next;
            undisclosed = add_empty_block(next, empty_blocks[i]);
            need(undisclosed.has_value(), "Independent empty extension did not replay");
        }
        need(undisclosed && !undisclosed->at(owner->request).jobs[0] && !undisclosed->at(owner->request).jobs[1],
             "Detached demonstration already had canonical audit events");
        const auto draft = [&](NativeAuditEvent event, NativeAuditAction action, Bytes body) {
            event.action = action;
            event.body = std::move(body);
            const auto script = BuildNativeAuditEnvelope(event);
            need(script.has_value(), "Detached audit event did not encode");
            return sign_at(CTxOut{0, *script}, *briefing);
        };
        const auto commit_body = [](const Bytes& data) {
            const auto hash = AuditSha(data);
            return Bytes{hash.begin(), hash.end()};
        };
        DetachedAuditTranscript transcript{
            draft(*first_answer, NativeAuditAction::Assign, NativeTimedAuditAssignmentBody()),
            draft(*first_answer, NativeAuditAction::Commit, commit_body(first_answer->body)),
            draft(*second_answer, NativeAuditAction::Assign, NativeTimedAuditAssignmentBody()),
            draft(*second_answer, NativeAuditAction::Commit, commit_body(second_answer->body)),
            sign_at(disclosures[0], *briefing), sign_at(disclosures[1], *briefing), sign_at(disclosures[2], *briefing)};
        const auto release_id = DetachedAuditReleaseIdentity(chain, briefing->GetBlockHash(), report_root, transcript);
        const auto release_challenge = ScriptWorkChallenge({chain, release_id, briefing->GetBlockHash()},
                                                           owner->actor, signature);
        need(release_challenge.has_value(), "Missing detached release challenge");
        const auto release = sign(*release_challenge, known(1));
        auto detached = *undisclosed;
        need(ApplyDetachedAuditTranscript(detached, *tip, *briefing, chain, signature, transcript, release),
             "Complete independently signed audit failed without pre-existing audit events");
        const auto& receipt = detached.at(owner->request);
        need(receipt.expected == settled.expected && receipt.details_root == settled.details_root &&
             receipt.jobs[0]->reveal == settled.jobs[0]->reveal && receipt.jobs[1]->reveal == settled.jobs[1]->reveal &&
             receipt.jobs[0]->passed_height == tip->nHeight + 1 && receipt.jobs[1]->passed_height == tip->nHeight + 1 &&
             NativeAuditOperatorsIndependent(detached, receipt),
             "Detached receipt did not preserve the checked report and independent answers");
        need(!ApplyDetachedAuditTranscript(detached, *tip, *briefing, chain, signature, transcript, release),
             "A detached closure was duplicated");
        auto rejected = *undisclosed;
        auto substitute = transcript;
        substitute[3] = draft(*second_answer, NativeAuditAction::Commit, Bytes(32, 7));
        need(!ApplyDetachedAuditTranscript(rejected, *tip, *briefing, chain, signature, substitute, release) &&
             !ApplyDetachedAuditTranscript(rejected, *tip, *briefing, chain, signature, transcript, {}) &&
             NativeAuditReplaySame(rejected, *undisclosed),
             "Missing release or a substituted commitment authorized changes");
        auto invalid_answer = *second_answer;
        invalid_answer.body.back() ^= 1;
        substitute = transcript;
        substitute[6] = draft(invalid_answer, NativeAuditAction::Reveal, invalid_answer.body);
        need(!ApplyDetachedAuditTranscript(rejected, *tip, *briefing, chain, signature, substitute, release) &&
             NativeAuditReplaySame(rejected, *undisclosed),
             "A late invalid answer leaked incomplete admission or settlement");
        CCoinsViewCache settlement_view{&coins};
        settlement_view.SetBestBlock(tip->GetBlockHash());
        settlement_view.StagePgnFactCommit({{}, FactHead{chain, tip->GetBlockHash()}, {}});
        const DetachedAuditReceipt packed{briefing->nHeight, transcript, release};
        DataStream encoded;
        encoded << std::vector<DetachedAuditReceipt>{packed};
        const std::span<const std::byte> packed_wire{encoded.data(), encoded.size()};
        CCoinsViewCache briefing_view{&coins};
        briefing_view.SetBestBlock(briefing->GetBlockHash());
        briefing_view.StagePgnFactCommit({{}, FactHead{chain, briefing->GetBlockHash()}, {}});
        const auto direct_root = DetachedAuditBlockCommitment(chain, briefing->GetBlockHash(), packed_wire);
        const auto immediate = make_block(*briefing,
            {CTxOut{0, AuditOpeningCommitmentScript(direct_root, DETACHED_AUDIT_COMMITMENT_TAG)}}, 1569);
        const auto immediate_state = VerifyDetachedAuditBlock(briefing_view, *briefing, immediate, history,
            policy, schedule, signature, packed_wire, packed_wire.size());
        need(immediate_state && NativeAuditReportQualified(*immediate_state, immediate_state->at(owner->request)) &&
             immediate_state->at(owner->request).jobs[0]->passed_height == briefing->nHeight + 1 &&
             immediate_state->at(owner->request).jobs[1]->passed_height == briefing->nHeight + 1,
             "Detached closure required intermediary blocks after the shared seed");
        const auto root = DetachedAuditBlockCommitment(chain, tip->GetBlockHash(), packed_wire);
        const auto script = AuditOpeningCommitmentScript(root, DETACHED_AUDIT_COMMITMENT_TAG);
        const auto settlement = make_block(*tip, {CTxOut{0, script}}, 1570);
        using Verdict = DetachedAuditBlockStatus;
        const auto pending = CheckDetachedAuditBlock(settlement_view, *tip, settlement, history, policy,
            schedule, signature, {}, packed_wire.size());
        need(pending.status == Verdict::WaitingForWitness && pending.commitment == std::optional{root},
             "An unavailable candidate witness was not reported as fetchable");
        const auto validated = VerifyDetachedAuditBlock(settlement_view, *tip, settlement, history, policy,
                                                        schedule, signature, packed_wire, packed_wire.size());
        need(validated && NativeAuditReplaySame(*validated, detached), "Detached block authorization differed");

        NativeRequestHistoryArchive replica{path / "detached-replica", 1 << 20};
        need(CheckDetachedAuditBlock(settlement_view, *tip, settlement, replica, policy, schedule,
             signature, packed_wire, packed_wire.size()).status == Verdict::HistoryUnavailable,
             "Empty replica borrowed another archive's authority");
        for (int height = 0; height <= tip->nHeight; ++height) {
            const auto stored = history.Load(settlement_view, *tip, height, schedule.archive);
            const auto* index = tip->GetAncestor(height);
            need(stored.block && index, "Fixture source cannot reconstruct authenticated replica input");
            CBlock replica_block{index->GetBlockHeader()};
            replica_block.vtx = {stored.block->Coinbase()};
            need(replica.StoreBlock(settlement_view, *tip, height, replica_block, schedule.archive) ==
                 RequestArchiveVerdict::Stored, "Independent verification of replica input failed");
        }
        const auto replicated = VerifyDetachedAuditBlock(settlement_view, *tip, settlement, replica, policy,
                                                         schedule, signature, packed_wire, packed_wire.size());
        need(replicated && NativeAuditReplaySame(*replicated, *validated),
             "Independent archive came to another settlement");
        const bool received_from_peer = CheckTransferredDetachedWitness(path, settlement_view, *tip, settlement,
            replica, policy, schedule, signature, *validated, packed_wire);
        auto corrupted = std::vector<std::byte>{packed_wire.begin(), packed_wire.end()};
        corrupted.back() ^= std::byte{1};
        need(CheckDetachedAuditBlock(settlement_view, *tip, settlement, replica, policy, schedule,
             signature, corrupted, corrupted.size()).status == Verdict::WrongWitness,
             "Corrupted detached witness matched the block");
        auto wrong_body = settlement;
        wrong_body.vtx = empty_blocks.back().vtx;
        need(CheckDetachedAuditBlock(settlement_view, *tip, wrong_body, replica, policy, schedule,
             signature, packed_wire, packed_wire.size()).status == Verdict::InvalidCandidate,
             "A replaced block body was accepted under the old Merkle root");
        DataStream duplicate;
        duplicate << std::vector<DetachedAuditReceipt>{packed, packed};
        const std::span<const std::byte> duplicate_wire{duplicate.data(), duplicate.size()};
        const auto duplicate_root = DetachedAuditBlockCommitment(chain, tip->GetBlockHash(), duplicate_wire);
        const auto duplicate_block = make_block(*tip,
            {CTxOut{0, AuditOpeningCommitmentScript(duplicate_root, DETACHED_AUDIT_COMMITMENT_TAG)}}, 1571);
        need(CheckDetachedAuditBlock(settlement_view, *tip, duplicate_block, replica, policy, schedule,
             signature, duplicate_wire, duplicate_wire.size()).status == Verdict::InvalidCandidate,
             "Duplicate range receipt could be finalized");

        const auto proof_path = path / "detached-proofs";
        {
            AuditOpeningWitnessArchive proofs{proof_path, 1 << 20};
            const auto stored = proofs.VerifyAndStoreDetached(settlement_view, *tip, settlement, replica,
                policy, schedule, signature, packed_wire, packed_wire.size());
            need(stored && NativeAuditReplaySame(*stored, detached), "Detached witness was not persisted");
        }
        const auto accepted_hash = settlement.GetHash();
        CBlockIndex accepted_index{settlement};
        accepted_index.phashBlock = &accepted_hash;
        accepted_index.pprev = tip;
        accepted_index.nHeight = tip->nHeight + 1;
        accepted_index.nTx = 1;
        accepted_index.nStatus = BLOCK_VALID_SCRIPTS;
        accepted_index.BuildSkip();
        CCoinsViewCache accepted_view{&coins};
        accepted_view.SetBestBlock(accepted_hash);
        accepted_view.StagePgnFactCommit({{}, FactHead{chain, accepted_hash}, {}});
        need(replica.StoreBlock(accepted_view, accepted_index, accepted_index.nHeight, settlement, schedule.archive) ==
             RequestArchiveVerdict::Stored, "Detached settlement did not enter fixture history");
        const AuditOpeningWitnessArchive reopened_proofs{proof_path, 1 << 20};
        const auto served_proof = reopened_proofs.ReadConfirmedDetached(accepted_view, accepted_index,
            accepted_index.nHeight, settlement, packed_wire.size());
        need(served_proof && std::ranges::equal(std::as_bytes(std::span{*served_proof}), packed_wire) &&
             !reopened_proofs.ReadConfirmedDetached(settlement_view, *tip, accepted_index.nHeight, settlement,
                 packed_wire.size()) &&
             !reopened_proofs.ReadConfirmedDetached(accepted_view, accepted_index, accepted_index.nHeight,
                 wrong_body, packed_wire.size()), "Detached peer relay served an orphaned or altered commitment");
        {
            const AuditOpeningWitnessArchive empty_proofs{path / "detached-unavailable", 1 << 20};
            need(!ReadDetachedAuditLedger(accepted_view, accepted_index, replica, policy, schedule, signature,
                     &empty_proofs, packed_wire.size()), "Missing historical proof was silently skipped");
        }
        const auto replayed = ReadDetachedAuditLedger(accepted_view, accepted_index, replica, policy, schedule,
                                                     signature, &reopened_proofs, packed_wire.size());
        need(replayed && NativeAuditReplaySame(*replayed, detached), "Detached audit disappeared on replay after reopen");
        size_t initial_reads{}, forward_reads{}, exact_tip_reads{}, reorg_reads{};
        const auto at_previous_tip = reopened_proofs.ReadDetachedIncremental(settlement_view, *tip, replica,
            policy, schedule, signature, packed_wire.size(), &initial_reads);
        const auto at_next_tip = reopened_proofs.ReadDetachedIncremental(accepted_view, accepted_index, replica,
            policy, schedule, signature, packed_wire.size(), &forward_reads);
        const auto at_same_tip = reopened_proofs.ReadDetachedIncremental(accepted_view, accepted_index, replica,
            policy, schedule, signature, packed_wire.size(), &exact_tip_reads);
        need(at_previous_tip && NativeAuditReplaySame(*at_previous_tip, *undisclosed) && at_next_tip &&
             NativeAuditReplaySame(*at_next_tip, *replayed) && at_same_tip &&
             NativeAuditReplaySame(*at_same_tip, *replayed) && initial_reads == static_cast<size_t>(tip->nHeight) &&
             forward_reads == 1 && exact_tip_reads == 0, "Warm replay did not preserve the receipt at lower scan cost");
        const auto repeat_root = DetachedAuditBlockCommitment(chain, accepted_hash, packed_wire);
        const auto repeat_block = make_block(accepted_index,
            {CTxOut{0, AuditOpeningCommitmentScript(repeat_root, DETACHED_AUDIT_COMMITMENT_TAG)}}, 1572);
        need(!VerifyDetachedAuditBlock(accepted_view, accepted_index, repeat_block, replica, policy, schedule,
                 signature, packed_wire, packed_wire.size(), &reopened_proofs),
             "A different block settled a receipt already present in history");
        const auto displaced = reopened_proofs.ReadDetachedIncremental(settlement_view, *tip, replica,
            policy, schedule, signature, packed_wire.size(), &reorg_reads);
        need(displaced && NativeAuditReplaySame(*displaced, *undisclosed) &&
             reorg_reads == static_cast<size_t>(tip->nHeight), "Detached receipt outlived its branch");
        std::cout << "{\"detached_independent_audit_pass\":true,\"previous_canonical_audit_events\":0,"
                     "\"verified_signed_transcript_events\":7,\"signed_owner_release\":true,"
                     "\"same_report_and_answers\":true,\"wrong_commitment_or_late_answer_refused\":true,"
                     "\"two_independent_history_archives_agree\":true,\"corrupt_or_duplicate_receipt_refused\":true,"
                     "\"missing_data_does_not_invalidate_candidate\":true,\"wrong_block_body_refused\":true,"
                     "\"confirmed_receipt_replayed_after_reopen\":true,\"missing_historical_witness_refused\":true,"
                     "\"cross_block_duplicates_refused\":true,\"reorganization_withdraws_receipt\":true,"
                     "\"confirmed_detached_witness_available_for_relay\":true,"
                     "\"transferred_witness_validated\":" << (received_from_peer ? "true" : "false")
                  << ",\"cold_audit_blocks_scanned\":" << accepted_index.nHeight
                  << ",\"forward_audit_blocks_scanned\":" << forward_reads
                  << ",\"same_head_audit_blocks_scanned\":" << exact_tip_reads
                  << ",\"legacy_blocks_with_audit_events\":" << (parent.nHeight + 1 - briefing->nHeight)
                  << ",\"candidate_blocks_with_audit_settlement\":1"
                  << ",\"detached_witness_bytes\":" << packed_wire.size()
                  << ",\"detached_commitment_script_bytes\":" << script.size() << "}\n";
    }
    const auto witness_path = path / "settlement-witnesses";
    {
        AuditOpeningWitnessArchive witness_archive{witness_path, 1 << 20};
        const auto written = witness_archive.VerifyAndStore(tip_view, grandchild, settlement_block,
            history, policy, schedule, signature, wire, wire.size());
        need(written && NativeAuditReplaySame(*written, accepted), "Verified witness was not committed to the archive");
        need(witness_archive.VerifyAndStore(tip_view, grandchild, settlement_block,
                 history, policy, schedule, signature, wire, wire.size()).has_value(),
             "Retry storing a previously verified witness was rejected");
    }
    const AuditOpeningWitnessArchive reopened{witness_path, 1 << 20};
    const auto retained = reopened.Read(chain, *on_chain, wire.size());
    need(retained && std::as_bytes(std::span{*retained}).size() == wire.size(), "Verified witness could not be reopened");
    const auto restored = VerifyAuditOpeningBlock(tip_view, grandchild, settlement_block,
        history, policy, schedule, signature, std::as_bytes(std::span{*retained}), wire.size());
    need(restored && NativeAuditReplaySame(*restored, accepted) && !reopened.Read(chain, *on_chain, wire.size() - 1),
         "The reopened witness did not match the authenticated settlement or its read bound");
    need(!reopened.ReadConfirmed(tip_view, grandchild, grandchild.nHeight + 1, settlement_block, wire.size()),
         "An unconfirmed proposal exposed its witness through the confirmed reader");
    const auto candidate_hash = settlement_block.GetHash();
    CBlockIndex confirmed{settlement_block};
    confirmed.phashBlock = &candidate_hash;
    confirmed.pprev = &grandchild;
    confirmed.nHeight = grandchild.nHeight + 1;
    confirmed.nTx = 1;
    confirmed.nStatus = BLOCK_VALID_SCRIPTS;
    confirmed.BuildSkip();
    CCoinsViewCache confirmed_view{&coins};
    confirmed_view.SetBestBlock(candidate_hash);
    confirmed_view.StagePgnFactCommit({{}, FactHead{chain, candidate_hash}, {}});
    const auto served = reopened.ReadConfirmed(confirmed_view, confirmed, confirmed.nHeight, settlement_block, wire.size());
    need(served && *served == *retained, "Confirmed branch did not serve the verified original witness");
    auto altered_block = settlement_block;
    const auto different_coinbase = make_block(grandchild, marker, 1556);
    altered_block.vtx = different_coinbase.vtx;
    need(!reopened.ReadConfirmed(confirmed_view, confirmed, confirmed.nHeight, altered_block, wire.size()) &&
         !reopened.ReadConfirmed(tip_view, sibling, confirmed.nHeight, settlement_block, wire.size()),
         "A false transaction root or displaced witness was served as confirmed");
    auto changed = *current;
    ++changed.at(owner->request).jobs[0]->attempt;
    need(!apply_wire(changed, later_commitment, wire) &&
         !changed.at(owner->request).expected,
         "A report was exposed under a changed attempt");
    need(!apply_wire(accepted, later_commitment, wire),
         "An already settled report was authorized a second time");
    auto last = DecodeNativeAuditEnvelope(disclosures.back().scriptPubKey);
    need(last && !last->signature.empty(), "The final opening lacks a signature");
    last->signature.back() ^= 1;
    const auto tampered = BuildNativeAuditEnvelope(*last);
    need(tampered.has_value(), "The final-opening failure fixture is malformed");
    auto interrupted = disclosures;
    interrupted.back().scriptPubKey = *tampered;
    DataStream interrupted_witness;
    interrupted_witness << interrupted;
    const std::span<const std::byte> invalid_wire{interrupted_witness.data(), interrupted_witness.size()};
    auto rollback = *current;
    need(HasCompleteAuditOpenings(interrupted) &&
         !apply_wire(rollback, AuditOpeningCommitment(chain, grandchild.GetBlockHash(), interrupted), invalid_wire) &&
         NativeAuditReplaySame(rollback, *current),
         "A late invalid opening changed the current audit state");
    need(!apply_wire(rollback, commitment, wire) && NativeAuditReplaySame(rollback, *current),
         "Another settlement parent matched the current commitment");
    const auto decoded = DecodeAuditOpeningWitness(wire, wire.size());
    need(decoded && verify_witness(*decoded, parent.GetBlockHash()), "Transferred witness did not verify");
    const std::array<std::byte, 3> excessive_count{std::byte{0xfd}, std::byte{1}, std::byte{1}};
    std::vector<std::byte> trailing(wire.begin(), wire.end());
    trailing.push_back(std::byte{0});
    need(!DecodeAuditOpeningWitness(wire.first(wire.size() - 1), wire.size()) &&
         !DecodeAuditOpeningWitness(wire, wire.size() - 1) &&
         !DecodeAuditOpeningWitness(excessive_count, excessive_count.size()) &&
         !DecodeAuditOpeningWitness(trailing, trailing.size()), "Invalid witness framing was accepted");
    std::cout << "{\"coordination_disclosure_batch\":3,\"accepted_in_order\":true,"
                 "\"reject_without_owner\":true,\"reject_reveal_first\":true,"
                 "\"stock_accepts_partial\":true,\"candidate_accepts_complete\":true,"
                 "\"candidate_rejects_partial_and_duplicate\":true,"
                 "\"anchored_commitment_validates_witness\":true,\"commitment_without_witness_refused\":true,"
                 "\"out_of_order_delivery_preserves_commitment\":true,"
                 "\"canonical_descendant_signature_heads\":3,\"orphaned_signature_anchor_refused\":true,"
                 "\"stock_refuses_descendant_opening\":true,\"candidate_settles_at_descendant\":true,"
                 "\"changed_attempt_blocks_owner_disclosure\":true,\"last_opening_failure_rolls_back_batch\":true,"
                 "\"bounded_witness_roundtrip\":true,\"truncated_or_trailing_witness_refused\":true,"
                 "\"wire_witness_advances_audit_state\":true,\"wrong_settlement_parent_refused\":true,"
                 "\"compact_block_commitment_roundtrip\":true,\"duplicate_block_commitment_refused\":true,"
                 "\"native_archive_block_validation_matches_direct\":true,"
                 "\"three_distinct_signing_heads_settle_together\":true,"
                 "\"wrong_branch_and_precommit_signatures_refused\":true,"
                 "\"verified_witness_survives_restart\":true,\"duplicate_store_is_idempotent\":true,"
                 "\"confirmed_witness_served_only_on_active_branch\":true,"
                 "\"witness_bytes\":" << full_witness.size() << ",\"commitment_bytes\":" << commitment.size()
              << ",\"commitment_script_bytes\":" << commitment_script.size() << "}\n";
}

// The actual C3 proposed-event verifier and authenticated replay. The parent
// fixture supplies real signed BIP322 Enroll outputs and the committed report
// ancestry. This test does not stand in for Bootstrap PoW or ConnectTip.
template <typename MakeBlock, typename Enroll, typename CompareLedger>
void RunCoordinationBatchFixture(const fs::path& path, const uint256& chain,
    CCoinsViewCache& parent_view, CBlockIndex& parent, const CBlockIndex& wrong_parent,
    const CCoinsView& wrong_view, NativeRequestHistoryArchive& history,
    RangePolicyReadBudget policy, RangeScheduleBudget schedule, ScriptWorkBudget signature,
    MakeBlock make_block, Enroll enroll, CompareLedger compare)
{
    using Clock = std::chrono::steady_clock;
    constexpr std::array widths{1U, 16U, 64U, 128U};
    constexpr size_t samples = 7;
    // Match the stock local node bounds for dense bodies. The retained
    // history fixture's default scan admits only small setup bodies.
    schedule.archive = {4000000, 1U << 20};
    schedule.scan.maximum_outputs = 4000000;
    schedule.scan.maximum_script_bytes = 4000000;

    std::vector<CTxOut> signed_rows;
    // The authority in the parent already uses known(1).
    for (unsigned scalar = 2; scalar <= widths.back() + 1; ++scalar) {
        signed_rows.emplace_back(0, enroll(scalar));
    }
    const auto before = compare(parent_view, parent, history, policy, schedule, signature);
    need(before.has_value(), "Dense batch exact parent is unavailable");
    for (const auto width : widths) {
        const std::vector<CTxOut> outputs(signed_rows.begin(), signed_rows.begin() + width);
        const auto block = make_block(parent, outputs, 900 + width);
        const auto verify = [&] { return VerifyProposedNativeAuditEvents(parent_view, parent, history,
            block, policy, schedule, signature); };
        need(verify(), "Dense signed batch rejected by the stock proposed-event verifier");

        std::array<double, samples> wall_us{}, cpu_us{};
        for (size_t sample = 0; sample < samples; ++sample) {
            const auto wall_begin = Clock::now();
            const auto cpu_begin = std::clock();
            const auto accepted = verify();
            const auto cpu_end = std::clock();
            const auto wall_end = Clock::now();
            need(accepted, "The same signed batch changed verdict at the same parent");
            need(cpu_begin != std::clock_t(-1) && cpu_end >= cpu_begin, "Process CPU clock unavailable");
            wall_us[sample] = std::chrono::duration<double, std::micro>(wall_end - wall_begin).count();
            cpu_us[sample] = double(cpu_end - cpu_begin) * 1000000 / CLOCKS_PER_SEC;
        }
        std::sort(wall_us.begin(), wall_us.end());
        std::sort(cpu_us.begin(), cpu_us.end());

        const auto hash = block.GetHash();
        CBlockIndex child{block};
        child.phashBlock = &hash;
        child.pprev = &parent;
        child.nHeight = parent.nHeight + 1;
        child.nTx = 1;
        child.nStatus = BLOCK_VALID_SCRIPTS;
        child.BuildSkip();
        CCoinsViewDB coins{{.path = path / fs::u8path("density-" + std::to_string(width)),
            .cache_bytes = 1 << 20, .memory_only = true, .wipe_data = false}, {}};
        CCoinsViewCache child_view{&coins};
        child_view.SetBestBlock(hash);
        child_view.StagePgnFactCommit({{}, FactHead{chain, hash}, {}});
        need(history.StoreBlock(child_view, child, child.nHeight, block, schedule.archive) ==
            RequestArchiveVerdict::Stored, "Dense signed child failed archive storage");
        const auto replayed = compare(child_view, child, history, policy, schedule, signature);
        need(replayed && replayed->participants.size() == before->participants.size() + size_t(width),
            "Dense signed child replay lost participant state");
        for (unsigned scalar = 2; scalar <= width + 1; ++scalar) {
            const auto script = GetScriptForDestination(WitnessV0KeyHash(known(scalar).GetPubKey()));
            const Bytes actor{script.begin(), script.end()};
            uint256 operator_id;
            operator_id.begin()[0] = scalar;
            const auto found = replayed->participants.find(actor);
            need(found != replayed->participants.end() && found->second.may_audit &&
                found->second.operator_id == operator_id, "Dense child replay changed enrollment identity");
        }
        const auto still_parent = compare(parent_view, parent, history, policy, schedule, signature);
        need(still_parent && NativeAuditReplaySame(*before, *still_parent),
            "Proposal or orphan sibling polluted the authenticated parent");
        std::cout << "{\"coordination_batch_enroll\":" << width
            << ",\"median_wall_us\":" << wall_us[samples / 2]
            << ",\"median_process_cpu_us\":" << cpu_us[samples / 2]
            << ",\"same_parent_verdict\":true,\"whole_replay_equal\":true}\n";
    }

    const auto check = [&](const std::vector<CTxOut>& outputs) {
        const auto candidate = make_block(parent, outputs, 1300);
        return VerifyProposedNativeAuditEvents(parent_view, parent, history, candidate,
            policy, schedule, signature);
    };
    auto invalid_value = signed_rows;
    invalid_value.back().nValue = 1;
    need(!check(invalid_value), "Dense native audit accepted a payable audit output");
    auto limit = signed_rows;
    limit.insert(limit.end(), signed_rows.begin(), signed_rows.end());
    need(check(limit), "Stock 256-output audit cap rejected idempotent valid Enroll rows");
    limit.push_back(signed_rows.front());
    need(!check(limit), "Stock audit cap accepted 257 outputs");
    const auto valid = make_block(parent, signed_rows, 1301);
    need(!VerifyProposedNativeAuditEvents(wrong_view, wrong_parent, history, valid, policy,
        schedule, signature), "Valid signatures replayed at a different authenticated parent");
    std::cout << "{\"coordination_batch_enroll_pass\":true,\"audit_cap_256\":true,"
                 "\"reject_257\":true,\"reject_nonzero\":true,\"reject_wrong_parent\":true}\n";
}

} // namespace pgn::core::test
