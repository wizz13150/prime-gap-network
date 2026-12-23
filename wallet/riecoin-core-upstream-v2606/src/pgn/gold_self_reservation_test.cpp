// Issuer-free Gold tickets (task 81, step 3): genesis rule table and self-reservation.
// Public scalar fixtures and native BIP322 only; no wallet, chain or network.
#include <pgn/native_compact_gold_claim.h>
#include <pgn/native_compact_gold_early_scope.h>
#include <pgn/native_compact_gold_kzg_carrier_preview.h>
#include <pgn/native_compact_gold_early_projection.h>
#include <pgn/native_audit_settlement.h>
#include <pgn/gold_chain_rules.h>
#include <pgn/gold_ticket_target.h>
#include <pgn/native_gold_self_reservation.h>
#include <pgn/native_gold_open_audit.h>
#include <pgn/native_early_gold_accepted_history.h>
#include <common/signmessage.h>
#include <key.h>
#include <script/sign.h>
#include <script/signingprovider.h>
#include <script/solver.h>
#include <streams.h>
#include <util/strencodings.h>
#include <util/translation.h>
#include <array>
#include <cstring>
#include <limits>
#include <map>
#include <iostream>
#include <set>
#include <vector>
#include <stdexcept>

extern const TranslateFn G_TRANSLATION_FUN=[](const char* text){return std::string(text);};
using namespace pgn::core;
using namespace pgn::core::compact_gold_audit;

static void Need(bool ok, const char* message)
{
    if (!ok) throw std::runtime_error(message);
}

static std::vector<unsigned char> Sign(const std::string& challenge, const CKey& key)
{
    auto status = MessageVerificationResult::ERR_INVALID;
    const auto pair = BIP322Txs::Create(WitnessV0KeyHash(key.GetPubKey()), challenge, status);
    Need(pair.has_value(), "Native signing preparation");
    CMutableTransaction tx{pair->m_to_sign};
    FillableSigningProvider provider;
    provider.AddKey(key);
    SignatureData data;
    Need(ProduceSignature(provider, MutableTransactionSignatureCreator(tx, 0, pair->m_to_spend.vout[0].nValue,
        SignOptions{SIGHASH_ALL}), pair->m_to_spend.vout[0].scriptPubKey, data), "Native fixture signing");
    UpdateInput(tx.vin[0], data);
    DataStream wire;
    wire << tx.vin[0].scriptWitness.stack;
    std::vector<unsigned char> result(wire.size());
    std::memcpy(result.data(), wire.data(), wire.size());
    return result;
}

static CKey Key(unsigned char last)
{
    std::array<unsigned char, 32> bytes{};
    bytes.back() = last;
    CKey key;
    key.Set(bytes.begin(), bytes.end(), true);
    return key;
}

static const ScriptWorkBudget Budget{128, 4096};

struct Fixture {
    uint256 chain{*uint256::FromHex("a1a1a1a1a1a1a1a1a1a1a1a1a1a1a1a1a1a1a1a1a1a1a1a1a1a1a1a1a1a1a1a1")};
    uint256 request{*uint256::FromHex("b2b2b2b2b2b2b2b2b2b2b2b2b2b2b2b2b2b2b2b2b2b2b2b2b2b2b2b2b2b2b2b2")};
    uint64_t range{7};
    uint64_t deadline{1796447577};
    std::array<unsigned char, 16> generation{1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16};
};

static GoldClaimLease SelfLease(const Fixture& f, const CKey& signer, const CScript& owner, const CScript& issuer,
    const uint256& identity, uint64_t ordinal)
{
    GoldClaimLease lease;
    lease.deadline = f.deadline;
    lease.issuer = issuer;
    lease.generation = f.generation;
    lease.epoch = GoldLeaseEpochReference{identity, ordinal};
    const GoldTicketAssignment assignment{f.request, f.range, f.deadline, owner, issuer, f.generation};
    const auto challenge = ScriptWorkChallenge(GoldTicketAssignmentContext(f.chain, identity, assignment), issuer, Budget);
    Need(challenge.has_value(), "Self reservation challenge");
    lease.signature = Sign(*challenge, signer);
    return lease;
}

