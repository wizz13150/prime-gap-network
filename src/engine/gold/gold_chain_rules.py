"""Gold ticket and audit rules per genesis: the engine mirror of Core pgn/gold_chain_rules.h.

A genesis that is not listed keeps the genesis issuer rules, exactly as before.
The next genesis is added here and in the Core table together; a test pins both.
"""

from dataclasses import dataclass, replace

from ticket_intent import _id, _tagged_hash

GENESIS_ISSUERS = "genesis_issuers"
SELF_RESERVATION = "self_reservation"
DRAWN_RECENT_WORK = "drawn_recent_work"


# The auditor draw of DRAWN_RECENT_WORK, same names and values as Core: the only
# place to retune it (window start, widening per block, ceiling, blocks of recent
# work, bootstrap author count).
AUDIT_WORK_BLOCKS = 288
AUDIT_DRAW_START = 2
AUDIT_DRAW_STEP = 2
AUDIT_DRAW_LIMIT = 16
AUDIT_BOOTSTRAP_AUTHORS = 8


@dataclass(frozen=True)
class GoldAuditDrawRules:
    work_blocks: int = 0
    start: int = 0
    step: int = 0
    limit: int = 0
    bootstrap_authors: int = 0

    def window(self, blocks_after_beacon):
        """Ranks an answer may hold in the block blocks_after_beacon after the beacon (Core GoldAuditDrawWindow)."""
        if type(blocks_after_beacon) is not int or blocks_after_beacon < 0:
            raise ValueError("Expected a block count after the beacon")
        return min(self.start + self.step * blocks_after_beacon, self.limit)


OPEN_AUDIT_DRAW = GoldAuditDrawRules(AUDIT_WORK_BLOCKS, AUDIT_DRAW_START, AUDIT_DRAW_STEP, AUDIT_DRAW_LIMIT,
                                     AUDIT_BOOTSTRAP_AUTHORS)


