// MIT. One table of Gold ticket and audit rules, keyed by genesis.
// A genesis that is not listed keeps the genesis issuer rules, exactly as before.
#pragma once

#include <consensus/consensus.h>
#include <uint256.h>

#include <array>
#include <cstdint>
#include <iterator>
#include <optional>
#include <string_view>

namespace pgn::core {

enum class GoldTicketRule : uint8_t {
    GenesisIssuers,  // A ticket is valid only when signed by an issuer of the genesis plan or lease epoch.
    SelfReservation, // The Gold owner signs its own reservation; the chain bounds the range window.
};

enum class GoldAuditRule : uint8_t {
    GenesisIssuers,  // An audit is opened by an issuer other than the miner.
    DrawnRecentWork, // Two distinct non-miners drawn among recent Gold owners (native_gold_open_audit.h).
};

// The auditor draw of DrawnRecentWork (native_gold_open_audit.h). These named
// constants are the only place to retune it: window start, widening per block,
// ceiling, the blocks of recent work read, and the bootstrap author count.
inline constexpr int32_t GoldAuditWorkBlocks{288};
inline constexpr uint32_t GoldAuditDrawStart{2};
inline constexpr uint32_t GoldAuditDrawStep{2};
inline constexpr uint32_t GoldAuditDrawLimit{16};
inline constexpr uint32_t GoldAuditBootstrapAuthors{8};
// From this claim height on (Gold Testnet 1042aed3, Beta 75, decision of Alex), a bootstrap draw
// also lets the miner answer its own Gold and one author give both answers, as every chain before allowed: a
// miner alone, or two miners, are audited again. The strict rule (two distinct non-miners) applies once the
// recent work holds GoldAuditBootstrapAuthors distinct authors. Height 1: every claim of the chain is covered.
inline constexpr int32_t GoldAuditSoloFromHeight{1};  // Alex, 9 Dec 2026: no waiting. A relaxation: no past block changes

struct GoldAuditDrawRules {
    int32_t work_blocks{0};       // Gold claims read before the claim block.
    uint32_t start{0};            // Ranks drawn in the beacon block.
    uint32_t step{0};             // Ranks added per later block.
    uint32_t limit{0};            // Ranks never drawn past this.
    uint32_t bootstrap_authors{0}; // Below this many distinct non-miners, any two non-miners answer.
    int32_t solo_from_height{0};   // 0: never. From this claim height, a bootstrap draw also admits the miner.
    // 0: never. From this claim height, everybody answers, one author twice included, however many authors there
    // are: the two distinct ranked authors (8 Dec 2026, d48963b, never decided by Alex or Robert) are gone. A
    // relaxation: no past block changes, and below bootstrap_authors distinct authors nothing changes at all.
    int32_t free_from_height{0};
    constexpr bool operator==(const GoldAuditDrawRules&) const = default;
};

inline constexpr GoldAuditDrawRules OpenGoldAuditDraw{
    GoldAuditWorkBlocks, GoldAuditDrawStart, GoldAuditDrawStep, GoldAuditDrawLimit, GoldAuditBootstrapAuthors,
    GoldAuditSoloFromHeight};

struct GoldChainRules {
    GoldTicketRule tickets{GoldTicketRule::GenesisIssuers};
    // Under SelfReservation: the range must be among this many lowest free ranges at the parent.
    uint32_t self_window{0};
    GoldAuditRule audits{GoldAuditRule::GenesisIssuers};
    GoldAuditDrawRules draw{};
    // Where a self-reserved range may lie.
    // 0: among the self_window lowest free ranges (chain 1042aed3). A ticket without Gold leaves its range
    //    free for ever, so that window fills with searched ranges and the chain stops (9 Dec 2026).
    // > 0: any free range at most self_reach above the highest range a Gold closed on the branch.
    //    Every claim the first rule admits is admitted here; the ranges above the highest Gold are always new.
    uint32_t self_reach{0};
    // Who decides the audit pay of a period.
    // false: the pay pages are signed by more than 2/3 of the actors of the genesis ticket plan
    //    (native_certified_audit_settlement.h). On 1042aed3 those actors are two keys nobody holds: nothing is paid.
    // true: every node recomputes the pay from the audits the Gold blocks carry (native_audit_settlement.h).
    //    Nobody signs, and a miner alone is paid.
    bool ledger_audit_pay{false};
    // Which reports an open audit (DrawnRecentWork) may take.
    // 0: only the Gold claimed in the block before the beacon (chains 1042aed3 and 27fef3c5). The other reports
    //    of the block's report batch, the tickets without a Gold, are never audited (Alex, 10 Dec 2026: every
    //    ticket must be audited, as on every issuer chain; plan 81: two audits per report).
    // > 0: from this claim block height on, every report of the block's report batch is audited the same way:
    //    same beacon, same draw (without the report's own owner), same two answers. The receipt proves the
    //    report's place in the batch whose root the claim block's coinbase commits.
    int32_t report_audits_from{0};
    // When the audits are paid (ledger_audit_pay only).
    // 0: every audit_period Golds of the genesis (125 tPGN for 10 Golds).
    // > 0: once per period of this many seconds (604800: a week, Robert 12 Nov 2026), periods starting
    //    on Monday 00:00 UTC. The first block whose median time is in a new period pays the audits that
    //    passed up to the last block of the periods before it, with the same 12.5 tPGN per Gold.
    uint32_t audit_pay_seconds{0};
    // The Gold target. 0: the merit controller of the genesis (27.5 on the issuer-free chains).
    // > 0: from this median time past of the parent on, the target of every block on top of a parent is computed
    //    from the tickets audited during the hour before the parent's hour, for six Golds an hour, by half merits
    //    from 27.5 (gold_hourly_target.h). A Core update sets it: every node must run that Core before the time.
    //    Auditors read the target of the claim block's parent (getpgngoldauditdraw) and the rosettes the target of
    //    their own block (science_at), so a target change never leaves a ticket unaudited.
    int64_t hourly_target_from{0};
    // One settled report per ticket. 0: never; a rival's report on a range whose ticket was already settled is
    //    audited and paid again (31 tickets of 61589578 at block 587).
    // > 0: from this carrier height on, a block may not settle a ticket report on a range that a Gold claims or
    //    that an earlier block (or another receipt of the same block) settled. A Gold is never concerned: it is
    //    claimed and audited on its range whatever was settled there before. Ranges are recorded from this
    //    height only: one settled before it may be settled once more. No chain sets it: every node must run
    //    the same Core before the height.
    int32_t ticket_unique_from{0};
    int32_t autonomous_audits_from{0}; // Claim height. Zero leaves existing networks unchanged.
    // Where the audit of a report opens.
    // 0: on the beacon, the block after the report's block (8 Dec 2026, d48963b, never decided by Alex): the draw
    //    waits one more Gold block.
    // > 0: from this claim height on, the audit opens on the report's own block: its hash is the draw's chance,
    //    and the two answers may enter the very next block (Alex, 16 Dec 2026: "pourquoi on attendrait un bloc ?").
    //    A claim below the height keeps the beacon after it, so the block at this height anchors both kinds.
    //    A Core update sets it: every node must run that Core before the height.
    int32_t claim_anchor_from{0};
    // When a ticket's audits become available (Alex, 16 Dec 2026: "les audits deviennent affectables dès que la
    // ligne est orange", the block only turns a line green).
    // 0: once its report is in a block (claim_anchor_from).
    // > 0: a ticket (a report of a block's batch, not the block's Gold) placed in a block at this height or above
    //    may also be audited on an earlier block of its branch, at most prior_anchor_reach blocks below its own:
    //    the tip its auditor read when it took the audit, before the report was in any block. The draw reads the
    //    Gold work up to that anchor, so every node knows it as soon as the ticket is finished. The receipt still
    //    enters a block after the report's. A Core update sets it: every node must run that Core before the height.
    int32_t prior_anchor_from{0};
    uint32_t prior_anchor_reach{0};
    // 0: never. > 0: a ticket placed at this height or above may be audited on any earlier block of its branch whose
    // header time is at most PriorAnchorSeconds before that of its block's parent, however many blocks lie between
    // them (Alex, 23 Dec 2026: "on va parler en temps, on ne parle plus en bloc"). The parent: its time is known
    // before the block, a slow block never ages the audits taken on the tip before it, and the parent itself is always
    // allowed. The header time, not the median time past, which is the time of five blocks earlier: on 551f12d3 it
    // refused 1012 audits surely younger than two hours, the header time none. ContextualCheckBlockHeader lets a miner
    // move the time of its block by 15 seconds at most. A Core update sets it: every node must run that Core before
    // the height, an older one refuses the block.
    int32_t timed_prior_anchor_from{0};
    // Whose rosettes a Gold may carry (Robert, 17 Dec 2026: "elles voyagent avec les plages auditees entre les
    // noeuds ; aucune ne doit se perdre").
    // 0: only those of a report that won a Gold. A claim names its report by its request, and the audit of a ticket
    //    without a Gold is recorded under its request and owner: its rosettes are refused, so they are never paid.
    // > 0: from this carrier height on, a Gold block also carries the rosettes of the tickets audited without a Gold,
    //    whoever audited or searched them and whenever their audit was settled. The claim keeps its format. Its gap
    //    gives its range, and the range its one settled ticket: ticket_unique_from must hold at that height.
    //    Nothing else changes: the report's owner is paid, in equal shares per colour, an empty pot is carried over,
    //    and a gap is never paid twice. A Core update sets it: every node must run that Core before the height, an
    //    older one refuses the block.
    int32_t ticket_rosettes_from{0};
    // How the hourly target (hourly_target_from) rounds (Alex, 18 Dec 2026: "ca doit pas faire des bonds de 0,5").
    // 0: down to the half merit (5ac85df7: 27.93 gives 27.5).
    // > 0: from this median time past of the parent on, to the nearest tenth as in f776000: M = max(27.5,
    //    24 + ln(30 x H) / ln 3), H the audited search rate in T positions/s (gold_hourly_target.h). A Core update
    //    sets it: every node must run that Core before the time, an older one refuses a target that is no half merit.
    int64_t hourly_tenths_from{0};
    // Which rule sets the target of the hourly chains. 0: the hour alone (gold_hourly_target.h).
    // > 0: from this median time past of the parent on, the steady target (gold_steady_target.h, 24 Dec 2026): the
    //    audited tickets of the last hour, at every block, by 0.01. A Core update sets it: every node must run that
    //    Core before the time, an older one refuses the blocks.
    int64_t steady_target_from{0};
    // 0: a ticket counts over the time of the block that takes it. > 0: from this median time past of the parent on, over
    // the time it was computed in (SettledHundredths, 25 Dec 2026): no fall after a long wait.
    int64_t settled_target_from{0};
    // Where the search goes on (Robert and Alex, 23 Dec 2026: back to 1.48e20 without a new chain, and never into the
    // numbers from 1.51e20 up, searched by somebody else).
    // 0: ranges follow each other from the genesis origin.
    // > 0: the ranges from ticket_move_from up lie ticket_move_back widths below the genesis origin and there are
    //    ticket_move_back of them, so they end where the first tickets of the chain begin (TicketRangeStart). The
    //    number must be above every range the chain ever used: no past range moves, at any height.
    uint32_t ticket_move_from{0};
    uint32_t ticket_move_back{0};
    // From this carrier height on, no ticket is accepted on the ranges ticket_closed_first .. ticket_move_from - 1.
    // Those placed below it stay valid. A Core update sets it: every node must run that Core before the height.
    uint32_t ticket_closed_first{0};
    int32_t ticket_closed_from{0};
    // How many GPUs one identity mines with, all its computers together (Robert and Alex, 23 Dec 2026: four).
    // 0: no rule. > 0: a self reservation issued at this unix time or later must carry a card number of one of the
    //    four places (FourCardsAllow). The nodes keep one live ticket per number, so they count the GPUs; Core refuses
    //    every other number. A Core update sets it: every node must run that Core before the time.
    int64_t four_cards_from{0};
    // One target for all the gaps of a ticket: the one of the moment its card started (Alex, 24 Dec 2026).
    // 0: a Gold is judged with the target of its block, a rosette with the one of its audit; a gap between the two is
    //    never paid (13 gaps in the bench of 24 Dec 2026).
    // > 0: a report placed by a block whose parent's median time past is at least this unix time has its Golds and its
    //    rosettes judged with the target of its start (ticket_start_target.h), until each is paid. The header keeps the
    //    target of its block. A Core update sets it: every node must run that Core before the time.
    int64_t ticket_target_from{0};
    // How many blocks a mined coin waits before it can be spent (Alex, 25 Dec 2026: 36 instead of 100).
    // 0: COINBASE_MATURITY, always. > 0: from this median time past of the parent on, ShortCoinbaseMaturity, whatever the
    //    block that mined it. A Core update sets it: every node must run that Core before the time, an older one refuses
    //    the block that spends such a coin.
    int64_t short_maturity_from{0};