static void RuleTable()
{
    std::set<uint256> seen;
    for (const auto& entry : GoldChainRuleTable) {
        const auto genesis = uint256::FromHex(entry.genesis);
        Need(genesis.has_value() && !genesis->IsNull(), "Rule table genesis is a canonical hash");
        Need(seen.insert(*genesis).second, "Rule table lists each genesis once");
    }
    // Every chain that already ran keeps the issuer rules, byte for byte.
    for (const auto* old : {
             "0ccd1f2349ed75f9cf4d0279871a204e107683e5baa1dd6641c4e6f08a25a17d",
             "7c588b74c90e113ed32fcbe2f0ad9407e3b1d90ebe67b421cce2b35c2948e21f",
             "2f1be60321fada24bfbdfb47a53569c427cf96b18deac635165114ec74233b60",
             "710b38654faa9f45a759ef589e818839dcc775ceebe16f7830a306ed6f8fd314",
             "6946ce3f375015d9d46be327f5039a1fd80f40a7bf0cc8c167d309232a2f66da",
             "2a3185e952adac47d6b3859f89ebf5972bfa12ff62a5944f1d61659e2ae1d62b",
             "42cb3b161536136ae224564dbbf02f760c8f79866f7bf4da5e28c7db338b0dbc",
             "7fb1c946a860bba3202a2ff1624bc13eb957d6221a73b168dd216cd2ccdb870b"}) {
        const auto rules = GoldChainRulesFor(*uint256::FromHex(old));
        Need(rules == GenesisIssuerGoldRules && !rules.SelfReservation(), "An old genesis keeps the issuer rules");
    }
    // The Beta 71 testnet is the one issuer-free genesis, with exactly the rules of the 81 branch.
    Need(GoldChainRulesFor(*uint256::FromHex("1042aed3beff69a19b9aad347c404fb6a3ce7517b69df7f3a7ea67c1369254c5")) == SelfReservationGoldRules,
         "The Beta 71 testnet has self reservation and drawn audits");
    // The 10 December testnet: the same issuer-free rules, the window follows the highest Gold and
    // the audit pay needs no signature. The Beta 71 testnet keeps its own rules, byte for byte.
    const auto frontier = GoldChainRulesFor(*uint256::FromHex("27fef3c54116e76f87e0060df9af1cab3126dfba47673e173e89176feabfa5d2"));
    Need(frontier == FrontierGoldRules && frontier.SelfReservation() && frontier.self_reach == 65536 &&
         frontier.ledger_audit_pay, "The 10 December testnet has the frontier rules");
    Need(frontier.tickets == SelfReservationGoldRules.tickets && frontier.self_window == SelfReservationGoldRules.self_window &&
         frontier.audits == SelfReservationGoldRules.audits && frontier.draw == SelfReservationGoldRules.draw,
         "The frontier rules change nothing else");
    Need(!SelfReservationGoldRules.self_reach && !SelfReservationGoldRules.ledger_audit_pay &&
         !GenesisIssuerGoldRules.self_reach && !GenesisIssuerGoldRules.ledger_audit_pay,
         "Every chain that already ran keeps its window and its audit pay");
    Need(GoldChainRuleTable.size() == 14, "Eight issuer geneses, the Beta 71 testnet, the two 10 December testnets, 61589578, 1b003fb5 and 551f12d3");
    // Beta 85: the chain where every ticket report is audited; 27fef3c5 keeps the frontier rules, byte for byte.
    Need(GoldChainRulesFor(*uint256::FromHex("093328ec9407c5dcc8ded42988d83b83e9bb20310c7bb9ede44045299e1ef0d5")) == ReportAuditGoldRules &&
         ReportAuditsActive(GoldChainRulesFor(*uint256::FromHex("093328ec9407c5dcc8ded42988d83b83e9bb20310c7bb9ede44045299e1ef0d5")), 1) &&
         !ReportAuditsActive(GoldChainRulesFor(*uint256::FromHex("27fef3c54116e76f87e0060df9af1cab3126dfba47673e173e89176feabfa5d2")), 1000000),
         "The Beta 85 testnet audits every ticket report from its first claim; 27fef3c5 does not");
    // 11 December reset: the Beta 85 rules, plus the audits paid once a week and the Gold target set every hour.
    // 093328ec keeps its own rules, byte for byte.
    const auto weekly = GoldChainRulesFor(*uint256::FromHex("61589578f155ffb8dd337592e76a11519a726e7154845296afd6a4e18180b37c"));
    Need(weekly == WeeklyAuditGoldRules && weekly.audit_pay_seconds == 604800 && weekly.hourly_target_from == 1797012000 &&
         !HourlyGoldTargetActive(weekly, 1797011999) && HourlyGoldTargetActive(weekly, 1797012000) &&
         ReportAuditsActive(weekly, 1) && weekly.ledger_audit_pay && weekly.SelfReservation(),
         "The 11 December testnet pays the audits weekly; its hourly target starts on 11 Dec 18:00 UTC");
    auto same = weekly; same.audit_pay_seconds = 0; same.hourly_target_from = 0;
    Need(same == ReportAuditGoldRules, "The 11 December rules change nothing else");
    Need(!weekly.ticket_unique_from && !weekly.autonomous_audits_from, "61589578 keeps its rules, byte for byte");
    auto autonomous = GoldChainRulesFor(*uint256::FromHex("1b003fb550073a25d2f0ad9d7d4c372097be09f91073b7486c51d917d7b2c4f3"));
    Need(UniqueTicketsActive(autonomous, 1) && autonomous.autonomous_audits_from == 1, "The two rules of the 16 December reset start with block 1");
    const auto k = ClaimAnchorFrom1b003fb5;
    Need(k > 1 && autonomous.claim_anchor_from == k, "16 Dec 2026: the audits of 1b003fb5 open on the report's own block from a later height");
    Need(AuditAnchorHeight(autonomous, k - 1) == k && AuditAnchorHeight(autonomous, k) == k &&
         AuditAnchorHeight(autonomous, k + 1) == k + 1 && AuditAnchorHeight(autonomous, 1) == 2,
         "Before the height the audit opens on the next block; from it, on the report's own block");
    Need(!ClaimAnchorActive(autonomous, k - 1) && ClaimAnchorActive(autonomous, k) &&
         !ClaimAnchorActive(WeeklyAuditGoldRules, 1 << 30), "Only 1b003fb5 opens audits on the report's block");
    const auto p = PriorAnchorFrom1b003fb5;
    Need(p > k && autonomous.prior_anchor_from == p && autonomous.prior_anchor_reach == PriorAnchorReach,
         "16 Dec 2026: the audits of 1b003fb5 are available before the report's block from a later height");
    // Below its height no time is read: six blocks, whatever the two times.
    const auto six = [&](int32_t claim, int32_t anchor) {
        return PriorAnchorAllowed(autonomous, claim, anchor, 0, 0) &&
               PriorAnchorAllowed(autonomous, claim, anchor, int64_t{1} << 40, 0);
    };
    Need(six(p, p - 1) && six(p + 6, p) && !PriorAnchorAllowed(autonomous, p - 1, p - 2, 0, 0) &&
         !PriorAnchorAllowed(autonomous, p + 7, p, 0, 0) && !PriorAnchorAllowed(autonomous, p, p, 0, 0) &&
         !PriorAnchorAllowed(WeeklyAuditGoldRules, 1 << 20, (1 << 20) - 1, 0, 0),
         "An earlier anchor: below the report's block, at most the reach, only on 1b003fb5 from its height");
    // 23 Dec 2026 (Alex: "on va parler en temps, on ne parle plus en bloc"): from its height, at most two hours between
    // the header times of the block before the ticket's and of the anchor, however many blocks.
    auto timed = autonomous;
    timed.timed_prior_anchor_from = p + 100;
    const int64_t t{1800000000};
    Need(PriorAnchorAllowed(timed, p + 99, p + 93, t + 99999, t) && !PriorAnchorAllowed(timed, p + 99, p + 92, t, t) &&
         PriorAnchorAllowed(timed, p + 100, p + 1, t + PriorAnchorSeconds, t) &&
         !PriorAnchorAllowed(timed, p + 100, p + 99, t + PriorAnchorSeconds + 1, t) &&
         PriorAnchorAllowed(timed, p + 5000, p + 100, t, t) && !PriorAnchorAllowed(timed, p + 100, p + 100, t, t) &&
         !PriorAnchorAllowed(timed, p + 100, 0, t, t) && PriorAnchorSeconds == 7200 &&
         !autonomous.timed_prior_anchor_from,
         "Two hours from the anchor to the block before the ticket's from the height, six blocks below it, on no other chain");
    // 23 Dec 2026 (Robert): the Gold target of a ticket is the one of its start. The start is the signed deadline
    // less one ticket length; the block of the start is the highest one at the parent or below not dated after it.
    {
        using namespace compact_gold_audit;
        const std::string_view colour{"551f12d3bf09cd5a48522b80be1846b2df42713422ef93602ceaf86aaa7437bd"};
        std::array<CBlockIndex, 40> blocks; // Ten minutes apart.
        for (size_t i = 0; i < blocks.size(); ++i) {
            blocks[i].nHeight = int(i);
            blocks[i].nTime = t + 600 * int64_t(i);
            blocks[i].pprev = i ? &blocks[i - 1] : nullptr;
        }
        const int64_t length{ReservedSecondsUntil(colour, t)};
        const auto start = [&](int parent, int64_t began) {
            return GoldTicketStart(blocks[parent], colour, uint64_t(began + length)).nHeight;
        };
        const int64_t at30{t + 600 * 30};
        Need(length == 3600 && ReservedSecondsUntil("other", t) == 3600 && !TwoHoursFrom551f12d3,
             "A reservation signed before the two hours lasts one hour");
        Need(start(30, at30 + 5) == 30 && start(30, at30) == 30 && start(30, at30 - 1) == 29 &&
             start(33, at30 + 5) == 30 && start(35, at30 + 599) == 30 && start(35, at30 + 600) == 31,
             "A ticket keeps the block it started on, whatever comes before its report enters the chain");
        // An earlier deadline chooses an older block, one ticket length at most: past that the ticket was over when
        // its report entered the chain and it is judged on the parent, as before the rule.
        Need(start(30, at30 - length) == 24 && start(30, at30 - length - 1) == 30 && start(30, at30 - 2 * length) == 30,
             "A signed deadline goes back one ticket length at most");
        Need(start(30, at30 + 86400) == 30 && GoldTicketStart(blocks[30], colour, ~uint64_t{0}).nHeight == 30,
             "A later deadline never starts above the parent");
        blocks[29].nTime = blocks[28].nTime - 15; // Header times may go back by fifteen seconds.
        Need(start(30, blocks[28].nTime - 5) == 29 && start(30, blocks[28].nTime - 20) == 27,
             "The highest block not dated after the start, even when a time goes back");
        // The rows a node gives its miners answer as the chain does, for any start and any header times: Core lets a
        // time go back to fifteen seconds before the parent's.
        uint64_t seed{20261223};
        const auto draw = [&](uint64_t below) {
            seed = seed * 6364136223846793005ULL + 1442695040888963407ULL;
            return (seed >> 33) % below;
        };
        for (int trial = 0; trial < 300; ++trial) {
            std::array<CBlockIndex, 60> chain;
            std::array<int, 60> asked;
            for (size_t i = 0; i < chain.size(); ++i) {
                chain[i].nHeight = int(i);
                chain[i].pprev = i ? &chain[i - 1] : nullptr;
                chain[i].nTime = i ? chain[i - 1].nTime - 15 + int64_t(draw(trial % 3 ? 900 : 40)) : t;
                asked[i] = i && draw(4) ? asked[i - 1] : int(275 + draw(12));
            }
            const auto& tip = chain.back();
            const auto rows = GoldTicketTargetRows(tip, 2 * 7200, 512, [&](const CBlockIndex& block) {
                return std::optional{asked[block.nHeight]};
            });
            bool same{!rows.empty() && rows.back().first == tip.GetBlockTime()};
            for (size_t i = 1; i < rows.size(); ++i) same = same && rows[i - 1].first < rows[i].first;
            for (int probe = 0; same && probe < 200; ++probe) {
                const int64_t deadline{rows.front().first + length + int64_t(draw(uint64_t(tip.GetBlockTime() - rows.front().first) + 900))};
                // ticket_target in the engine.
                int told{rows.back().second};
                if (deadline >= rows.back().first) {
                    for (const auto& [time, target] : rows) {
                        if (time > deadline - length) break;
                        told = target;
                    }
                }
                same = told == asked[GoldTicketStart(tip, colour, uint64_t(deadline)).nHeight];
            }
            Need(same, "The rows given to the miners name the target of the block a ticket started on");
        }
        const GoldTicketTarget target{24, 31};
        const auto fact = EncodeGoldTicketTarget(target);
        auto other = fact;
        other.data()[20] = 1;
        Need(!fact.IsNull() && DecodeGoldTicketTarget(fact) == target && !DecodeGoldTicketTarget(other) &&
             !DecodeGoldTicketTarget(uint256{}) && !DecodeGoldTicketTarget(EncodeGoldTicketTarget({31, 31})) &&
             GoldTicketTargetKey(uint256::ONE, uint256::ZERO) != GoldTicketTargetKey(uint256::ZERO, uint256::ONE),
             "The target of a ticket is kept as one exact fact: its start below the block that placed it");
        auto fixed = ColourGoldRules;
        Need(!fixed.ticket_target_from && !TicketTargetFrom551f12d3 && !TicketTargetActive(fixed, 1 << 30),
             "Not delivered yet: no ticket fixes a target");
        fixed.ticket_target_from = 2000;
        Need(!TicketTargetActive(fixed, 1999) && TicketTargetActive(fixed, 2000) &&
             !TicketTargetActive(WeeklyAuditGoldRules, 1 << 30),
             "A report that enters the chain from the height fixes the target of its ticket, on no other chain");
    }
    autonomous.claim_anchor_from = autonomous.prior_anchor_from = 0;
    autonomous.prior_anchor_reach = 0;
    autonomous.ticket_unique_from = autonomous.autonomous_audits_from = 0;
    Need(autonomous == WeeklyAuditGoldRules, "The 16 December reset changes nothing else");
    const auto beta85 = GoldChainRulesFor(*uint256::FromHex("093328ec9407c5dcc8ded42988d83b83e9bb20310c7bb9ede44045299e1ef0d5"));
    Need(!beta85.audit_pay_seconds && !beta85.hourly_target_from, "093328ec keeps its pay every 10 Golds and its target");
    Need(GoldChainRulesFor(Fixture{}.chain) == GenesisIssuerGoldRules, "An unknown genesis keeps the issuer rules");
    Need(GoldChainRulesFor(uint256{}) == GenesisIssuerGoldRules, "A null chain keeps the issuer rules");
    Need(SelfReservationGoldRules.SelfReservation() && SelfReservationGoldRules.self_window == 400,
         "Self reservation window");
    Need(!GoldChainRules{GoldTicketRule::SelfReservation, 0, GoldAuditRule::GenesisIssuers}.SelfReservation(),
         "A zero window never activates self reservation");
}

static void SelfReservation()
{
    const Fixture f;
    const auto owner_key = Key(1), other_key = Key(2);
    const auto owner = GetScriptForDestination(WitnessV0KeyHash(owner_key.GetPubKey()));
    const auto other = GetScriptForDestination(WitnessV0KeyHash(other_key.GetPubKey()));
    Need(HexStr(owner) == "0014751e76e8199196d454941c45d1b3a323f1433bd6", "Scalar one owner script");
    const auto identity = GoldSelfReservationIdentity(f.chain);
    // The engine (self_reservations.py) signs exactly this message; both sides pin it.
    Need(identity.GetHex() == "e1bbdac529fa716a9b36833d3a9615d164f65d2abda0c75f40ce55e8e387a406",
         "Self reservation identity matches the engine");
    const GoldTicketAssignment pinned{f.request, f.range, f.deadline, owner, owner, f.generation};
    Need(ScriptWorkChallenge(GoldTicketAssignmentContext(f.chain, identity, pinned), owner, Budget) ==
         std::optional<std::string>{"PGN/UNAPPROVED/SCRIPT-WORK/1:0aa23b20c4ab5826355308e8b34234131fb071a5bef28bfeff23b99d1ca9911d"},
         "Self reservation challenge matches the engine");

    const auto rules = SelfReservationGoldRules;
    const auto good = SelfLease(f, owner_key, owner, owner, identity, f.range);
    Need(VerifyGoldSelfReservation(f.chain, rules, f.request, f.range, owner, good, Budget), "Owner-signed reservation");

    // The old rule is untouched: on an issuer chain the same piece is refused.
    Need(!VerifyGoldSelfReservation(f.chain, GenesisIssuerGoldRules, f.request, f.range, owner, good, Budget),
         "Issuer rules refuse a self reservation");
    const GoldTicketAssignment self_assignment{f.request, f.range, f.deadline, owner, owner, f.generation};
    const std::array<CScript, 1> issuers{other};
    Need(!VerifyGoldTicketAssignment(f.chain, identity, std::numeric_limits<uint64_t>::max(), issuers,
         self_assignment, good.signature, Budget), "A non-issuer owner still cannot sign on an issuer chain");
    const auto issued = SelfLease(f, other_key, owner, other, identity, f.range);
    const GoldTicketAssignment issuer_assignment{f.request, f.range, f.deadline, owner, other, f.generation};
    Need(VerifyGoldTicketAssignment(f.chain, identity, std::numeric_limits<uint64_t>::max(), issuers,
         issuer_assignment, issued.signature, Budget), "An issuer signature still verifies on an issuer chain");

    // Self reservations: only the owner signs, bound to this genesis and range.
    Need(!VerifyGoldSelfReservation(f.chain, rules, f.request, f.range, owner, issued, Budget),
         "Another signer cannot reserve for the owner");
    auto forged = issued;
    forged.issuer = owner;
    Need(!VerifyGoldSelfReservation(f.chain, rules, f.request, f.range, owner, forged, Budget),
         "Another key's signature under the owner's name");
    Need(!VerifyGoldSelfReservation(f.chain, rules, f.request, f.range, other, good, Budget),
         "A reservation cannot be claimed by another owner");
    auto other_chain = f.chain;
    other_chain.begin()[0] ^= 1;
    Need(!VerifyGoldSelfReservation(other_chain, rules, f.request, f.range, owner, good, Budget),
         "A reservation cannot be replayed on another genesis");
    auto wrong_identity = good;
    wrong_identity.epoch->identity = GoldSelfReservationIdentity(other_chain);
    Need(!VerifyGoldSelfReservation(f.chain, rules, f.request, f.range, owner, wrong_identity, Budget),
         "Self reservation identity is bound to the genesis");
    auto wrong_ordinal = good;
    wrong_ordinal.epoch->ordinal = f.range + 1;
    Need(!VerifyGoldSelfReservation(f.chain, rules, f.request, f.range, owner, wrong_ordinal, Budget),
         "The ordinal is the range itself");
    Need(!VerifyGoldSelfReservation(f.chain, rules, f.request, f.range + 1, owner, good, Budget),
         "The signed range cannot be moved");
    auto moved_deadline = good;
    moved_deadline.deadline += 3600;
    Need(!VerifyGoldSelfReservation(f.chain, rules, f.request, f.range, owner, moved_deadline, Budget),
         "The signed hour cannot be moved");
    auto other_request = f.request;
    other_request.begin()[5] ^= 1;
    Need(!VerifyGoldSelfReservation(f.chain, rules, other_request, f.range, owner, good, Budget),
         "The signed request cannot change");
    auto no_epoch = good;
    no_epoch.epoch.reset();
    Need(!VerifyGoldSelfReservation(f.chain, rules, f.request, f.range, owner, no_epoch, Budget),
         "A self reservation names its identity");
    Fixture zero_generation;
    zero_generation.generation = {};
    const auto unsalted = SelfLease(zero_generation, owner_key, owner, owner, identity, f.range);
    Need(!VerifyGoldSelfReservation(f.chain, rules, f.request, f.range, owner, unsalted, Budget),
         "A reservation needs a nonzero generation");
}