@dataclass(frozen=True)
class GoldChainRules:
    tickets: str = GENESIS_ISSUERS
    self_window: int = 0
    audits: str = GENESIS_ISSUERS
    draw: GoldAuditDrawRules = GoldAuditDrawRules()
    # Core self_reach. 0: a range is among the self_window lowest free ranges. > 0: any free range at
    # most self_reach above the highest range a Gold closed (the window follows the highest Gold).
    self_reach: int = 0
    # Core ledger_audit_pay. False: the audit pay is signed by the actors of the genesis ticket plan.
    # True: Core computes it alone from the audits the Gold blocks carry; no node signs or votes.
    ledger_audit_pay: bool = False
    # Core report_audits_from. 0: an open audit takes only the block's Gold. > 0: from this claim height,
    # every report of the block's report batch is audited, and a batch leaf names its report's owner.
    report_audits_from: int = 0
    audit_pay_seconds: int = 0
    hourly_target_from: int = 0
    autonomous_audits_from: int = 0  # Zero keeps all existing networks on their original receipt.

    # Permission is judged at the height carrying the receipt, never by counting live peers.
    universal_auditors_from: int = 0

    # Core ticket_unique_from. 0: never. > 0: from this carrier height a block settles one ticket report per range
    # at most. Only then may a report a block carries, but nobody settled, go back to the draw at its signed hour:
    # without the chain rule both reports would be audited and paid.
    ticket_unique_from: int = 0

    # Core claim_anchor_from. 0: the audit of a report opens on the beacon, the block after the report's block
    # (8 Dec 2026, never decided by Alex). > 0: from this claim height the audit opens on the report's own block,
    # and its two answers may enter the very next block (Alex, 16 Dec 2026).
    claim_anchor_from: int = 0

    # Core prior_anchor_from / prior_anchor_reach (Alex, 16 Dec 2026: "les audits deviennent affectables dès que la
    # ligne est orange"). > 0: a report placed at this height or above may be audited on the tip its auditor read
    # before the report was in any block, at most prior_anchor_reach blocks below the report's block.
    prior_anchor_from: int = 0
    prior_anchor_reach: int = 0
    # Core timed_prior_anchor_from (Alex, 23 Dec 2026: "on va parler en temps, on ne parle plus en bloc"). 0: never.
    # > 0: a report placed at this height or above may be audited on any earlier block whose header time is at most
    # PRIOR_ANCHOR_SECONDS before that of its block's parent, however many blocks lie between them. The parent: its
    # time is known before the block, a slow block never ages the audits taken on the tip before it, and the parent
    # itself is always allowed. The header time, not the median time past, which is the time of five blocks earlier:
    # on 551f12d3 it refused 1012 audits surely younger than two hours, the header time none. Core lets a miner move
    # the time of its block by 15 seconds at most (MAX_FUTURE_BLOCK_TIME, and never 15 s before its parent's).
    timed_prior_anchor_from: int = 0
    # Core ticket_target_from and gold_ticket_target.h (Robert, 23 Dec 2026: "ce que le mineur voit dans sa range est
    # ce qui lui est payé"). 0: never. > 0: a ticket whose report enters the chain at this height or above keeps the
    # Gold target of its start, for its Gold and for every colour of rosette, whatever the blocks ask since.
    ticket_target_from: int = 0

    # Core ticket_rosettes_from (Robert, 17 Dec 2026: "aucune ne doit se perdre"). 0: a Gold carries only the rosettes
    # of reports that won a Gold. > 0: from this carrier height it also carries those of the tickets audited without one.
    ticket_rosettes_from: int = 0

    # Core hourly_tenths_from (Alex, 18 Dec 2026). 0: the hourly target falls to the half merit below (5ac85df7).
    # > 0: for a parent whose median time past is at least this, M = max(27.5, 24 + ln(30 x H) / ln 3) rounded to
    # 0.1 as in f776000, H the audited rate in T positions/s. The engine never computes it: it reads it from Core.
    hourly_tenths_from: int = 0

    # Core steady_target_from (21 Dec 2026). 0: the hourly rule. > 0: from this parent median time past on, the target
    # follows the audited tickets of the last hours at every block, checked by the Golds. The engine reads it from Core.
    steady_target_from: int = 0

    def one_payment_per_gap(self, parent_median_time):
        """Core OnePaymentPerGap: a gap is paid once only, as a Gold or as a rosette."""
        return (type(parent_median_time) is int and 0 < self.steady_target_from <= parent_median_time
                and 0 < self.hourly_target_from <= parent_median_time)

    # Core ticket_move_from / ticket_move_back / ticket_closed_first / ticket_closed_from (Robert and Alex, 23 Dec
    # 2026: back to 1.48e20 on the same chain). The ranges from ticket_move_from up lie ticket_move_back widths below
    # the genesis origin; those from ticket_closed_first to ticket_move_from - 1 take no ticket any more.
    ticket_move_from: int = 0
    ticket_move_back: int = 0
    ticket_closed_first: int = 0
    ticket_closed_from: int = 0

    def ticket_number(self, physical):
        """The 1-based number every screen shows for a range of the chain (0-based).

        It follows the place: start = range_origin + (number - 1) x ticket_width, range_origin as Core gives it."""
        if type(physical) is not int or physical < 0:
            raise ValueError("Expected a range index")
        if self.ticket_move_from and physical >= self.ticket_move_from:
            return physical - self.ticket_move_from + 1
        return physical + self.ticket_move_back + 1

    def ticket_range(self, number):
        """The range of the chain a shown ticket number stands for: the inverse of ticket_number."""
        if type(number) is not int or number < 1:
            raise ValueError("Expected a ticket number")
        if number <= self.ticket_move_back:
            return self.ticket_move_from + number - 1
        return number - self.ticket_move_back - 1

    def ticket_rosettes_active(self, carrier_height):
        """Core TicketRosettesActive."""
        return (type(carrier_height) is int and 0 < self.ticket_rosettes_from <= carrier_height
                and self.unique_tickets_active(carrier_height))

    def prior_anchor_open(self, next_height):
        """A report finished now, placed at next_height at the earliest, may be audited before its block."""
        return type(next_height) is int and 0 < self.prior_anchor_from <= next_height

    def ticket_target_active(self, placed_height):
        """Core TicketTargetActive: whether a report that enters the chain at this height fixes its ticket's target."""
        return type(placed_height) is int and 0 < self.ticket_target_from <= placed_height

    def prior_anchor_timed(self, claim_height):
        """Whether a report placed at claim_height is judged on the header times of two blocks."""
        return type(claim_height) is int and 0 < self.timed_prior_anchor_from <= claim_height

    def prior_anchor_allowed(self, claim_height, anchor_height, parent_time=None, anchor_time=None):
        """Core PriorAnchorAllowed. The header times of the block before the report's and of the anchor are read only
        when prior_anchor_timed; None when one of them is not known, which only the caller can settle."""
        if type(claim_height) is not int or type(anchor_height) is not int:
            return False
        if not (0 < self.prior_anchor_from <= claim_height and 1 <= anchor_height < claim_height):
            return False
        if not self.prior_anchor_timed(claim_height):
            return claim_height - anchor_height <= self.prior_anchor_reach
        if type(parent_time) is not int or type(anchor_time) is not int:
            return None
        return parent_time - anchor_time <= PRIOR_ANCHOR_SECONDS

    def claim_anchor_active(self, anchor_height):
        """Core ClaimAnchorActive."""
        return type(anchor_height) is int and 0 < self.claim_anchor_from <= anchor_height

    def audit_anchor_height(self, claim_height):
        """Core AuditAnchorHeight: the block whose hash draws the audit of a report claimed at claim_height."""
        return claim_height if self.claim_anchor_active(claim_height) else claim_height + 1

    def unique_tickets_active(self, carrier_height):
        """Core UniqueTicketsActive."""
        return (self.report_audits_from > 0 and type(carrier_height) is int
                and 0 < self.ticket_unique_from <= carrier_height)

    def universal_auditors_active(self, receipt_height):
        return (self.open_audits and type(receipt_height) is int and
                0 < self.universal_auditors_from <= receipt_height)

    def autonomous_audits_active(self, claim_height):
        """Version by inclusion, including when a later block carries the receipt."""
        return (self.open_audits and self.reports_audited(claim_height)
                and 0 < self.autonomous_audits_from <= claim_height)

    def reports_audited(self, claim_height):
        """Core ReportAuditsActive: the batch of a block at claim_height audits every report."""
        return self.report_audits_from > 0 and type(claim_height) is int and claim_height >= self.report_audits_from

    @property
    def self_reservation(self):
        return self.tickets == SELF_RESERVATION and self.self_window > 0

    @property
    def open_audits(self):
        """Core OpenGoldAudits: auditors drawn among recent work, no enrolled challenger."""
        return self.self_reservation and self.audits == DRAWN_RECENT_WORK