    constexpr bool SelfReservation() const
    {
        return tickets == GoldTicketRule::SelfReservation && self_window > 0;
    }
    constexpr bool operator==(const GoldChainRules&) const = default;
};

inline constexpr GoldChainRules GenesisIssuerGoldRules{};
inline constexpr uint32_t GoldSelfReservationWindow{400};
// How many free ranges a node lists for the draw when its audit ledger answers (node-local, not a validity rule).
// The draw is made among the 500 lowest ones nobody holds (self_reservations.py POOL): with 400 the engine had to ask
// a second question at every tip.
inline constexpr uint32_t GoldSelfDrawList{1000};
inline constexpr GoldChainRules SelfReservationGoldRules{
    GoldTicketRule::SelfReservation, GoldSelfReservationWindow, GoldAuditRule::DrawnRecentWork, OpenGoldAuditDraw};
// The reach of a self reservation above the highest Gold. A chain stops only if this many ranges in a row
// hold no Gold: with one Gold every R ranges the odds are exp(-reach/R) per Gold, nil up to R of a few thousand.
inline constexpr uint32_t GoldSelfReservationReach{65536};
// The issuer-free rules without their two stops: the range window follows the highest Gold, and the audit
// pay needs no signature. Tickets, reservations, audits and their draw are those of SelfReservationGoldRules.
inline constexpr GoldChainRules FrontierGoldRules{
    GoldTicketRule::SelfReservation, GoldSelfReservationWindow, GoldAuditRule::DrawnRecentWork, OpenGoldAuditDraw,
    GoldSelfReservationReach, true};
// FrontierGoldRules with every ticket report audited (report_audits_from), from the first claim of the chain.
inline constexpr GoldChainRules ReportAuditGoldRules{
    GoldTicketRule::SelfReservation, GoldSelfReservationWindow, GoldAuditRule::DrawnRecentWork, OpenGoldAuditDraw,
    GoldSelfReservationReach, true, 1};
// ReportAuditGoldRules with the audits paid once a week (Robert, 12 Nov 2026; Alex, 11 Dec 2026: with the reset).
// The hourly Gold target (six Golds an hour) from 11 Dec 2026 18:00 UTC, median time of the parent.
inline constexpr GoldChainRules WeeklyAuditGoldRules{
    GoldTicketRule::SelfReservation, GoldSelfReservationWindow, GoldAuditRule::DrawnRecentWork, OpenGoldAuditDraw,
    GoldSelfReservationReach, true, 1, 604800, 1797012000};  // hourly target from 11 Dec 2026 18:00 UTC (after block 2)

// WeeklyAuditGoldRules with at most one settled report per range and the audits that need no miner, both from
// block 1 (Alex, 16 Dec 2026: with the reset).
inline constexpr GoldChainRules AutonomousAuditGoldRules{[] {
    auto rules = WeeklyAuditGoldRules;
    rules.ticket_unique_from = 1;
    rules.autonomous_audits_from = 1;
    return rules;
}()};

// True when the hourly Gold target sets the target of a block on top of `parent_median_time`.
constexpr bool HourlyGoldTargetActive(const GoldChainRules& rules, int64_t parent_median_time)
{
    return rules.hourly_target_from > 0 && parent_median_time >= rules.hourly_target_from;
}

// True when a block on top of `parent_median_time` takes the steady target instead of the hourly one.
constexpr bool SteadyTargetActive(const GoldChainRules& rules, int64_t parent_median_time)
{
    return HourlyGoldTargetActive(rules, parent_median_time) && rules.steady_target_from > 0 &&
           parent_median_time >= rules.steady_target_from;
}
constexpr bool SettledTargetActive(const GoldChainRules& rules, int64_t parent_median_time)
{
    return SteadyTargetActive(rules, parent_median_time) && rules.settled_target_from > 0 &&
           parent_median_time >= rules.settled_target_from;
}

// True when a block on top of `parent_median_time` pays a gap once only, as a Gold or as a rosette. The steady target
// moves by hundredths, during a ticket too: a gap above the target of its ticket can lie below the one of its audit,
// where it is a rosette, and meet the target again later. Both payments have their fact, and each refuses the other.
// Not needed once the target of its start judges every gap of a ticket (ticket_target_from): a gap is then a Gold or a
// rosette for good.
constexpr bool OnePaymentPerGap(const GoldChainRules& rules, int64_t parent_median_time)
{
    return SteadyTargetActive(rules, parent_median_time) &&
           !(rules.ticket_target_from > 0 && parent_median_time >= rules.ticket_target_from);
}

// True when a report placed on top of `parent_median_time` is judged with the target of the start of its ticket.
constexpr bool TicketTargetActive(const GoldChainRules& rules, int64_t parent_median_time)
{
    return rules.ticket_target_from > 0 && parent_median_time >= rules.ticket_target_from;
}

// The blocks a mined coin waits before a block on top of `parent_median_time` may spend it.
inline constexpr int ShortCoinbaseMaturity{36};
constexpr int CoinbaseMaturity(const GoldChainRules& rules, int64_t parent_median_time)
{
    return rules.short_maturity_from > 0 && parent_median_time >= rules.short_maturity_from ? ShortCoinbaseMaturity : COINBASE_MATURITY;
}

// True when the hourly target of a block on top of `parent_median_time` is rounded to the nearest tenth.
constexpr bool HourlyTenthsActive(const GoldChainRules& rules, int64_t parent_median_time)
{
    return HourlyGoldTargetActive(rules, parent_median_time) && rules.hourly_tenths_from > 0 &&
           parent_median_time >= rules.hourly_tenths_from;
}

// True when an open audit may take a report of the batch of the block at claim_height, not only its Gold.
constexpr bool ReportAuditsActive(const GoldChainRules& rules, int32_t claim_height)
{
    return rules.report_audits_from > 0 && claim_height >= rules.report_audits_from;
}

// AutonomousAuditGoldRules whose audits open on the report's own block from CLAIM_ANCHOR_FROM (Alex, 16 Dec 2026).
inline constexpr int32_t ClaimAnchorFrom1b003fb5{9};
// ClaimAnchorGoldRules whose tickets may be audited before their block from PriorAnchorFrom1b003fb5 (Alex, 16 Dec
// 2026): the anchor is the tip the auditor read, at most PriorAnchorReach blocks below the ticket's block.
inline constexpr int32_t PriorAnchorFrom1b003fb5{12};
inline constexpr uint32_t PriorAnchorReach{6};
// The two hours of a ticket. Six blocks took from 8 minutes to 5 h 30 on 551f12d3.
inline constexpr int64_t PriorAnchorSeconds{7200};
inline constexpr GoldChainRules ClaimAnchorGoldRules{[] {
    auto rules = AutonomousAuditGoldRules;
    rules.claim_anchor_from = ClaimAnchorFrom1b003fb5;
    rules.prior_anchor_from = PriorAnchorFrom1b003fb5;
    rules.prior_anchor_reach = PriorAnchorReach;
    return rules;
}()};

// Gold Testnet 2026-12-17 (Alex, restarted from Beta 116): the audits of a finished ticket are available at once,
// to any miner, from block 1. Grey while searched, orange when finished, violet when taken, blue when answered,
// green in a block.
// The rosettes of the tickets audited without a Gold are paid from TicketRosettesFrom551f12d3 on (Robert, 17 Dec 2026).
// 0: not delivered yet, the chain keeps its rules bit for bit. The delivery sets the height here and in
// src/engine/gold/gold_chain_rules.py (TICKET_ROSETTES_FROM_551F12D3), far enough ahead for every node to update first.
inline constexpr int32_t TicketRosettesFrom551f12d3{668};
// The hourly target by tenths again (Alex, 18 Dec 2026) for every block whose parent's median time past is at least
// 18 Dec 2026 20:00 UTC (21:00 in Paris): the testers have an hour to update Beta 134. Also in
// src/engine/gold/gold_chain_rules.py (HOURLY_TENTHS_FROM_551F12D3).
inline constexpr int64_t HourlyTenthsFrom551f12d3{1797624000};
// The steady target (gold_steady_target.h) from 24 Dec 2026 14:00 UTC (15:00 in Paris), median time of the parent
// (Alex, 24 Dec 2026: six Golds an hour, Robert's count). Core alone holds it: a node tells its targets to its miners.
inline constexpr int64_t SteadyTargetFrom551f12d3{1798120800};
// Each ticket counted over the time it was computed in, from 28 Dec 2026 14:00 UTC (15:00 in Paris), median time of the
// parent (Alex, 27 Dec 2026: in Beta 152). Core alone holds it: a node tells its targets to its miners.
inline constexpr int64_t SettledTargetFrom551f12d3{1798466400};
// Every miner audits every miner (Alex, 20 Dec 2026), from this claim height on 551f12d3. 0: not delivered yet, the
// chain keeps its rules bit for bit. The delivery sets the height here, ahead of the tip.
inline constexpr int32_t FreeAuditorsFrom551f12d3{668};
// Audits judged on the median times of the two blocks, no longer on their distance (Alex, 23 Dec 2026). 0: not
// delivered yet, the chain keeps its rules bit for bit. The delivery sets the height here and in
// src/engine/gold/gold_chain_rules.py (TIMED_PRIOR_ANCHOR_FROM_551F12D3), far enough ahead for every node to update.
inline constexpr int32_t TimedPriorAnchorFrom551f12d3{967};
// Tickets signed from this time on last two hours (Alex, 23 Dec 2026). Core checks no reservation's length, it only shows
// it (getpgnwork). 0: not delivered yet. The same time as TWO_HOURS_FROM in src/engine/gold/gold_chain_rules.py.
inline constexpr int64_t TwoHoursFrom551f12d3{1798110000};
// Four GPUs for one identity (GoldChainRules::four_cards_from). 0: not delivered yet, the chain keeps its rules bit for
// bit. The same time as FOUR_CARDS_FROM in src/engine/gold/self_reservations.py and in src/app/horizon_card_workers.h.
inline constexpr int64_t FourCardsFrom551f12d3{1798110000};
// The target of the start of a ticket judges all its gaps. 0: not delivered yet, the chain keeps its rules bit for bit.
// The delivery sets the time here only: a node tells it to its miners (getpgngoldticketplan).
inline constexpr int64_t TicketTargetFrom551f12d3{1798110000};
// 36 confirmations instead of 100 before a mined coin is spent, from 31 Dec 2026, 11:00 UTC. 0 keeps the rules bit for
// bit. The delivery sets the time here and in src/engine/gold/gold_chain_rules.py (SHORT_MATURITY_FROM), for the
// wallets without a node; the others read it from theirs (getbalances, reward_confirmations).
inline constexpr int64_t ShortMaturityFrom551f12d3{1798714800};
constexpr int64_t ReservedSeconds(std::string_view genesis, int64_t start)
{
    return TwoHoursFrom551f12d3 > 0 && start >= TwoHoursFrom551f12d3 &&
           genesis == "551f12d3bf09cd5a48522b80be1846b2df42713422ef93602ceaf86aaa7437bd" ? 7200 : 3600;
}
// When a self reservation was issued: it carries its end only (reserved_seconds_until in gold_chain_rules.py). One hour
// signed before the change to two hours ends less than an hour after it.
constexpr uint64_t ReservationIssued(uint64_t deadline, int64_t two_hours_from)
{
    const uint64_t length = two_hours_from > 0 && deadline >= uint64_t(two_hours_from) + 3600 ? 7200 : 3600;
    return deadline > length ? deadline - length : 0;
}
// The low six bits of the first generation byte are the card number: a place, and 32 above it for the next ticket of the
// same card. True when the rule does not hold yet for this reservation, or when it names one of the four places.
constexpr bool FourCardsAllow(const GoldChainRules& rules, uint64_t deadline, unsigned char first_generation_byte,
    int64_t two_hours_from = TwoHoursFrom551f12d3)
{
    return rules.four_cards_from <= 0 || ReservationIssued(deadline, two_hours_from) < uint64_t(rules.four_cards_from) ||
           (first_generation_byte & 31) < 4;
}
// The move to 1.48e20 (Robert and Alex, 23 Dec 2026). Range 5000 starts at 1.48e20 and range 12999 ends at 1.50e20,
// where the chain began; at block 941 no range above 4093 was ever used. Ranges 4000 to 4999 (1.51e20 and up) are
// closed from the height below. Same values in src/engine/gold/gold_chain_rules.py (TICKET_..._551F12D3).
inline constexpr uint32_t TicketMoveFrom551f12d3{5000};
inline constexpr uint32_t TicketMoveBack551f12d3{8000};
inline constexpr uint32_t TicketClosedFirst551f12d3{4000};
inline constexpr int32_t TicketClosedFrom551f12d3{967};
inline constexpr GoldChainRules ColourGoldRules{[] {
    auto rules = AutonomousAuditGoldRules;
    rules.claim_anchor_from = 1;
    rules.prior_anchor_from = 1;
    rules.prior_anchor_reach = PriorAnchorReach;
    rules.ticket_rosettes_from = TicketRosettesFrom551f12d3;
    rules.hourly_tenths_from = HourlyTenthsFrom551f12d3;
    rules.steady_target_from = SteadyTargetFrom551f12d3;
    rules.settled_target_from = SettledTargetFrom551f12d3;
    rules.timed_prior_anchor_from = TimedPriorAnchorFrom551f12d3;
    rules.draw.free_from_height = FreeAuditorsFrom551f12d3;
    rules.ticket_move_from = TicketMoveFrom551f12d3;
    rules.ticket_move_back = TicketMoveBack551f12d3;
    rules.ticket_closed_first = TicketClosedFirst551f12d3;
    rules.ticket_closed_from = TicketClosedFrom551f12d3;
    rules.four_cards_from = FourCardsFrom551f12d3;
    rules.ticket_target_from = TicketTargetFrom551f12d3;
    rules.short_maturity_from = ShortMaturityFrom551f12d3;
    return rules;
}()};

// True when a block at `carrier_height` may place a ticket on `range`: always on a chain whose search never moved,
// else outside the closed ranges and never past the end of the moved search.
constexpr bool TicketRangeOpen(const GoldChainRules& rules, uint64_t range, int32_t carrier_height)
{
    if (!rules.ticket_move_from) return true;
    if (range >= rules.ticket_move_from) return range - rules.ticket_move_from < rules.ticket_move_back;
    return range < rules.ticket_closed_first || rules.ticket_closed_from <= 0 || carrier_height < rules.ticket_closed_from;
}

// True when a block at carrier_height settles at most one ticket report per range.
constexpr bool UniqueTicketsActive(const GoldChainRules& rules, int32_t carrier_height)
{
    return rules.ticket_unique_from > 0 && carrier_height >= rules.ticket_unique_from;
}

// True when a Gold block at carrier_height may carry the rosettes of a ticket audited without a Gold.
constexpr bool TicketRosettesActive(const GoldChainRules& rules, int32_t carrier_height)
{
    return rules.ticket_rosettes_from > 0 && carrier_height >= rules.ticket_rosettes_from &&
           UniqueTicketsActive(rules, carrier_height);
}

// True when reports included at claim_height carry their audit deposits: nobody needs their owner afterwards.
constexpr bool AutonomousAuditsActive(const GoldChainRules& rules, int32_t claim_height)
{
    return rules.SelfReservation() && rules.audits == GoldAuditRule::DrawnRecentWork &&
           ReportAuditsActive(rules, claim_height) && rules.autonomous_audits_from > 0 &&
           claim_height >= rules.autonomous_audits_from;
}

// True when an audit anchored on a block at `anchor_height` may read the report of that same block.
constexpr bool ClaimAnchorActive(const GoldChainRules& rules, int32_t anchor_height)
{
    return rules.claim_anchor_from > 0 && anchor_height >= rules.claim_anchor_from;
}

// True when a ticket placed at `claim_height` may be audited on the earlier block at `anchor_height`. The two times are
// the header times (CBlockIndex::GetBlockTime) of the block before the ticket's and of the anchor, read only from
// timed_prior_anchor_from on.
constexpr bool PriorAnchorAllowed(const GoldChainRules& rules, int32_t claim_height, int32_t anchor_height,
                                  int64_t parent_time, int64_t anchor_time)
{
    if (rules.prior_anchor_from <= 0 || claim_height < rules.prior_anchor_from || anchor_height < 1 ||
        anchor_height >= claim_height) return false;
    if (rules.timed_prior_anchor_from > 0 && claim_height >= rules.timed_prior_anchor_from)
        return parent_time - anchor_time <= PriorAnchorSeconds;
    return uint32_t(claim_height - anchor_height) <= rules.prior_anchor_reach;
}

// True when a block at `block_height` may carry an autonomous audit receipt. Its earliest claim is the block before it
// once audits open on the claim block itself (ClaimAnchorActive: 551f12d3 from block 1), else two blocks before (the
// beacon block in between). ConnectBlockImpl checks the actual claim height of each receipt.
constexpr bool AutonomousReceiptPossible(const GoldChainRules& rules, int32_t block_height)
{
    return AutonomousAuditsActive(rules, ClaimAnchorActive(rules, block_height - 1) ? block_height - 1 : block_height - 2);
}

// The anchor an audit of a report claimed at `claim_height` opens on: the claim block itself, or the block after it.
constexpr int32_t AuditAnchorHeight(const GoldChainRules& rules, int32_t claim_height)
{
    return ClaimAnchorActive(rules, claim_height) ? claim_height : claim_height + 1;
}

struct GoldChainRuleEntry {
    std::string_view genesis;
    GoldChainRules rules;
};

// Every genesis that ever ran keeps its issuer rules. They are listed so that a
// test can prove it and so that the next genesis is added here, not in a new
// hard-coded comparison elsewhere.
inline constexpr std::array GoldChainRuleTable{
    GoldChainRuleEntry{"0ccd1f2349ed75f9cf4d0279871a204e107683e5baa1dd6641c4e6f08a25a17d", GenesisIssuerGoldRules},
    GoldChainRuleEntry{"7c588b74c90e113ed32fcbe2f0ad9407e3b1d90ebe67b421cce2b35c2948e21f", GenesisIssuerGoldRules},
    GoldChainRuleEntry{"2f1be60321fada24bfbdfb47a53569c427cf96b18deac635165114ec74233b60", GenesisIssuerGoldRules},
    GoldChainRuleEntry{"710b38654faa9f45a759ef589e818839dcc775ceebe16f7830a306ed6f8fd314", GenesisIssuerGoldRules},
    GoldChainRuleEntry{"6946ce3f375015d9d46be327f5039a1fd80f40a7bf0cc8c167d309232a2f66da", GenesisIssuerGoldRules},
    GoldChainRuleEntry{"2a3185e952adac47d6b3859f89ebf5972bfa12ff62a5944f1d61659e2ae1d62b", GenesisIssuerGoldRules},
    GoldChainRuleEntry{"42cb3b161536136ae224564dbbf02f760c8f79866f7bf4da5e28c7db338b0dbc", GenesisIssuerGoldRules},
    GoldChainRuleEntry{"7fb1c946a860bba3202a2ff1624bc13eb957d6221a73b168dd216cd2ccdb870b", GenesisIssuerGoldRules},
    // Gold Testnet 2026-12-08 "sans emetteur" (Beta 71): the first issuer-free chain.
    GoldChainRuleEntry{"1042aed3beff69a19b9aad347c404fb6a3ce7517b69df7f3a7ea67c1369254c5", SelfReservationGoldRules},
    // Gold Testnet 2026-12-10 "audits payes": the issuer-free chain without its two stops (FrontierGoldRules).
    GoldChainRuleEntry{"27fef3c54116e76f87e0060df9af1cab3126dfba47673e173e89176feabfa5d2", FrontierGoldRules},
    // Gold Testnet 2026-12-10 "tous les tickets audites" (Beta 85, Alex): the frontier rules, and every ticket
    // report of a block's batch is audited, not only its Gold (ReportAuditGoldRules).
    GoldChainRuleEntry{"093328ec9407c5dcc8ded42988d83b83e9bb20310c7bb9ede44045299e1ef0d5", ReportAuditGoldRules},
    // Gold Testnet 2026-12-11 "audits hebdomadaires cible horaire" (Alex, 11 Dec 2026: reset): every ticket audited,
    // the audits paid once a week (Monday 00:00 UTC); the hourly Gold target not active yet (WeeklyAuditGoldRules).
    GoldChainRuleEntry{"61589578f155ffb8dd337592e76a11519a726e7154845296afd6a4e18180b37c", WeeklyAuditGoldRules},
    // Gold Testnet 2026-12-16 (Alex, reset): one settled report per range, audits without the miner, from block 1;
    // the audits open on the report's own block from ClaimAnchorFrom1b003fb5 (Alex, 16 Dec 2026).
    GoldChainRuleEntry{"1b003fb550073a25d2f0ad9d7d4c372097be09f91073b7486c51d917d7b2c4f3", ClaimAnchorGoldRules},
    // Gold Testnet 2026-12-17 (Alex, restarted from Beta 116): the audits of a finished ticket at once (ColourGoldRules).
    GoldChainRuleEntry{"551f12d3bf09cd5a48522b80be1846b2df42713422ef93602ceaf86aaa7437bd", ColourGoldRules},
};

inline GoldChainRules GoldChainRulesFor(const uint256& chain)
{
    // Asked many times for each block: the text of the table is read once.
    static const auto chains = [] {
        std::array<std::optional<uint256>, std::size(GoldChainRuleTable)> read;
        for (size_t index = 0; index < read.size(); ++index) read[index] = uint256::FromHex(GoldChainRuleTable[index].genesis);
        return read;
    }();
    for (size_t index = 0; index < chains.size(); ++index) {
        if (chains[index] == chain) return GoldChainRuleTable[index].rules;
    }
    return GenesisIssuerGoldRules;
}

} // namespace pgn::core