static void FourCards()
{
    // Robert and Alex, 23 Dec 2026: four GPUs for one identity, all its computers together.
    const auto live = GoldChainRulesFor(*uint256::FromHex("551f12d3bf09cd5a48522b80be1846b2df42713422ef93602ceaf86aaa7437bd"));
    Need(live.four_cards_from == FourCardsFrom551f12d3, "551f12d3 reads the delivered time");
    Need(!AutonomousAuditGoldRules.four_cards_from && !ClaimAnchorGoldRules.four_cards_from &&
         !SelfReservationGoldRules.four_cards_from, "No other chain has the rule");
    const int64_t from{1800000000};
    auto four = SelfReservationGoldRules;
    four.four_cards_from = from;
    const auto key = Key(1);
    const auto owner = GetScriptForDestination(WitnessV0KeyHash(key.GetPubKey()));
    const auto admits = [&](const GoldChainRules& rules, int64_t issued, unsigned char number) {
        Fixture f;
        f.deadline = issued + 3600;
        f.generation[0] = number;
        f.generation[1] = 1; // never null
        const auto lease = SelfLease(f, key, owner, owner, GoldSelfReservationIdentity(f.chain), f.range);
        return VerifyGoldSelfReservation(f.chain, rules, f.request, f.range, owner, lease, Budget);
    };
    for (int byte{0}; byte < 256; ++byte) {
        const auto number = static_cast<unsigned char>(byte);
        const bool place = number % 32 < 4; // the two high bits are random
        Need(FourCardsAllow(four, from + 3600, number) == place, "One of four places, for the ticket and the next one");
        Need(FourCardsAllow(four, from + 3599, number), "A ticket issued before keeps its number until its end");
        Need(FourCardsAllow(SelfReservationGoldRules, from + 3600, number), "Without the rule every number stands");
    }
    for (const unsigned char number : {0, 3, 32, 35, 64, 195}) Need(admits(four, from, number), "The first four GPUs");
    for (const unsigned char number : {4, 31, 36, 63, 68}) {
        Need(!admits(four, from, number), "The fifth GPU is refused");
        Need(admits(four, from - 1, number), "Its ticket issued before the rule is not");
        Need(admits(SelfReservationGoldRules, from, number), "Nor any ticket while the rule is off");
    }
    // The end alone is signed: once tickets last two hours, the issue time is two hours before it.
    const int64_t two = from - 100000;
    Need(ReservationIssued(uint64_t(from) + 7200, two) == uint64_t(from) &&
         ReservationIssued(uint64_t(two) + 3599, two) == uint64_t(two) - 1 &&
         ReservationIssued(uint64_t(two) + 7200, two) == uint64_t(two) && ReservationIssued(10, 0) == 0,
         "Same issue time as the engine");
    Need(FourCardsAllow(four, uint64_t(from) + 7199, 4, two) && !FourCardsAllow(four, uint64_t(from) + 7200, 4, two) &&
         !FourCardsAllow(four, std::numeric_limits<uint64_t>::max(), 4, two), "Two hours before the end");
}

static void Window()
{
    const std::set<uint64_t> closed{10, 12, 20};
    const auto is_closed = [&](uint64_t range) { return closed.contains(range); };
    // Free ranges from 10: 11, 13, 14, 15, ...
    Need(GoldRangeInSelfWindow(10, 11, 3, is_closed), "Lowest free range");
    Need(GoldRangeInSelfWindow(10, 13, 3, is_closed), "Second free range");
    Need(GoldRangeInSelfWindow(10, 14, 3, is_closed), "Third free range");
    Need(!GoldRangeInSelfWindow(10, 15, 3, is_closed), "Fourth free range is outside a window of three");
    Need(!GoldRangeInSelfWindow(10, 12, 3, is_closed), "A closed range is never in the window");
    Need(!GoldRangeInSelfWindow(10, 9, 3, is_closed), "Below the first range");
    Need(!GoldRangeInSelfWindow(10, 11, 0, is_closed), "Empty window");
    Need(!GoldRangeInSelfWindow(10, std::numeric_limits<uint64_t>::max(), 3, is_closed),
         "A far range stops after the window, without scanning the whole domain");
    // Closing lower ranges only moves the window up: a range never leaves it by waiting.
    const std::set<uint64_t> later{10, 11, 12, 13, 20};
    Need(GoldRangeInSelfWindow(10, 15, 3, [&](uint64_t range) { return later.contains(range); }),
         "The window follows the closed ranges");
    Need(GoldRangeInSelfWindow(0, 399, GoldSelfReservationWindow, [](uint64_t) { return false; }) &&
         !GoldRangeInSelfWindow(0, 400, GoldSelfReservationWindow, [](uint64_t) { return false; }),
         "Chain window is the 400 lowest free ranges");
}

// A miner alone on a chain where one range in four holds a Gold. It searches the lowest range it has
// not searched among those `listed` gives, as the engine does. Returns the Golds found before no
// listed range is left to search (the chain has stopped), or `goal`.
template <typename Listed>
static uint64_t MineAlone(uint64_t goal, Listed listed)
{
    std::set<uint64_t> closed, searched;
    while (closed.size() < goal) {
        std::optional<uint64_t> next;
        for (const auto range : listed(closed)) {
            if (!searched.contains(range)) {
                next = range;
                break;
            }
        }
        if (!next) break;
        searched.insert(*next);
        if (*next % 4 == 3) closed.insert(*next);
    }
    return closed.size();
}

static void FrontierRule()
{
    const uint32_t reach = 8;
    const GoldSelfFrontier none{};
    // Before the first Gold: the first `reach` ranges.
    Need(GoldRangeInReach(10, 10, reach, none, false) && GoldRangeInReach(10, 17, reach, none, false),
         "Before the first Gold the first ranges are open");
    Need(!GoldRangeInReach(10, 18, reach, none, false), "Before the first Gold the reach starts at the first range");
    Need(!GoldRangeInReach(10, 9, reach, none, false), "Below the first range");
    Need(!GoldRangeInReach(10, 12, reach, none, true), "A closed range is never admitted");
    Need(!GoldRangeInReach(10, 12, 0, none, false), "No reach, no frontier rule");
    // After a Gold on range 30: any free range up to 38, however old.
    const GoldSelfFrontier top30{5, 30};
    Need(GoldRangeInReach(10, 38, reach, top30, false) && !GoldRangeInReach(10, 39, reach, top30, false),
         "The reach is counted from the highest Gold");
    Need(GoldRangeInReach(10, 10, reach, top30, false) && GoldRangeInReach(10, 29, reach, top30, false),
         "A free range below the highest Gold stays admitted");
    Need(!GoldRangeInReach(10, 30, reach, top30, true), "The highest Gold's own range is closed");
    // A higher Gold never takes a range away: the ticket another miner is computing stays valid.
    const GoldSelfFrontier top31{6, 31}, top38{6, 38};
    for (uint64_t range = 10; range <= 38; ++range) {
        if (!GoldRangeInReach(10, range, reach, top30, false)) continue;
        Need(GoldRangeInReach(10, range, reach, top31, false) && GoldRangeInReach(10, range, reach, top38, false),
             "A Gold never invalidates another ticket");
    }
    const auto last = std::numeric_limits<uint64_t>::max();
    Need(GoldRangeInReach(0, last, reach, GoldSelfFrontier{1, last - 3}, false) &&
         !GoldRangeInReach(0, last, reach, GoldSelfFrontier{1, last - 9}, false), "No overflow at the end of the numbers");

    // Every claim the lowest-free window admits is admitted with the same width as reach: no ticket
    // valid under the Beta 71 rule is lost. Checked on closed sets a chain can reach (each Gold inside
    // the lowest-free window of its time).
    std::set<uint64_t> closed;
    GoldSelfFrontier state;
    const auto is_closed = [&](uint64_t range) { return closed.contains(range); };
    uint64_t seed = 12345;
    for (int gold = 0; gold < 300; ++gold) {
        std::vector<uint64_t> window;
        for (uint64_t range = 10; window.size() < 5; ++range) {
            if (!closed.contains(range)) window.push_back(range);
        }
        for (uint64_t range = 10; range <= window.back() + 2; ++range) {
            Need(!GoldRangeInSelfWindow(10, range, 5, is_closed) || GoldRangeInReach(10, range, 5, state, is_closed(range)),
                 "The frontier rule admits every range of the lowest-free window");
        }
        seed = seed * 6364136223846793005ULL + 1442695040888963407ULL;
        const auto claimed = window[(seed >> 33) % window.size()];
        closed.insert(claimed);
        ++state.closed;
        if (!state.top || *state.top < claimed) state.top = claimed;
    }

    // The list a node draws from: `width` free ranges from half a window below the top.
    Need(GoldSelfDrawStart(10, 400, none) == 10, "The draw starts at the first range before a Gold");
    Need(GoldSelfDrawStart(10, 400, GoldSelfFrontier{1, 209}) == 10 && GoldSelfDrawStart(10, 400, GoldSelfFrontier{1, 210}) == 11,
         "The draw starts half a window below the highest Gold");
    Need(GoldSelfDrawStart(0, 400, GoldSelfFrontier{1, last}) == last - 199, "No overflow at the end of the numbers");

    // The stop of 9 December 2026, and its end. With the lowest-free window a ticket without Gold keeps
    // its range free for ever: the window fills with searched ranges and no ticket is left.
    const uint32_t width = 400;
    const auto lowest_free = [&](const std::set<uint64_t>& done) {
        std::vector<uint64_t> list;
        for (uint64_t range = 0; list.size() < width; ++range) {
            if (!done.contains(range)) list.push_back(range);
        }
        return list;
    };
    const auto stopped = MineAlone(5000, lowest_free);
    Need(stopped > 0 && stopped < 5000, "The lowest-free window stops the chain");
    // With the frontier rule the list always holds the ranges above the highest Gold: the chain goes on,
    // and every range the miner takes from the list is a claim the chain admits.
    const auto from_frontier = [&](const std::set<uint64_t>& done) {
        GoldSelfFrontier now{done.size(), done.empty() ? std::nullopt : std::optional{*done.rbegin()}};
        std::vector<uint64_t> list;
        for (auto range = GoldSelfDrawStart(0, width, now); list.size() < width; ++range) {
            if (done.contains(range)) continue;
            Need(GoldRangeInReach(0, range, GoldSelfReservationReach, now, false), "A listed range is a valid claim");
            list.push_back(range);
        }
        return list;
    };
    Need(MineAlone(5000, from_frontier) == 5000, "The frontier rule never stops the chain");

    // The fact a Gold block records.
    for (const auto& value : {GoldSelfFrontier{}, GoldSelfFrontier{1, 0}, GoldSelfFrontier{7, 123456789},
                              GoldSelfFrontier{last, last - 1}}) {
        Need(DecodeGoldSelfFrontier(EncodeGoldSelfFrontier(value)) == std::optional{value}, "Frontier fact round trip");
        Need(!EncodeGoldSelfFrontier(value).IsNull(), "A frontier fact is never null");
        Need(!DecodeGoldSelfClosedCount(EncodeGoldSelfFrontier(value)), "A frontier fact is not a Beta 71 count");
    }
    Need(!DecodeGoldSelfFrontier(EncodeGoldSelfClosedCount(7)), "A Beta 71 count is not a frontier fact");
    auto padded = EncodeGoldSelfFrontier(GoldSelfFrontier{7, 9});
    padded.begin()[31] = 1;
    Need(!DecodeGoldSelfFrontier(padded), "A frontier fact has one encoding");
    std::array<unsigned char, 32> raw{};
    raw[0] = 2;
    raw[1] = 3; // three closed ranges and no top
    Need(!DecodeGoldSelfFrontier(uint256{raw}), "Closed ranges need a top");
    raw[1] = 0;
    raw[9] = 5; // a top and no closed range
    Need(!DecodeGoldSelfFrontier(uint256{raw}), "A top needs a closed range");
}

