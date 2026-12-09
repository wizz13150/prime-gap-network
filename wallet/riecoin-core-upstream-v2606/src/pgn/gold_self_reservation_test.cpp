// Issuer-free Gold tickets (task 81, step 3): genesis rule table and self-reservation.
// Public scalar fixtures and native BIP322 only; no wallet, chain or network.
#include <pgn/native_compact_gold_claim.h>
#include <pgn/native_compact_gold_early_scope.h>
#include <pgn/native_compact_gold_kzg_carrier_preview.h>
#include <pgn/gold_chain_rules.h>
#include <pgn/native_gold_self_reservation.h>
#include <pgn/native_gold_open_audit.h>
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
    Need(GoldChainRuleTable.size() == 9, "Eight issuer geneses and the Beta 71 testnet");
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

int main()
{
    ECC_Context ecc;
    try {
        RuleTable();
        SelfReservation();
        Window();
        CountedWindow();
        OpenAudits();
        DrawRules();
        LeaseWire();
        OwnerCache();
    } catch (const std::exception& error) {
        std::cerr << "FAIL: " << error.what() << '\n';
        return 1;
    }
    std::cout << "gold self reservation: ok\n";
    return 0;
}