GENESIS_ISSUER_RULES = GoldChainRules()
SELF_RESERVATION_WINDOW = 400
SELF_RESERVATION_RULES = GoldChainRules(SELF_RESERVATION, SELF_RESERVATION_WINDOW, DRAWN_RECENT_WORK, OPEN_AUDIT_DRAW)
SELF_RESERVATION_REACH = 65536
# The issuer-free rules without their two stops (Core FrontierGoldRules).
FRONTIER_RULES = GoldChainRules(SELF_RESERVATION, SELF_RESERVATION_WINDOW, DRAWN_RECENT_WORK, OPEN_AUDIT_DRAW,
                                SELF_RESERVATION_REACH, True)
# Every ticket audited (Alex, 10 Dec 2026): the frontier rules, every report of a batch audited from the first
# claim (Core ReportAuditGoldRules).
REPORT_AUDIT_RULES = GoldChainRules(SELF_RESERVATION, SELF_RESERVATION_WINDOW, DRAWN_RECENT_WORK, OPEN_AUDIT_DRAW,
                                    SELF_RESERVATION_REACH, True, 1)
# REPORT_AUDIT_RULES with the audits paid once a week and the hourly target from 11 Dec 2026 18:00 UTC (Core WeeklyAuditGoldRules).
WEEKLY_AUDIT_RULES = GoldChainRules(SELF_RESERVATION, SELF_RESERVATION_WINDOW, DRAWN_RECENT_WORK, OPEN_AUDIT_DRAW,
                                    SELF_RESERVATION_REACH, True, 1, 604800, 1797012000)
# WEEKLY_AUDIT_RULES with one settled report per range and the audits without the miner, from block 1 (Alex, 16 Dec 2026;
# Core AutonomousAuditGoldRules).
AUTONOMOUS_AUDIT_RULES = replace(WEEKLY_AUDIT_RULES, ticket_unique_from=1, autonomous_audits_from=1)
# AUTONOMOUS_AUDIT_RULES whose audits open on the report's own block (Core ClaimAnchorGoldRules, Alex 16 Dec 2026).
CLAIM_ANCHOR_FROM_1B003FB5 = 9  # Core ClaimAnchorFrom1b003fb5: the same height
PRIOR_ANCHOR_FROM_1B003FB5 = 12  # Core PriorAnchorFrom1b003fb5
PRIOR_ANCHOR_REACH = 6  # Core PriorAnchorReach
# Core PriorAnchorSeconds: the two hours of a ticket. Six blocks took from 8 minutes to 5 h 30 on 551f12d3.
PRIOR_ANCHOR_SECONDS = 7200
CLAIM_ANCHOR_RULES = replace(AUTONOMOUS_AUDIT_RULES, claim_anchor_from=CLAIM_ANCHOR_FROM_1B003FB5,
                             prior_anchor_from=PRIOR_ANCHOR_FROM_1B003FB5, prior_anchor_reach=PRIOR_ANCHOR_REACH)