static CScript Author(unsigned char tag)
{
    return CScript{} << OP_0 << std::vector<unsigned char>(20, tag);
}

static uint256 Work(unsigned char tag, unsigned char index)
{
    uint256 work;
    work.begin()[0] = tag;
    work.begin()[1] = index;
    work.begin()[31] = 0x5a;
    return work;
}

static void OpenAudits()
{
    const Fixture f;
    // Old geneses keep their audit rule and their exact quoted seed.
    uint256 quoted;
    quoted.begin()[3] = 0x77;
    size_t old_geneses = 0;
    for (const auto& entry : GoldChainRuleTable) {
        if (!(entry.rules == GenesisIssuerGoldRules)) continue; // the Beta 71 testnet is issuer-free
        ++old_geneses;
        const auto chain = *uint256::FromHex(entry.genesis);
        Need(!OpenGoldAudits(GoldChainRulesFor(chain)), "An old genesis keeps enrolled challengers");
        Need(GoldAuditSampleSeed(GoldChainRulesFor(chain), quoted, chain, f.request, f.request, f.request) == quoted,
             "An old genesis keeps the challenger-quoted seed, byte for byte");
    }
    Need(old_geneses == 8, "The eight old geneses are checked");
    Need(!OpenGoldAudits(GenesisIssuerGoldRules) && OpenGoldAudits(SelfReservationGoldRules), "Open audit activation");
    Need(!OpenGoldAudits(GoldChainRules{GoldTicketRule::GenesisIssuers, 0, GoldAuditRule::DrawnRecentWork}),
         "Drawn audits need issuer-free tickets");

    // Open seed: the beacon decides, not the challenger's nonce.
    uint256 beacon, other_beacon, other_quoted;
    beacon.begin()[0] = 1;
    other_beacon.begin()[0] = 2;
    other_quoted.begin()[3] = 0x78;
    const auto open = GoldAuditSampleSeed(SelfReservationGoldRules, quoted, f.chain, beacon, f.request, f.request);
    Need(open == GoldAuditSampleSeed(SelfReservationGoldRules, other_quoted, f.chain, beacon, f.request, f.request),
         "The challenger's quote cannot move the open seed");
    Need(open != GoldAuditSampleSeed(SelfReservationGoldRules, quoted, f.chain, other_beacon, f.request, f.request),
         "The open seed follows the beacon");
    Need(open == GoldOpenAuditSeed(f.chain, beacon, f.request, f.request) && open != quoted, "Open seed formula");
    // The engine (gold_chain_rules.open_audit_seed) computes the same seed.
    Need(open.GetHex() == "185ffe4ec245b56bcec792cac80bb6b710262233d00994fc6b1bcf2bedb9803e",
         "Open seed matches the engine");

    // Draw among ten recent Gold owners; the miner (author 0) is never drawn.
    const auto owner = Author(0);
    std::vector<GoldWorkEntry> entries;
    for (unsigned char author = 0; author < 10; ++author) entries.push_back({Author(author), Work(author, 0)});
    entries.push_back({owner, Work(0, 1)});
    const auto draw = DrawGoldAuditors(entries, beacon, owner);
    Need(!draw.bootstrap && draw.ranked.size() == 9, "Nine drawable entries, past bootstrap");
    Need(std::ranges::find(draw.ranked, owner) == draw.ranked.end(), "The miner is never in the draw");
    auto shuffled = entries;
    std::ranges::reverse(shuffled);
    Need(DrawGoldAuditors(shuffled, beacon, owner).ranked == draw.ranked, "The draw does not depend on input order");
    Need(DrawGoldAuditors(entries, other_beacon, owner).ranked != draw.ranked, "The draw follows the beacon");
    Need(GoldAuditDrawWindow(0) == 2 && GoldAuditDrawWindow(1) == 4 && GoldAuditDrawWindow(7) == 16 &&
         GoldAuditDrawWindow(1000000) == 16, "Window: 2, then 2 more per block, at most 16");
    Need(GoldAuditorDrawn(draw, draw.ranked[0], owner, 0) && GoldAuditorDrawn(draw, draw.ranked[1], owner, 0) &&
         !GoldAuditorDrawn(draw, draw.ranked[2], owner, 0), "First block: the two best ranks only");
    Need(GoldAuditorDrawn(draw, draw.ranked[3], owner, 1) && !GoldAuditorDrawn(draw, draw.ranked[4], owner, 1),
         "Second block: four ranks");
    Need(GoldAuditorDrawn(draw, draw.ranked[8], owner, 7), "The whole list after the widening");
    Need(!GoldAuditorDrawn(draw, owner, owner, 100) && !GoldAuditorDrawn(draw, Author(42), owner, 100),
         "Neither the miner nor an identity without recent Gold");
    const std::array<CScript, 2> pair{draw.ranked[0], draw.ranked[1]};
    const std::array<CScript, 2> twice{draw.ranked[0], draw.ranked[0]};
    const std::array<CScript, 2> with_owner{draw.ranked[0], owner};
    const std::array<CScript, 2> late{draw.ranked[0], draw.ranked[2]};
    Need(GoldOpenAuditorsAllowed(draw, pair, Author(42), owner, 0), "Two distinct drawn authors; anyone opens");
    Need(!GoldOpenAuditorsAllowed(draw, twice, Author(42), owner, 5), "Two answers need two authors");
    Need(!GoldOpenAuditorsAllowed(draw, with_owner, Author(42), owner, 5), "The miner never answers");
    Need(!GoldOpenAuditorsAllowed(draw, pair, owner, owner, 0), "The miner never opens");
    Need(!GoldOpenAuditorsAllowed(draw, late, Author(42), owner, 0) &&
         GoldOpenAuditorsAllowed(draw, late, Author(42), owner, 1), "A later rank waits for its block");

    // Weight follows accepted Golds: five Golds, five entries.
    auto heavy = entries;
    for (unsigned char index = 1; index < 5; ++index) heavy.push_back({Author(7), Work(7, index)});
    const auto weighted = DrawGoldAuditors(heavy, beacon, owner);
    Need(std::ranges::count(weighted.ranked, Author(7)) == 5, "One entry per accepted Gold");

    // Bootstrap: fewer than eight distinct non-miners, any two distinct non-miners answer.
    std::vector<GoldWorkEntry> few;
    for (unsigned char author = 0; author < 8; ++author) few.push_back({Author(author), Work(author, 0)});
    const auto start = DrawGoldAuditors(few, beacon, owner);
    Need(start.bootstrap, "Seven non-miners: bootstrap");
    const std::array<CScript, 2> strangers{Author(40), Author(41)};
    Need(GoldOpenAuditorsAllowed(start, strangers, Author(42), owner, 0), "Bootstrap: open to distinct non-miners");
    const std::array<CScript, 2> strangers_owner{Author(40), owner};
    Need(!GoldOpenAuditorsAllowed(start, strangers_owner, Author(42), owner, 0), "Bootstrap: never the miner");
    few.push_back({Author(8), Work(8, 0)});
    Need(!DrawGoldAuditors(few, beacon, owner).bootstrap, "Eight non-miners end the bootstrap");
    Need(DrawGoldAuditors({}, beacon, owner).bootstrap, "Genesis starts in bootstrap");

    // Solo bootstrap (9 Dec 2026, Alex): from the solo height, a miner alone or two miners are audited.
    auto solo = DrawGoldAuditors({}, beacon, owner);
    SetSoloBootstrap(solo, GoldAuditSoloFromHeight - 1);
    Need(!solo.solo && !GoldOpenAuditorsAllowed(solo, strangers_owner, Author(42), owner, 0),
         "Below the solo height, the 8 Dec rule stays");
    SetSoloBootstrap(solo, GoldAuditSoloFromHeight);
    Need(solo.solo, "From the solo height, a bootstrap draw is solo");
    const std::array<CScript, 2> alone{owner, owner};
    Need(GoldOpenAuditorsAllowed(solo, alone, Author(42), owner, 0), "Solo: a miner alone answers its own Gold");
    Need(!GoldOpenAuditorsAllowed(solo, alone, owner, owner, 0), "Solo: the miner still never opens");
    const std::array<CScript, 2> duo{owner, Author(1)};
    Need(GoldOpenAuditorsAllowed(solo, duo, Author(42), owner, 0), "Solo: two miners answer each other's Golds");
    const std::array<CScript, 2> nobody{CScript{}, owner};
    Need(!GoldOpenAuditorsAllowed(solo, nobody, Author(42), owner, 0), "Solo: every answer still needs an author");
    auto full = DrawGoldAuditors(entries, beacon, owner);
    SetSoloBootstrap(full, GoldAuditSoloFromHeight + 50);
    Need(!full.solo && !GoldOpenAuditorsAllowed(full, with_owner, Author(42), owner, 5),
         "Past the bootstrap, the strict rule, even after the solo height");
    auto never = DrawGoldAuditors({}, beacon, owner, GoldAuditDrawRules{GoldAuditWorkBlocks, 2, 2, 16, 8, 0});
    SetSoloBootstrap(never, 1000000);
    Need(!never.solo, "A solo height of 0 means never");
    Need(GenesisIssuerGoldRules.draw.solo_from_height == 0, "Issuer chains never get the solo rule");

    // Free auditors (Alex, 20 Dec 2026: every miner audits every miner). Bench zero-doublon47: past the bootstrap,
    // only the two ranked authors could audit, the same two for every finished ticket of a tip.
    auto free_rules = OpenGoldAuditDraw;
    free_rules.free_from_height = 100;
    auto ranked = DrawGoldAuditors(entries, beacon, owner, free_rules);
    Need(!ranked.bootstrap, "The recent work holds enough authors: past the bootstrap");
    const std::array<CScript, 2> unranked{Author(40), Author(41)};
    SetSoloBootstrap(ranked, 99);
    Need(!ranked.bootstrap && !GoldOpenAuditorsAllowed(ranked, unranked, Author(42), owner, 0),
         "Below the free height, only the ranked window answers");
    Need(GoldOpenAuditorsAllowed(ranked, {ranked.ranked[0], ranked.ranked[1]}, Author(42), owner, 0),
         "Below the free height, the two ranked authors still answer");
    SetSoloBootstrap(ranked, 100);
    Need(ranked.bootstrap && ranked.solo, "From the free height, open to all, at any number of authors");
    Need(GoldOpenAuditorsAllowed(ranked, unranked, Author(42), owner, 0),
         "From the free height, any two authors answer, ranked or not");
    Need(GoldOpenAuditorsAllowed(ranked, {Author(1), Author(2)}, Author(42), owner, 7), "And later too");
    Need(GoldOpenAuditorsAllowed(ranked, strangers_owner, Author(42), owner, 0), "Free auditors: the miner too");
    const std::array<CScript, 2> one_twice{Author(40), Author(40)};
    Need(GoldOpenAuditorsAllowed(ranked, one_twice, Author(42), owner, 0), "Free auditors: two cards of one miner");
    Need(!GoldOpenAuditorsAllowed(ranked, unranked, owner, owner, 0), "Free auditors: the miner never opens");
    auto later = DrawGoldAuditors(entries, beacon, owner, free_rules);
    SetSoloBootstrap(later, 1000000);
    Need(later.bootstrap, "Every claim height past the free height");
    Need(OpenGoldAuditDraw.free_from_height == 0 && GenesisIssuerGoldRules.draw.free_from_height == 0 &&
         SelfReservationGoldRules.draw.free_from_height == 0,
         "Free auditors: 0 (never) on every chain but the one the delivery names");
    Need(ColourGoldRules.draw.free_from_height == FreeAuditorsFrom551f12d3, "551f12d3: the delivered height");
}