# Core TicketRosettesFrom551f12d3: the same height. 0: not delivered yet, nothing changes. The delivery sets both.
TICKET_ROSETTES_FROM_551F12D3 = 668
# Core HourlyTenthsFrom551f12d3: the same parent median time past, 18 Dec 2026 20:00 UTC (21:00 in Paris).
HOURLY_TENTHS_FROM_551F12D3 = 1797624000
# Core SteadyTargetFrom551f12d3: the same time. 0: not decided yet, nothing changes. The delivery sets both.
STEADY_TARGET_FROM_551F12D3 = 0
# Core TimedPriorAnchorFrom551f12d3: the same height. 0: not delivered yet, nothing changes. The delivery sets both.
TIMED_PRIOR_ANCHOR_FROM_551F12D3 = 0
# Core TicketTargetFrom551f12d3: the same height. 0: not delivered yet, nothing changes. The delivery sets both.
TICKET_TARGET_FROM_551F12D3 = 0
# Core TicketMoveFrom551f12d3 and the three constants after it: the same values.
TICKET_MOVE_FROM_551F12D3 = 5000
TICKET_MOVE_BACK_551F12D3 = 8000
TICKET_CLOSED_FIRST_551F12D3 = 4000
TICKET_CLOSED_FROM_551F12D3 = 943
# Core ColourGoldRules (Alex, 17 Dec 2026): the audits of a finished ticket at once, from block 1.
COLOUR_RULES = replace(AUTONOMOUS_AUDIT_RULES, claim_anchor_from=1, prior_anchor_from=1,
                       prior_anchor_reach=PRIOR_ANCHOR_REACH, ticket_rosettes_from=TICKET_ROSETTES_FROM_551F12D3,
                       hourly_tenths_from=HOURLY_TENTHS_FROM_551F12D3,
                       steady_target_from=STEADY_TARGET_FROM_551F12D3,
                       timed_prior_anchor_from=TIMED_PRIOR_ANCHOR_FROM_551F12D3,
                       ticket_target_from=TICKET_TARGET_FROM_551F12D3,
                       ticket_move_from=TICKET_MOVE_FROM_551F12D3, ticket_move_back=TICKET_MOVE_BACK_551F12D3,
                       ticket_closed_first=TICKET_CLOSED_FIRST_551F12D3,
                       ticket_closed_from=TICKET_CLOSED_FROM_551F12D3)

# Same order and values as GoldChainRuleTable in Core.
RULE_TABLE = (
    ("0ccd1f2349ed75f9cf4d0279871a204e107683e5baa1dd6641c4e6f08a25a17d", GENESIS_ISSUER_RULES),
    ("7c588b74c90e113ed32fcbe2f0ad9407e3b1d90ebe67b421cce2b35c2948e21f", GENESIS_ISSUER_RULES),
    ("2f1be60321fada24bfbdfb47a53569c427cf96b18deac635165114ec74233b60", GENESIS_ISSUER_RULES),
    ("710b38654faa9f45a759ef589e818839dcc775ceebe16f7830a306ed6f8fd314", GENESIS_ISSUER_RULES),
    ("6946ce3f375015d9d46be327f5039a1fd80f40a7bf0cc8c167d309232a2f66da", GENESIS_ISSUER_RULES),
    ("2a3185e952adac47d6b3859f89ebf5972bfa12ff62a5944f1d61659e2ae1d62b", GENESIS_ISSUER_RULES),
    ("42cb3b161536136ae224564dbbf02f760c8f79866f7bf4da5e28c7db338b0dbc", GENESIS_ISSUER_RULES),
    ("7fb1c946a860bba3202a2ff1624bc13eb957d6221a73b168dd216cd2ccdb870b", GENESIS_ISSUER_RULES),
    # Gold Testnet 2026-12-08 "sans emetteur" (Beta 71): the first issuer-free chain.
    ("1042aed3beff69a19b9aad347c404fb6a3ce7517b69df7f3a7ea67c1369254c5", SELF_RESERVATION_RULES),
    # Gold Testnet 2026-12-10 "audits payes": the window follows the highest Gold, Core pays the audits alone.
    ("27fef3c54116e76f87e0060df9af1cab3126dfba47673e173e89176feabfa5d2", FRONTIER_RULES),
    # Gold Testnet 2026-12-10 "tous les tickets audites" (Beta 85, Alex): every ticket report of a batch audited.
    ("093328ec9407c5dcc8ded42988d83b83e9bb20310c7bb9ede44045299e1ef0d5", REPORT_AUDIT_RULES),
    # Gold Testnet 2026-12-11 "audits hebdomadaires cible horaire" (Alex, reset): weekly audit pay.
    ("61589578f155ffb8dd337592e76a11519a726e7154845296afd6a4e18180b37c", WEEKLY_AUDIT_RULES),
    # Gold Testnet 2026-12-16 (Alex, reset): one settled report per range, audits without the miner, from block 1.
    # The audits open on the report's own block from CLAIM_ANCHOR_FROM_1B003FB5 (Alex, 16 Dec 2026).
    ("1b003fb550073a25d2f0ad9d7d4c372097be09f91073b7486c51d917d7b2c4f3", CLAIM_ANCHOR_RULES),
    # Gold Testnet 2026-12-17 (Alex, restarted from Beta 116): the audits of a finished ticket at once, from block 1.
    ("551f12d3bf09cd5a48522b80be1846b2df42713422ef93602ceaf86aaa7437bd", COLOUR_RULES),
)