// The engine's lease bytes (SelfReservation.lease_wire, pinned in test_self_reservations.py)
// read back as the owner's own lease on the genesis self-reservation identity.
static void LeaseWire()
{
    const Fixture f;
    const auto bytes = ParseHex(
        "599d136b00000000160014751e76e8199196d454941c45d1b3a323f1433bd60102030405060708090a0b0c0d0e0f1047"
        "303030303030303030303030303030303030303030303030303030303030303030303030303030303030303030303030"
        "303030303030303030303030303030303030303030303006a487e3e855ce405fc7a0bd2a5df664d115963a3d83369b6a"
        "71fa29c5dabbe10700000000000000");
    DataStream stream{std::as_bytes(std::span{bytes})};
    const auto lease = ReadGoldClaimLease(stream, Budget);
    Need(stream.empty(), "The whole engine lease is read");
    Need(lease.deadline == f.deadline && HexStr(lease.issuer) == "0014751e76e8199196d454941c45d1b3a323f1433bd6" &&
         lease.generation == f.generation && lease.signature == std::vector<unsigned char>(71, 0x30),
         "Engine lease fields");
    Need(lease.epoch && lease.epoch->identity == GoldSelfReservationIdentity(f.chain) && lease.epoch->ordinal == f.range,
         "Engine lease names the self-reservation identity and the range");
}

// The draw parameters are named constants in the rule table, and a retuned
// table (for example a ceiling of 4, option A) changes the draw and nothing else.
static void DrawRules()
{
    Need(SelfReservationGoldRules.draw == OpenGoldAuditDraw && OpenGoldAuditDraw.start == 2 &&
         OpenGoldAuditDraw.step == 2 && OpenGoldAuditDraw.limit == 16 && OpenGoldAuditDraw.work_blocks == 288 &&
         OpenGoldAuditDraw.bootstrap_authors == 8 && OpenGoldAuditDraw.solo_from_height == GoldAuditSoloFromHeight,
         "Issuer-free draw: 2, +2 per block, at most 16, 288 blocks, 8 authors, solo from its height");
    Need(GenesisIssuerGoldRules.draw == GoldAuditDrawRules{}, "Issuer chains carry no draw");
    auto capped = OpenGoldAuditDraw;
    capped.limit = 4;
    Need(GoldAuditDrawWindow(0, capped) == 2 && GoldAuditDrawWindow(1, capped) == 4 &&
         GoldAuditDrawWindow(100, capped) == 4, "A ceiling of 4 stops the widening at 4");
    const auto owner = Author(0);
    std::vector<GoldWorkEntry> entries;
    for (unsigned char author = 1; author < 12; ++author) entries.push_back({Author(author), Work(author, 0)});
    const auto beacon = *uint256::FromHex("00000000000000000000000000000000000000000000000000000000000000c3");
    const auto wide = DrawGoldAuditors(entries, beacon, owner);
    const auto narrow = DrawGoldAuditors(entries, beacon, owner, capped);
    Need(wide.ranked == narrow.ranked, "The ceiling does not change the ranking");
    Need(GoldAuditorDrawn(wide, wide.ranked[6], owner, 3) && !GoldAuditorDrawn(narrow, narrow.ranked[6], owner, 3),
         "Rank seven is drawn under 16, never under 4");
    auto later = OpenGoldAuditDraw;
    later.bootstrap_authors = 12;
    Need(DrawGoldAuditors(entries, beacon, owner, later).bootstrap, "The bootstrap count comes from the table");
}

// A block's Gold owner is read once: the cache answers afterwards and keeps
// "no Gold" apart from "not read yet".
static void OwnerCache()
{
    GoldWorkOwnerCache cache;
    const auto block = Work(3, 0);
    Need(!cache.Find(block), "Unread block");
    cache.Store(block, Author(3));
    cache.Store(Work(4, 0), CScript{});
    Need(cache.Find(block) == std::optional{Author(3)} && cache.Find(Work(4, 0)) == std::optional{CScript{}},
         "An owner, and a block without Gold");
    cache.Store(block, Author(9));
    Need(cache.Find(block) == std::optional{Author(3)}, "A stored block never changes");
    for (unsigned index = 0; index < GoldWorkOwnerCache::Capacity + 10; ++index) {
        cache.Store((HashWriter{} << index).GetSHA256(), Author(1));
    }
    Need(cache.Size() == GoldWorkOwnerCache::Capacity && !cache.Find(block), "Bounded: the oldest blocks leave first");
}

// C7: the counted window gives exactly the walked window on every closed set a chain can build:
// each claim is a range the window admitted at that moment.
static void CountedWindow()
{
    for (const uint64_t first : {uint64_t{0}, uint64_t{7}, uint64_t{1} << 40}) {
        for (const uint32_t width : {1u, 3u, 8u, 40u}) {
            uint64_t state = 0x9e3779b97f4a7c15ULL ^ first ^ width;
            std::set<uint64_t> closed;
            const auto is_closed = [&](uint64_t range) { return closed.contains(range); };
            for (int claims = 0; claims < 120; ++claims) {
                for (uint64_t range = first; range < first + closed.size() + width + 5; ++range) {
                    Need(GoldRangeInSelfWindow(first, range, width, is_closed) ==
                         GoldRangeInCountedSelfWindow(first, range, width, closed.size(), is_closed(range)),
                         "Counted window differs from the walked window");
                }
                Need(!GoldRangeInCountedSelfWindow(first, first - 1, width, closed.size(), false) || first == 0,
                     "Below the first range");
                // The next claim: any range the window admits now (a pseudo-random one).
                std::vector<uint64_t> admitted;
                for (uint64_t range = first; admitted.size() < width; ++range) {
                    if (!is_closed(range)) admitted.push_back(range);
                }
                state = state * 6364136223846793005ULL + 1442695040888963407ULL;
                closed.insert(admitted[(state >> 33) % admitted.size()]);
            }
        }
    }
    Need(!GoldRangeInCountedSelfWindow(0, 5, 0, 0, false), "Empty window");
    Need(!GoldRangeInCountedSelfWindow(0, std::numeric_limits<uint64_t>::max(), 3,
                                       std::numeric_limits<uint64_t>::max(), false), "Count overflow admits nothing");
    for (const uint64_t count : {uint64_t{0}, uint64_t{1}, uint64_t{399}, std::numeric_limits<uint64_t>::max()}) {
        const auto encoded = EncodeGoldSelfClosedCount(count);
        Need(!encoded.IsNull() && DecodeGoldSelfClosedCount(encoded) == count, "Closed count round trip");
    }
    Need(!DecodeGoldSelfClosedCount(uint256{}), "A null value is no count");
    uint256 dirty = EncodeGoldSelfClosedCount(3);
    dirty.begin()[20] = 1;
    Need(!DecodeGoldSelfClosedCount(dirty), "Only the canonical encoding is a count");
    uint256 chain;
    chain.begin()[0] = 1;
    uint256 other = chain;
    other.begin()[1] = 2;
    Need(GoldSelfClosedCountKey(chain, chain) != GoldSelfClosedCountKey(chain, other) &&
         GoldSelfClosedCountKey(chain, other) != GoldSelfClosedCountKey(other, other), "One count per chain and block");
}