# How long a reserved ticket, and an audit whose search began, stays reserved. The end is fixed as it starts and nothing
# moves it. Two hours (Alex, 23 Dec 2026) for what starts at this signed time or later, one hour for what started
# before. 0: not delivered yet, one hour for all. Core TwoHoursFrom551f12d3 and ticket_lease.h (Horizon): the same time.
ONE_HOUR, TWO_HOURS = 3600, 7200
TWO_HOURS_FROM = {"551f12d3bf09cd5a48522b80be1846b2df42713422ef93602ceaf86aaa7437bd": 0}


def reserved_seconds(genesis, start):
    """How long what starts at this second stays reserved."""
    return TWO_HOURS if 0 < TWO_HOURS_FROM.get(genesis, 0) <= start else ONE_HOUR


def reserved_seconds_until(genesis, end):
    """The same for a signed reservation, which carries its end only. One hour signed before the change ends less than an
    hour after it. A later end is read as two hours: one hour signed by an older Horizon after the change then looks
    issued an hour ago, and every full node refuses it as backdated."""
    change = TWO_HOURS_FROM.get(genesis, 0)
    return TWO_HOURS if change and end >= change + ONE_HOUR else ONE_HOUR


def ticket_target_rows(rows):
    """Whether these are the rows of getpgnstate gold_ticket_targets: [header time, numerator, denominator], the oldest
    first, each later than the one before."""
    return (type(rows) is list and 0 < len(rows) <= 512
            and all(type(row) is list and len(row) == 3 and type(row[0]) is int and row[0] > 0
                    and all(type(part) is str and part.isascii() and part.isdigit() and len(part) <= 80
                            and int(part) > 0 for part in row[1:]) for row in rows)
            and all(before[0] < after[0] for before, after in zip(rows, rows[1:])))


def ticket_target(genesis, deadline, rows):
    """Core GoldTicketStart read on the rows of getpgnstate gold_ticket_targets ([header time, numerator, denominator],
    oldest first, the tip last): the exact Gold target (numerator, denominator) of the ticket that ends at this signed
    deadline. None when the rows do not reach its start: only the node can tell then."""
    if not rows:
        return None
    if deadline < rows[-1][0]:  # Already over at the tip: judged on the tip, as before the rule.
        return rows[-1][1], rows[-1][2]
    start, kept = deadline - reserved_seconds_until(genesis, deadline), None
    for time, numerator, denominator in rows:
        if time > start:
            break
        kept = numerator, denominator
    return kept


def rules_for(genesis):
    for listed, rules in RULE_TABLE:
        if genesis == listed:
            return rules
    return GENESIS_ISSUER_RULES


def open_audit_seed(genesis, beacon, request, report):
    """Core GoldOpenAuditSeed: the samples of an audit on an issuer-free chain.

    The beacon is the block right after the claim block; neither the challenger
    nor the miner chooses it."""
    return _tagged_hash("PGN/GOLD/OPEN-AUDIT-SEED/1", _id(genesis) + _id(beacon) + _id(request) + _id(report))