// Back to 1.48e20 on the same chain (Robert and Alex, 23 Dec 2026): places, inverse, closed ranges.
static void MovedSearch()
{
    const auto& rules = ColourGoldRules;
    Need(rules.ticket_move_from == 5000 && rules.ticket_move_back == 8000 && rules.ticket_closed_first == 4000 &&
         rules.ticket_closed_from == TicketClosedFrom551f12d3, "551f12d3: the move as delivered");
    RangePoolDefinition domain;
    domain.width = Integer{"250000000000000"};
    domain.slots = Integer{"1000000000"};
    domain.origin = Integer{"150000000000000000000"};
    const Integer first{"148000000000000000000"};
    // Without a move nothing changes, and a place below the origin is no range.
    Need(TicketGridOrigin(domain) == domain.origin && TicketRangeStart(domain, 7) == domain.origin + domain.width * 7 &&
         !GoldPhysicalRange(domain, first) && *GoldPhysicalRange(domain, domain.origin + domain.width * 7) == 7,
         "A chain that never moved keeps its places");
    domain.move_from = rules.ticket_move_from;
    domain.move_back = rules.ticket_move_back;
    Need(TicketGridOrigin(domain) == first && TicketRangeStart(domain, 5000) == first &&
         TicketRangeStart(domain, 12999) + domain.width == domain.origin, "8,000 tickets from 1.48e20 to 1.50e20");
    for (const uint64_t range : {0ULL, 3293ULL, 4093ULL, 4999ULL})
        Need(TicketRangeStart(domain, range) == domain.origin + domain.width * range, "A past range never moves");
    std::set<std::string> places;
    for (uint64_t range = 0; range < 13000; ++range) {
        const auto start = TicketRangeStart(domain, range);
        const auto back = GoldPhysicalRange(domain, start);
        Need(back && *back == range && places.insert(start.str()).second, "One range, one place, both ways");
    }
    Need(!GoldPhysicalRange(domain, first - domain.width) && !GoldPhysicalRange(domain, first + 1) &&
         !GoldPhysicalRange(domain, domain.origin + domain.width * 5000), "No range elsewhere");
    const int32_t from = rules.ticket_closed_from;
    Need(TicketRangeOpen(rules, 3999, from) && TicketRangeOpen(rules, 4000, from - 1) && !TicketRangeOpen(rules, 4000, from) &&
         !TicketRangeOpen(rules, 4999, from + 5) && TicketRangeOpen(rules, 5000, 1) && TicketRangeOpen(rules, 12999, from) &&
         !TicketRangeOpen(rules, 13000, 1), "Which ranges take a ticket, block by block");
    Need(TicketRangeOpen(FrontierGoldRules, 4000, from) && TicketRangeOpen(ReportAuditGoldRules, 99999, from),
         "The other chains are untouched");
}

// Every ticket audited (Alex, 10 Dec 2026): a chain with report_audits_from audits every report of a
// block's report batch, not only its Gold. The receipt carries the report's place in the batch.
static void ReportAudits()
{
    Need(!ReportAuditsActive(SelfReservationGoldRules, 1000000) && !ReportAuditsActive(FrontierGoldRules, 1000000) &&
         !ReportAuditsActive(GenesisIssuerGoldRules, 1000000), "Every chain that already ran audits only its Golds");
    Need(ReportAuditsActive(ReportAuditGoldRules, 1) && !ReportAuditsActive(ReportAuditGoldRules, 0),
         "The report audit rules take every report from the first claim");
    auto later = ReportAuditGoldRules;
    later.report_audits_from = 500;
    Need(!ReportAuditsActive(later, 499) && ReportAuditsActive(later, 500), "An activation height is exact");
    Need(ReportAuditGoldRules.tickets == FrontierGoldRules.tickets && ReportAuditGoldRules.self_window == FrontierGoldRules.self_window &&
         ReportAuditGoldRules.audits == FrontierGoldRules.audits && ReportAuditGoldRules.draw == FrontierGoldRules.draw &&
         ReportAuditGoldRules.self_reach == FrontierGoldRules.self_reach &&
         ReportAuditGoldRules.ledger_audit_pay == FrontierGoldRules.ledger_audit_pay,
         "Auditing every report changes nothing else");

    // A batch of two reports: each proves its place under the root, never another's.
    compact_gold_audit::Hash first{}, second{};
    first[0] = 1;
    second[0] = 2;
    const auto root = ReportBatchParent(first, second);
    Need(VerifyReportPath(first, root, 0, std::vector<compact_gold_audit::Hash>{second}) &&
         VerifyReportPath(second, root, 1, std::vector<compact_gold_audit::Hash>{first}), "Both places verify");
    Need(!VerifyReportPath(first, root, 1, std::vector<compact_gold_audit::Hash>{second}) &&
         !VerifyReportPath(second, root, 0, std::vector<compact_gold_audit::Hash>{first}), "A wrong place is refused");

    // The compact receipt: the first form for a Gold, the second for a place in a batch, one encoding each.
    const Fixture f;
    kzg_preview::CompactEarlyReceipt receipt;
    auto& terms = receipt.terms;
    auto& report = terms.report;
    report.request = f.request;
    report.range = f.range;
    report.owner = Author(1);
    report.proof.count_root[0] = 3;
    report.proof.scientific_root[0] = 4;
    report.proof.owner_signature = {5, 6, 7};
    terms.challenge_anchor = Work(9, 1);
    terms.challenger = Author(2);
    terms.nonce = Work(9, 2);
    terms.pledge = {8, 9};
    terms.auditors = {Author(3), Author(4)};
    terms.answers = {std::vector<uint8_t>{1}, std::vector<uint8_t>{2}};
    receipt.sampled_counts.resize(161);
    receipt.sampled_counts[0] = 0x4b;
    const WireBudget limits{100000, 1, Budget};
    const auto gold = kzg_preview::EncodeCompactEarlyReceipt(receipt, limits);
    Need(gold && std::ranges::equal(std::span{*gold}.first(17), std::string_view{"PGN-EARLY-COUNT-1"}),
         "A Gold keeps the first form");
    report.proof.report_index = 1;
    report.proof.report_path = {first};
    const auto member = kzg_preview::EncodeCompactEarlyReceipt(receipt, limits);
    Need(member && std::ranges::equal(std::span{*member}.first(17), std::string_view{"PGN-EARLY-COUNT-2"}),
         "A place in a batch uses the second form");
    Need(!EncodeEarlyAuditReceipt(receipt.terms, limits), "The long form never drops a place");
    Need(ReportOwnedLeaf(first, Author(1)) != ReportOwnedLeaf(first, Author(2)) && ReportOwnedLeaf(first, Author(1)) != first,
         "A batch leaf names its owner: nobody takes another miner's ticket");
    const uint256 asked{uint256::ONE};
    Need(TicketAuditSubject(asked, Author(1)) == TicketAuditSubject(asked, Author(1)) &&
         TicketAuditSubject(asked, Author(1)) != TicketAuditSubject(asked, Author(2)) &&
         TicketAuditSubject(asked, Author(1)) != TicketAuditSubject(uint256{2}, Author(1)),
         "A ticket is audited once per request and owner, whatever its counts; a rival keeps its own");
    const auto decoded = kzg_preview::DecodeCompactEarlyReceipt(*member, limits);
    Need(decoded && decoded->terms.report.proof.report_index == 1 &&
         decoded->terms.report.proof.report_path == std::vector<compact_gold_audit::Hash>{first} &&
         kzg_preview::EncodeCompactEarlyReceipt(*decoded, limits) == member, "The second form reads back exactly");
    const auto plain = kzg_preview::DecodeCompactEarlyReceipt(*gold, limits);
    Need(plain && plain->terms.report.proof.report_index == 0 && plain->terms.report.proof.report_path.empty(),
         "The first form has no place");
    auto forged = *gold;
    forged[16] = '2';
    Need(!kzg_preview::DecodeCompactEarlyReceipt(forged, limits), "A first-form body never reads as the second form");
    report.proof.report_index = 2;
    Need(!kzg_preview::EncodeCompactEarlyReceipt(receipt, limits), "A place past its path is refused");

    // Wire vector only. Python GoldReport.claim is 283 bytes including the
    // assigned ticket, so even the nested CompactSize encoding is checked.
    report.proof.report_index = 1;
    report.lease = GoldClaimLease{f.deadline, report.owner, f.generation, {8, 9},
                                  GoldLeaseEpochReference{f.chain, f.range}};
    receipt.sampled_counts.clear();
    terms.nonce.SetNull();
    terms.opening = {first, second};
    auto& answers = receipt.autonomous.emplace();
    for (size_t i = 0; i < answers[0].size(); ++i) {
        answers[0][i] = static_cast<uint8_t>(i);
        answers[1][i] = static_cast<uint8_t>(255 - i);
    }
    Need(!kzg_preview::EncodeCompactEarlyReceipt(receipt, limits), "A2 excludes the old challenge pledge");
    terms.pledge.clear();
    const auto wire = kzg_preview::EncodeCompactEarlyReceipt(receipt, limits);
    Need(wire && wire->size() == 984 &&
         HexStr(AuditSha(*wire)) == "b20c4ca25ff2e14ee4cbba1bc732b8f1bc5160898123aa6871f8c019f9047950",
         "The full receipt encoding agrees with the engine");
}

static void AutonomousReceipts()
{
    namespace kg = pgn::core::compact_gold_audit::kzg_preview;
    namespace tree = pgn::core::compact_gold_audit::detail;
    using Node = compact_gold_audit::Hash;
    auto rules = WeeklyAuditGoldRules;
    Need(!AutonomousAuditsActive(rules, 1), "Existing networks keep their receipts");
    rules.autonomous_audits_from = 500;
    Need(!AutonomousAuditsActive(rules, 499) && AutonomousAuditsActive(rules, 500),
         "Activation is inclusive at the report block");

    // Independent Python _digest vectors, including the byte order of the beacon.
    const auto vector_scope = kg::AutonomousAnswerScope(Node{1}, Work(9, 1), Author(2), Author(3), 1, {2, 4, 36, 99});
    kg::AutonomousSlotProofs sequence{};
    for (size_t i = 0; i < sequence.size(); ++i) sequence[i] = static_cast<uint8_t>(i);
    Need(HexStr(vector_scope) == "49548fbaf393f91acdf09926dded5f01fc884f0f667f3cc16ff8bb7e0f977d95" &&
         HexStr(kg::AutonomousCentileChallenge(vector_scope, 36)) ==
            "b7441c4980e555cd45cf0666e982685ee947ba301165992cdc4cd7d952194059" &&
         HexStr(kg::AutonomousAnswerDigest(vector_scope, sequence)) ==
            "bc033cd32d69fbb0c76a088c5221cd1c273598d3f1ff189b18e033a18f967a08",
         "The actor and centile challenges agree with the engine");

    NativeAuditLedger paid;
    for (const bool ticket : {false, true}) {
        Fixture f;
        if (ticket) {
            f.request = Work(8, 2);
            ++f.range;
        }
        const WireBudget limits{100000, 1, Budget};
        kg::CompactEarlyReceipt receipt;
        auto& proofs = receipt.autonomous.emplace();
        auto& terms = receipt.terms;
        auto& report = terms.report;
        report.request = f.request;
        report.range = f.range;
        const auto owner = Key(200);
        report.owner = GetScriptForDestination(WitnessV0KeyHash(owner.GetPubKey()));
        report.lease = SelfLease(f, owner, report.owner, report.owner, GoldSelfReservationIdentity(f.chain), f.range);
        report.proof.scientific_root[0] = 4;
        std::array<Node, 2 * TreeWidth> nodes{};
        for (size_t i = 0; i < PartitionCount; ++i) {
            const XOnlyPubKey point{Key(static_cast<uint8_t>(i + 1)).GetPubKey()};
            std::ranges::copy(point, nodes[TreeWidth + i].begin());
        }
        std::fill(nodes.begin() + TreeWidth + PartitionCount, nodes.end(),
                  tree::Final(tree::Domain("PGN/GOLD/AUDIT-PAD/1")));
        for (size_t i = TreeWidth - 1; i > 0; --i) nodes[i] = tree::Parent(nodes[2*i], nodes[2*i+1]);
        report.proof.count_root = nodes[1];
        const auto identity = ReportIdentity({ToHash(f.chain), ToHash(f.request)}, nodes[1], report.proof.scientific_root);
        const auto owner_work = ScriptWorkChallenge({f.chain, uint256{identity}, f.request}, report.owner, Budget);
        Need(owner_work.has_value(), "The owner signs before the beacon");
        report.proof.owner_signature = Sign(*owner_work, owner);
        Need(VerifyAutonomousReportSignature(f.chain, report, Budget), "The initial report verifies");

        terms.challenge_anchor = Work(9, 1);
        terms.challenger = Author(2);
        const auto sample = kg::AutonomousSample(f.chain, terms, identity);
        const auto prefix = tree::Prefix(sample.indices);
        Need(prefix.has_value(), "The beacon draws two centile samples");
        const auto open = [&](auto& self, size_t node, size_t first, size_t end) -> void {
            if (first + 1 == end || (*prefix)[first] == (*prefix)[end]) {
                terms.opening.push_back(nodes[node]);
                return;
            }
            const auto middle = (first + end) / 2;
            self(self, 2 * node, first, middle);
            self(self, 2 * node + 1, middle, end);
        };
        open(open, 1, 0, TreeWidth);
        const auto sign_slot = [&](size_t slot, bool prepare_proofs) {
            const auto actor = Key(static_cast<uint8_t>(201 + slot));
            terms.auditors[slot] = GetScriptForDestination(WitnessV0KeyHash(actor.GetPubKey()));
            const auto scope = kg::AutonomousAnswerScope(ReportOwnedLeaf(identity, report.owner), terms.challenge_anchor,
                terms.challenger, terms.auditors[slot], static_cast<uint8_t>(slot), sample.indices[slot]);
            if (prepare_proofs) {
                for (size_t i = 0; i < SamplesPerSlot; ++i) {
                    const auto index = sample.indices[slot][i];
                    const uint256 message{kg::AutonomousCentileChallenge(scope, index)};
                    Need(Key(static_cast<uint8_t>(index + 1)).SignSchnorr(message,
                        std::span{proofs[slot]}.subspan(i * 64, 64), nullptr, uint256{}), "The centile proof signs");
                }
            }
            const uint256 digest{kg::AutonomousAnswerDigest(scope, proofs[slot])};
            const auto work = ScriptWorkChallenge({f.chain, digest, terms.challenge_anchor}, terms.auditors[slot], Budget);
            Need(work.has_value(), "The answer has a signing challenge");
            terms.answers[slot] = Sign(*work, actor);
        };
        sign_slot(0, true);
        sign_slot(1, true);
        if (ticket) {
            report.proof.report_index = 1;
            report.proof.report_path = {Node{7}};
        }
        const auto wire = kg::EncodeCompactEarlyReceipt(receipt, limits);
        Need(wire && kg::IsAutonomousReceipt(*wire) && kg::IsCompactEarlyGoldWitness(*wire),
             "The native witness recognizes either kind of report");
        const auto decoded = kg::DecodeCompactEarlyReceipt(*wire, limits);
        Need(decoded && kg::EncodeCompactEarlyReceipt(*decoded, limits) == wire &&
             kg::VerifyAutonomousSampleAnswers(f.chain, identity, *decoded, sample.indices, Budget),
             "Both signed answers verify after decoding");
        const auto history = kg::DecodeAcceptedGoldHistoryEntry(*wire, f.chain, limits);
        Need(history && history->proof.seed == sample.seed && history->proof.indices == sample.indices &&
             history->receipt.terms.auditors == terms.auditors, "Replay projects the original draw and authors");
        NativeReportAudit row;
        row.report.commitment.root = uint256{identity};
        row.owner = report.owner;
        ProjectVerifiedJobs(row, history->receipt.terms, history->proof, 501, 502);
        const auto subject = ticket ? EarlyReportAuditKey(f.chain, TicketAuditSubject(f.request, report.owner)) : f.request;
        Need(paid.emplace(subject, std::move(row)).second, "A batch ticket and a Gold have separate audit rows");
        const auto reserved = GoldAuditWitnessReservation(*wire);
        CMutableTransaction tx;
        tx.vin.resize(1);
        tx.vin[0].scriptWitness.stack = {Bytes{reserved.begin(), reserved.end()}, *wire};
        CBlock block;
        block.vtx.push_back(MakeTransactionRef(std::move(tx)));
        const auto facts = kg::ReadEarlyGoldFacts(block, f.chain, limits);
        Need(facts && facts->size() == 1 && facts->front().batch_member == ticket &&
             facts->front().auditors == terms.auditors && facts->front().report == uint256{identity} &&
             facts->front().leaf == (ticket ? TicketAuditSubject(f.request, report.owner) : uint256{}),
             "The historical audit facts retain the correct subject and both authors");
        auto extra = *wire;
        extra.push_back(0);
        Need(!kg::DecodeCompactEarlyReceipt(extra, limits) &&
             !kg::DecodeCompactEarlyReceipt(std::span{*wire}.first(wire->size() - 1), limits),
             "A receipt consumes exactly its canonical bytes");
        const auto verified = [&] { return kg::VerifyAutonomousSampleAnswers(f.chain, identity, receipt, sample.indices, Budget); };
        terms.opening.push_back(Node{1});
        Need(!verified(), "Unexpected frontier data is refused");
        terms.opening.pop_back();
        terms.challenge_anchor = Work(9, 2);
        Need(!verified(), "Changing the beacon invalidates the signed answers");
        terms.challenge_anchor = Work(9, 1);
        proofs[1][64] ^= 1;
        sign_slot(1, false);
        Need(!verified(), "A valid actor signature cannot replace a missing centile proof");
    }
    constexpr int64_t monday = 345600 + 3000 * int64_t{604800};
    Need(rules.audit_pay_seconds == 604800 && AuditPayPeriod(monday-1, rules.audit_pay_seconds) == 2999 &&
         AuditPayPeriod(monday, rules.audit_pay_seconds) == 3000, "Monday UTC still changes the payment period");
    const auto entitlements = GroupAuditEntitlements(paid, 500, 502, 100);
    Need(entitlements.tasks == 4 && entitlements.recipients.size() == 2 &&
         entitlements.recipients[0].nValue == 50 && entitlements.recipients[1].nValue == 50 &&
         AuditSettlementTaskCommitment(paid, 500, 501).first == 0 &&
         AuditSettlementTaskCommitment(paid, 502, 503).first == 0,
         "Both slots per report are payable exactly once and grouped by auditor");
}

// The facts of a branch, applied and undone as the chainstate does, without a chain.
class FactView final : public CCoinsViewBacked {
public:
    std::map<uint256, FactClaim> facts;
    explicit FactView(CCoinsView& base) : CCoinsViewBacked(&base) {}
    std::optional<FactClaim> GetPgnFact(const uint256& key) const override
    {
        const auto found = facts.find(key);
        return found == facts.end() ? std::nullopt : std::optional{found->second};
    }
    void Apply(const FactCommit& step)
    {
        for (const auto& change : step.changes) {
            Need(GetPgnFact(change.fact) == change.before, "A step applies to the facts it was made from");
            if (change.after) facts.insert_or_assign(change.fact, *change.after); else facts.erase(change.fact);
        }
    }
    void Undo(const FactCommit& step)
    {
        for (const auto& change : step.changes) {
            Need(GetPgnFact(change.fact) == change.after, "A step is undone from the facts it left");
            if (change.before) facts.insert_or_assign(change.fact, *change.before); else facts.erase(change.fact);
        }
    }
};

// Block 2 of 551f12d3 may carry the receipt of the report of block 1 (audits open on the claim block from block 1);
// every chain without that rule keeps the two-block gate it always had.
static void ReceiptGate()
{
    Need(!AutonomousReceiptPossible(ColourGoldRules, 1) && AutonomousReceiptPossible(ColourGoldRules, 2) &&
             AutonomousReceiptPossible(ColourGoldRules, 3),
         "551f12d3: a receipt of the block 1 report may enter block 2");
    for (const auto& entry : GoldChainRuleTable) {
        if (entry.rules.claim_anchor_from != 0) continue;
        for (int32_t height = 0; height < 40; ++height) {
            Need(AutonomousReceiptPossible(entry.rules, height) == AutonomousAuditsActive(entry.rules, height - 2),
                 "chains without the claim anchor keep the two-block receipt gate");
        }
    }
    for (int32_t height = 0; height < 40; ++height) {
        const int32_t claim = height - 1 >= ClaimAnchorGoldRules.claim_anchor_from ? height - 1 : height - 2;
        Need(AutonomousReceiptPossible(ClaimAnchorGoldRules, height) == AutonomousAuditsActive(ClaimAnchorGoldRules, claim),
             "1b003fb5: the gate follows its claim anchor height");
    }
}

// One settled report per ticket (GoldChainRules::ticket_unique_from): on from block 1 of the 16 December testnet and of
// the 17 December testnet restarted from Beta 116, the last two entries.
static void UniqueTickets()
{
    for (const auto& entry : GoldChainRuleTable) {
        const bool december_16 = &entry == &GoldChainRuleTable.back() || &entry == &GoldChainRuleTable.back() - 1;
        Need(UniqueTicketsActive(entry.rules, 1) == december_16 &&
             UniqueTicketsActive(entry.rules, std::numeric_limits<int32_t>::max()) == december_16,
             "Only the 16 and 17 December testnets settle one report per ticket, from their first block");
    }
    Need(!UniqueTicketsActive(GoldChainRulesFor(uint256::ONE), 1000000), "An unknown genesis does not either");
    auto on = WeeklyAuditGoldRules;
    on.ticket_unique_from = 700;
    Need(!UniqueTicketsActive(on, 699) && UniqueTicketsActive(on, 700) && UniqueTicketsActive(on, 701),
         "The rule holds from its carrier height on, never before");

    const uint256 chain{uint256::ONE};
    const auto ticket = [](uint64_t range, unsigned char owner, unsigned char report) {
        EarlyGoldAuditFact fact{range, Work(40, range), Work(41, report), {}, {}, Author(owner), {Author(8), Author(9)}};
        fact.batch_member = true;
        fact.leaf = TicketAuditSubject(fact.request, fact.owner);
        return fact;
    };
    const auto gold = [&](uint64_t range, unsigned char owner, unsigned char report) {
        auto fact = ticket(range, owner, report);
        fact.batch_member = false;
        fact.leaf = {};
        return fact;
    };
    const auto step = [&](unsigned char from, unsigned char to) {
        FactHistoryStep result;
        result.direction = FactDirection::Forward;
        result.forward.before = FactHead{chain, Work(42, from)};
        result.forward.after = FactHead{chain, Work(42, to)};
        return result;
    };
    using Receipts = std::vector<EarlyGoldAuditFact>;
    auto& empty = CoinsViewEmpty::Get();
    const auto first = ticket(70, 1, 1), rival = ticket(70, 2, 2), other = ticket(71, 2, 3);
    Need(first.request == rival.request && first.leaf != rival.leaf, "Two miners reported on the same ticket");

    // Off: today's chain, fact for fact. The rival's report is settled too.
    {
        FactView view{empty};
        auto one = step(1, 2), two = step(2, 3);
        Need(AppendEarlyGoldAuditFacts(one, view, Receipts{first}, false) && one.forward.changes.size() == 1 &&
             one.forward.changes[0].fact == EarlyReportAuditKey(chain, first.leaf), "Off: a ticket leaves its one fact");
        view.Apply(one.forward);
        Need(AppendEarlyGoldAuditFacts(two, view, Receipts{rival}, false), "Off: the rival's report is settled as before");
    }
    // On: the first settled report closes the ticket, for the rival as for its owner.
    FactView view{empty};
    auto settled = step(1, 2);
    Need(AppendEarlyGoldAuditFacts(settled, view, Receipts{first}, true) && settled.forward.changes.size() == 2,
         "On: a ticket leaves its report and its range");
    view.Apply(settled.forward);
    Need(TicketRangeTaken(view, chain, 70) && !TicketRangeTaken(view, chain, 71), "Only its own range is taken");
    Need(!TicketRangeTaken(view, uint256{2}, 70), "Another chain keeps its own ranges");
    Need(!CheckEarlyGoldAuditFacts(view, chain, Receipts{rival}, true), "On: a second report on the ticket is refused");
    Need(!CheckEarlyGoldAuditFacts(view, chain, Receipts{first}, true), "On: the same report is refused twice, as before");
    Need(CheckEarlyGoldAuditFacts(view, chain, Receipts{other}, true), "On: every other ticket is settled as before");
    auto refused = step(2, 3);
    Need(!AppendEarlyGoldAuditFacts(refused, view, Receipts{other, rival}, true) && refused.forward.changes.empty(),
         "A refused block writes nothing");
    // Two reports on one ticket in one block.
    FactView fresh{empty};
    Need(!CheckEarlyGoldAuditFacts(fresh, chain, Receipts{first, rival}, true) &&
         CheckEarlyGoldAuditFacts(fresh, chain, Receipts{first, rival}, false), "On: one block settles a ticket once");
    // A reorganisation gives the ticket back, then the rival may win it.
    view.Undo(settled.forward);
    Need(view.facts.empty() && CheckEarlyGoldAuditFacts(view, chain, Receipts{rival}, true),
         "A block taken back frees its tickets");

    // One Gold, one block: a Gold is never refused because of a ticket, whatever came first.
    view.Apply(settled.forward);
    auto later = step(2, 3);
    Need(AppendEarlyGoldAuditFacts(later, view, Receipts{gold(70, 2, 4)}, true) && later.forward.changes.size() == 2,
         "A Gold on a ticket already settled is audited exactly as before");
    FactView claimed{empty};
    claimed.facts.emplace(GoldPhysicalClaimKey(chain, 70), FactClaim{Work(41, 4), Work(42, 2)});
    Need(!CheckEarlyGoldAuditFacts(claimed, chain, Receipts{first}, true) &&
         CheckEarlyGoldAuditFacts(claimed, chain, Receipts{first}, false) &&
         CheckEarlyGoldAuditFacts(claimed, chain, Receipts{gold(70, 2, 4)}, true),
         "On: a range with a Gold keeps its Gold, not a ticket beside it");
    FactView audited{empty};
    auto won = step(1, 2);
    Need(AppendEarlyGoldAuditFacts(won, audited, Receipts{gold(70, 2, 4)}, true) && won.forward.changes.size() == 2 &&
         !won.forward.changes.empty(), "A Gold writes its two facts, never a ticket's");
    audited.Apply(won.forward);
    Need(!CheckEarlyGoldAuditFacts(audited, chain, Receipts{first}, true), "On: no ticket is settled after its Gold");
    Need(!CheckEarlyGoldAuditFacts(fresh, chain, Receipts{first, gold(70, 2, 4)}, true) &&
         !CheckEarlyGoldAuditFacts(fresh, chain, Receipts{gold(70, 2, 4), first}, true),
         "On: one block never settles a ticket and its Gold, in either order");

    // Settled before the height: no range was recorded, so that ticket may be settled once more, then never again.
    FactView crossing{empty};
    auto before = step(1, 2), after = step(2, 3);
    Need(AppendEarlyGoldAuditFacts(before, crossing, Receipts{first}, false), "Before the height");
    crossing.Apply(before.forward);
    Need(AppendEarlyGoldAuditFacts(after, crossing, Receipts{rival}, true), "Once after the height");
    crossing.Apply(after.forward);
    Need(!CheckEarlyGoldAuditFacts(crossing, chain, Receipts{ticket(70, 3, 5)}, true), "Never twice after the height");
}

// Robert, 17 Dec 2026: the rosettes of a ticket audited without a Gold are paid by any Gold, from a given height.
static void TicketRosettes()
{
    const auto today = GoldChainRulesFor(*uint256::FromHex("551f12d3bf09cd5a48522b80be1846b2df42713422ef93602ceaf86aaa7437bd"));
    Need(today.ticket_rosettes_from == TicketRosettesFrom551f12d3, "551f12d3 takes the delivered height");
    for (const auto& entry : GoldChainRuleTable)
        Need(&entry == &GoldChainRuleTable.back() || !entry.rules.ticket_rosettes_from, "Every other chain keeps its rosettes");
    Need(TicketRosettesFrom551f12d3 != 0 || !TicketRosettesActive(today, std::numeric_limits<int32_t>::max()),
         "Height 0: never active");
    auto on = today;
    on.ticket_rosettes_from = 700;
    Need(!TicketRosettesActive(on, 699) && TicketRosettesActive(on, 700) && TicketRosettesActive(on, 701),
         "Active from its carrier height on, never before");
    on.ticket_unique_from = 0;
    Need(!TicketRosettesActive(on, 700), "Never without one settled ticket per range");

    // A claim names the range its gap starts in, and the range its settled ticket.
    const auto chain = *uint256::FromHex("551f12d3bf09cd5a48522b80be1846b2df42713422ef93602ceaf86aaa7437bd");
    const RangePoolDefinition domain{Integer{1000}, Integer{1000}, Integer{50}, 1, 1};
    FactView view{CoinsViewEmpty::Get()};
    const auto fact = [&](uint64_t range) { return FactClaim{Work(50, range), Work(51, range)}; };
    for (const uint64_t range : {0, 7, 49}) view.facts.emplace(EarlyTicketRangeKey(chain, range), fact(range));
    const auto found = [&](const Integer& lower, std::string_view version = "PGN certified gap V2") {
        pgn::core::detail::Writer out{{}, EncodingLimits{0, 4096, 32, 0}};
        out.domain(version);
        out.integer(lower);
        out.integer(Integer{40});
        GoldRosetteClaimProof claim;
        claim.evidence.scientific_bytes = out.data;
        return TicketRosetteFact(view, chain, claim, domain);
    };
    Need(found(1000) == fact(0) && found(1999) == fact(0) && found(8500) == fact(7) &&
         found(8500, "PGN certified gap V1") == fact(7) && found(50999) == fact(49), "The ticket of the gap's range");
    Need(!found(2000) && !found(999) && !found(51000) && !found(8500, "PGN certified gap V3") &&
         !TicketRosetteFact(view, chain, GoldRosetteClaimProof{}, domain), "No ticket, no range or no gap: nothing");

    // A ticket and, later, another miner's Gold on one range: one request, and each claim is in its own report.
    const auto report_of = [&](uint8_t ticket, const std::optional<Digest>& membership) {
        const EncodingLimits limits{100, 4096, 32, 100};
        NativeReportAudit audit;
        audit.range = {{}, Integer{8000}, Integer{1000}, 100};
        audit.range.ticket_id.fill(ticket);
        audit.compact_gold_proof = true;
        audit.report.commitment.request = uint256::ONE;
        std::vector<SegmentResult> segments;
        for (uint32_t i = 0; i < 100; ++i) segments.push_back({i, {}});
        segments[25].records.push_back({Integer{8255}, Integer{40}, 1});
        auto root = commitRange(audit.range, segments, limits, AuditSha).root;
        GoldRosetteClaimProof claim;
        claim.request = uint256::ONE;
        claim.evidence.segment_bytes = encodeSegment(audit.range, segments[25], limits);
        claim.evidence.inclusion = proveSegment(audit.range, segments, 25, limits, AuditSha);
        if (membership) {
            claim.opened_roots = std::pair{root, *membership};
            root = CombinedGoldScientificRoot(root, *membership);
        }
        audit.details_root = root;
        return std::pair{claim, audit};
    };
    Digest membership;
    membership.fill(9);
    const auto [ticket_claim, ticket] = report_of(1, {});
    const auto [gold_claim, gold] = report_of(2, membership);
    NativeAuditLedger ledger;
    ledger.audit_chain = chain;
    ledger.emplace(uint256{2}, ticket);
    const auto closed = RosetteReportsAt(ledger, 1);
    Need(closed.empty(), "Before the height a ticket's rosette has no report");
    const RosetteReports alone{{uint256::ONE, &ticket}}, both{{uint256::ONE, &ticket}, {uint256::ONE, &gold}};
    Need(RosetteReport(alone, ticket_claim) == &ticket && !RosetteReport(closed, ticket_claim), "Found by its request");
    Need(RosetteReport(both, ticket_claim) == &ticket && RosetteReport(both, gold_claim) == &gold,
         "The proof of a claim says which of two reports holds it");
    auto changed = ticket_claim;
    changed.evidence.segment_bytes.back() ^= 1;
    auto roots = gold_claim;
    roots.opened_roots->second[0] ^= 1;
    Need(!RosetteReport(both, changed) && !RosetteReport(both, roots), "A changed proof is in neither");
    ledger.emplace(uint256::ONE, gold);
    Need(RosetteReport(RosetteReportsAt(ledger, 1), gold_claim) == &ledger.at(uint256::ONE),
         "A Gold's rosettes keep their report, whatever the height");
}

int main()
{
    ECC_Context ecc;
    try {
        RuleTable();
        SelfReservation();
        FourCards();
        Window();
        CountedWindow();
        FrontierRule();
        OpenAudits();
        DrawRules();
        LeaseWire();
        OwnerCache();
        ReportAudits();
        MovedSearch();
        UniqueTickets();
        TicketRosettes();
        ReceiptGate();
        AutonomousReceipts();
    } catch (const std::exception& error) {
        std::cerr << "FAIL: " << error.what() << '\n';
        return 1;
    }
    std::cout << "gold self reservation: ok\n";
    return 0;
}
