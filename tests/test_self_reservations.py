"""Plan 81, step 3: issuer-free Gold tickets, engine side.

1. The rule table keeps every old genesis on the issuer rules (mirror of Core).
2. The signed message is the one Core verifies (pinned to the Core unit test values).
3. A node reserves for itself: same piece and same hour E until E, then a new draw.
4. Two nodes on one range: the same winner everywhere, whatever the arrival order.
5. The hour cannot be moved, an owner holds one range, no backdating, no forgery.
6. The draw is equal-chance over the pool and skips the live reservations of others.
7. OpenTicketAssignments: on an old genesis nothing changes; on an issuer-free one
   the node's own identity signs for itself without being in any issuer list.
"""
from base64 import b64encode
from collections import Counter
from hashlib import sha256
import os
from dataclasses import replace
from pathlib import Path
import random
import sys
import tempfile
import unittest

sys.dont_write_bytecode = True
SOURCE = Path(__file__).resolve().parent.parent
sys.path[:0] = [str(SOURCE / "src/engine/gold"), str(SOURCE / "src/engine/runtime_host"), str(SOURCE / "src/protocol")]
from gold_chain_rules import (FRONTIER_RULES, GENESIS_ISSUER_RULES, RULE_TABLE, SELF_RESERVATION_RULES,
                              open_audit_seed, rules_for)
from self_reservations import (HOUR, OLDEST_OF, POOL, SKEW, STALE, SelfReservation, SelfReservations,
                               reservation_challenge, self_reservation_identity)

CHAIN = "a1" * 32
REQUEST = "b2" * 32
OWNER_ONE = "0014751e76e8199196d454941c45d1b3a323f1433bd6"
OWNER_TWO = "0014" + "22" * 20
OLD_GENESES = (
    "0ccd1f2349ed75f9cf4d0279871a204e107683e5baa1dd6641c4e6f08a25a17d",
    "7c588b74c90e113ed32fcbe2f0ad9407e3b1d90ebe67b421cce2b35c2948e21f",
    "2f1be60321fada24bfbdfb47a53569c427cf96b18deac635165114ec74233b60",
    "710b38654faa9f45a759ef589e818839dcc775ceebe16f7830a306ed6f8fd314",
    "6946ce3f375015d9d46be327f5039a1fd80f40a7bf0cc8c167d309232a2f66da",
    "2a3185e952adac47d6b3859f89ebf5972bfa12ff62a5944f1d61659e2ae1d62b",
    "42cb3b161536136ae224564dbbf02f760c8f79866f7bf4da5e28c7db338b0dbc",
    "7fb1c946a860bba3202a2ff1624bc13eb957d6221a73b168dd216cd2ccdb870b",
)
BETA71_GENESIS = "1042aed3beff69a19b9aad347c404fb6a3ce7517b69df7f3a7ea67c1369254c5"
FRONTIER_GENESIS = "27fef3c54116e76f87e0060df9af1cab3126dfba47673e173e89176feabfa5d2"
REPORT_AUDIT_GENESIS = "093328ec9407c5dcc8ded42988d83b83e9bb20310c7bb9ede44045299e1ef0d5"  # Beta 85: every ticket audited
WEEKLY_HOURLY_GENESIS = "61589578f155ffb8dd337592e76a11519a726e7154845296afd6a4e18180b37c"  # 11 Dec reset: weekly pay, hourly target
COLOUR_GENESIS = "551f12d3bf09cd5a48522b80be1846b2df42713422ef93602ceaf86aaa7437bd"  # 17 Dec reset from Beta 116: Alex's colour rule from block 1
AUTONOMOUS_GENESIS = "1b003fb550073a25d2f0ad9d7d4c372097be09f91073b7486c51d917d7b2c4f3"  # 16 Dec reset: one settled report per range, audits without the miner
NOW = 1_800_000_000


def fake_sign(actor, challenge):
    return "sig:" + sha256((actor + "|" + challenge).encode()).hexdigest()


def fake_verify(actor, signature, challenge):
    return signature == fake_sign(actor, challenge)


class Signer:
    def __init__(self, script, chain=CHAIN):
        self.script, self.chain = script, chain
        self.sign, self.verify = fake_sign, fake_verify


def request_for(number):
    return sha256(b"request" + number.to_bytes(8, "little")).hexdigest()


def piece(owner, number, deadline, generation="01" * 16, *, signature=None):
    request = request_for(number)
    challenge = reservation_challenge(CHAIN, request, number, owner, generation, deadline)
    return SelfReservation(CHAIN, owner, number, request, deadline, generation,
                           fake_sign(owner, challenge) if signature is None else signature)


class SelfReservationTest(unittest.TestCase):
    def setUp(self):
        self.folder = tempfile.TemporaryDirectory()
        self.addCleanup(self.folder.cleanup)
        self.count = 0

    def store(self, rng=None):
        self.count += 1
        path = os.path.join(self.folder.name, f"node{self.count}.sqlite")
        return SelfReservations(path, CHAIN, fake_verify, rules=SELF_RESERVATION_RULES, clock=lambda: NOW, rng=rng)

    def test_old_geneses_keep_issuer_rules(self):
        self.assertEqual(tuple(genesis for genesis, _ in RULE_TABLE),
                         OLD_GENESES + (BETA71_GENESIS, FRONTIER_GENESIS, REPORT_AUDIT_GENESIS, WEEKLY_HOURLY_GENESIS,
                                        AUTONOMOUS_GENESIS, COLOUR_GENESIS))
        new, weekly = rules_for(AUTONOMOUS_GENESIS), rules_for(WEEKLY_HOURLY_GENESIS)
        self.assertEqual((new.ticket_unique_from, new.autonomous_audits_from), (1, 1))
        self.assertEqual(replace(new, ticket_unique_from=0, autonomous_audits_from=0, claim_anchor_from=0, prior_anchor_from=0,
                                 prior_anchor_reach=0), weekly)
        # The 10 December testnet: the same issuer-free rules; the window follows the highest Gold and
        # Core pays the audits alone. The Beta 71 testnet keeps its rules.
        frontier = rules_for(FRONTIER_GENESIS)
        self.assertEqual(frontier, FRONTIER_RULES)
        self.assertEqual((frontier.self_reach, frontier.ledger_audit_pay), (65536, True))
        self.assertEqual((frontier.tickets, frontier.self_window, frontier.audits, frontier.draw),
                         (SELF_RESERVATION_RULES.tickets, SELF_RESERVATION_RULES.self_window,
                          SELF_RESERVATION_RULES.audits, SELF_RESERVATION_RULES.draw))
        self.assertTrue(frontier.self_reservation and frontier.open_audits)
        self.assertEqual((SELF_RESERVATION_RULES.self_reach, SELF_RESERVATION_RULES.ledger_audit_pay), (0, False))
        self.assertEqual((GENESIS_ISSUER_RULES.self_reach, GENESIS_ISSUER_RULES.ledger_audit_pay), (0, False))
        # The Beta 71 testnet is the one issuer-free genesis, with exactly the rules of the 81 branch.
        self.assertEqual(rules_for(BETA71_GENESIS), SELF_RESERVATION_RULES)
        self.assertTrue(rules_for(BETA71_GENESIS).open_audits)
        for genesis in OLD_GENESES:
            self.assertEqual(rules_for(genesis), GENESIS_ISSUER_RULES)
            self.assertFalse(rules_for(genesis).self_reservation)
            with self.assertRaises(ValueError):
                SelfReservations(os.path.join(self.folder.name, "old.sqlite"), genesis, fake_verify)
        self.assertEqual(rules_for(CHAIN), GENESIS_ISSUER_RULES)
        self.assertTrue(SELF_RESERVATION_RULES.self_reservation)
        self.assertEqual(SELF_RESERVATION_RULES.self_window, 400)

    def test_message_matches_core(self):
        # Same fixture as Core pgn/gold_self_reservation_test.cpp.
        identity = self_reservation_identity(CHAIN)
        self.assertEqual(identity, "e1bbdac529fa716a9b36833d3a9615d164f65d2abda0c75f40ce55e8e387a406")
        challenge = reservation_challenge(CHAIN, REQUEST, 7, OWNER_ONE, bytes(range(1, 17)).hex(), 1796447577)
        self.assertEqual(challenge, "PGN/UNAPPROVED/SCRIPT-WORK/1:"
                         "0aa23b20c4ab5826355308e8b34234131fb071a5bef28bfeff23b99d1ca9911d")
        self.assertNotEqual(self_reservation_identity("a2" * 32), identity)
        self.assertEqual(open_audit_seed(CHAIN, "00" * 31 + "01", REQUEST, REQUEST),
                         "185ffe4ec245b56bcec792cac80bb6b710262233d00994fc6b1bcf2bedb9803e")

    def test_lease_bytes_match_core(self):
        # Core reads these exact bytes back in gold_self_reservation_test.cpp (LeaseWire).
        piece = SelfReservation(CHAIN, OWNER_ONE, 7, REQUEST, 1796447577, "0102030405060708090a0b0c0d0e0f10",
                                b64encode(b"0" * 71).decode())
        self.assertEqual(piece.lease_wire(),
                         "599d136b00000000160014751e76e8199196d454941c45d1b3a323f1433bd6"
                         "0102030405060708090a0b0c0d0e0f1047" + "30" * 71
                         + "06a487e3e855ce405fc7a0bd2a5df664d115963a3d83369b6a71fa29c5dabbe1"
                         + "0700000000000000")
        with self.assertRaises(ValueError):
            SelfReservation(CHAIN, OWNER_ONE, 7, REQUEST, 1796447577, "0102030405060708090a0b0c0d0e0f10",
                            "sig:not-base64").lease_wire()

    def test_own_reservation_keeps_its_hour(self):
        store = self.store()
        signer = Signer(OWNER_ONE)
        window = list(range(1000, 1500))
        first = store.reserve(signer, window, request_for, NOW)
        self.assertIn(first.range, window[:POOL])
        self.assertEqual(first.deadline, NOW + HOUR)
        self.assertEqual(first.request, request_for(first.range))
        self.assertTrue(fake_verify(OWNER_ONE, first.signature, first.challenge()))
        # Neither time nor a new window that still holds its range moves it: same piece until E.
        self.assertEqual(store.reserve(signer, window, request_for, NOW + HOUR - 1), first)
        self.assertEqual(store.reserve(signer, [first.range] + list(range(5000, 5100)), request_for, NOW + 1800),
                         first)
        second = store.reserve(signer, window, request_for, NOW + HOUR)
        self.assertNotEqual(second, first)
        self.assertEqual(second.deadline, NOW + 2 * HOUR)
        with self.assertRaises(ValueError):
            store.reserve(Signer(OWNER_ONE, chain="a2" * 32), window, request_for, NOW)

    def reopen(self, store):
        return SelfReservations(store.path, CHAIN, fake_verify, rules=SELF_RESERVATION_RULES, clock=lambda: NOW)

    def test_concurrent_local_requests_share_one_generation(self):
        from concurrent.futures import ThreadPoolExecutor
        from threading import Barrier
        store = self.store()
        reopened = self.reopen(store)
        both_signed = Barrier(2)
        signer = Signer(OWNER_ONE)

        def sign(owner, challenge):
            both_signed.wait(timeout=5)
            return fake_sign(owner, challenge)

        signer.sign = sign
        with ThreadPoolExecutor(max_workers=2) as pool:
            first = pool.submit(store.reserve, signer, [38], request_for, NOW)
            second = pool.submit(reopened.reserve, signer, [38], request_for, NOW + 1)
            a, b = first.result(), second.result()
        self.assertIsNotNone(a)
        self.assertEqual(a, b)
        self.assertEqual(self.reopen(store).live(NOW + 2), {38: a})

    def test_reorg_reopens_original_reservation_until_exact_hour(self):
        store, signer = self.store(), Signer(OWNER_ONE)
        first = store.reserve(signer, [38], request_for, NOW)
        other = store.reserve(signer, [39], request_for, NOW + 10)
        self.assertEqual(store.live(NOW + 11), {39: other})
        store = self.reopen(store)
        self.assertEqual(store.reserve(signer, [38], request_for, NOW + 30), first)
        self.assertIsNone(store.draw([38], first.deadline - 1, owner=OWNER_TWO))
        self.assertEqual(store.draw([38], first.deadline, owner=OWNER_TWO), 38)
        again = store.reserve(signer, [38], request_for, first.deadline)
        self.assertNotEqual(first.generation, again.generation)
        self.assertEqual(again.deadline, first.deadline + HOUR)

    def test_rival_arrives_while_own_signature_is_pending(self):
        store, signer = self.store(), Signer(OWNER_ONE)
        rival = piece(OWNER_TWO, 38, NOW + HOUR - 1)

        def sign(owner, challenge):
            self.assertIs(store.receive(rival, NOW), True)
            return fake_sign(owner, challenge)

        signer.sign = sign
        self.assertIsNone(store.reserve(signer, [38], request_for, NOW))
        self.assertEqual(store.live(NOW), {38: rival})
        mine = store.reserve(Signer(OWNER_ONE), [38, 39], request_for, NOW + 1)
        self.assertEqual(mine.range, 39)

    def test_report_arrives_while_own_signature_is_pending(self):
        from contextlib import closing
        import sqlite3
        store, signer = self.store(), Signer(OWNER_ONE)

        def sign(owner, challenge):
            with closing(sqlite3.connect(store.path)) as db, db:
                db.execute("CREATE TABLE compact_gold_reports (genesis TEXT, range_hex TEXT)")
                db.execute("INSERT INTO compact_gold_reports VALUES (?,?)", (CHAIN, f"{38:016x}"))
            return fake_sign(owner, challenge)

        signer.sign = sign
        self.assertIsNone(store.reserve(signer, [38], request_for, NOW))
        self.assertEqual(store.live(NOW), {})
        self.assertIsNone(store.draw([38], NOW + HOUR, owner=OWNER_TWO))

    def test_clock_reaches_expiry_during_signature(self):
        store, signer = self.store(), Signer(OWNER_ONE)

        def sign(owner, challenge):
            store.clock = lambda: NOW + HOUR
            return fake_sign(owner, challenge)

        signer.sign = sign
        self.assertIsNone(store.reserve(signer, [38], request_for))
        self.assertEqual(store.draw([38], owner=OWNER_TWO), 38)

    def test_adopt_received_hour_before_reorg(self):
        store, signer = self.store(), Signer(OWNER_ONE)
        first = piece(OWNER_ONE, 38, NOW + HOUR)
        self.assertIs(store.receive(first, NOW), True)
        self.assertEqual(store.reserve(signer, [38], request_for, NOW + 1), first)
        other = store.reserve(signer, [39], request_for, NOW + 10)
        self.assertEqual(other.range, 39)
        store = self.reopen(store)
        self.assertEqual(store.reserve(signer, [38], request_for, NOW + 30), first)
        self.assertEqual(store.reserve(signer, [38], request_for, first.deadline - 1), first)
        fresh = store.reserve(signer, [38], request_for, first.deadline)
        self.assertEqual(fresh.deadline, first.deadline + HOUR)
        self.assertNotEqual(fresh.generation, first.generation)

    def test_adopt_received_during_signing_then_withdraw_by_relay(self):
        store, signer = self.store(), Signer(OWNER_ONE)
        first = piece(OWNER_ONE, 38, NOW + HOUR)

        def sign(owner, challenge):
            self.assertIs(store.receive(first, NOW + 1), True)
            return fake_sign(owner, challenge)

        signer.sign = sign
        self.assertEqual(store.reserve(signer, [38], request_for, NOW + 1), first)
        # Another branch replaces 38 at receive time, before the next local draw.
        self.assertIs(store.receive(piece(OWNER_ONE, 39, NOW + HOUR + 10), NOW + 10, open_ranges={39}), True)
        self.assertEqual(self.reopen(store).reserve(Signer(OWNER_ONE), [38], request_for, NOW + 30), first)

    def test_adoption_preserves_served_quota_and_ignores_other_owner(self):
        from contextlib import closing
        import sqlite3
        store, signer = self.store(), Signer(OWNER_ONE)
        first = piece(OWNER_ONE, 38, NOW + HOUR)
        self.assertIs(store.serve(first, NOW, open_ranges={38}, strangers=1), True)
        self.assertIs(store.receive(piece(OWNER_TWO, 40, NOW + HOUR), NOW), True)
        self.assertIs(store.receive(piece(OWNER_TWO, 41, NOW + HOUR + 1), NOW + 1, open_ranges={41}), True)
        self.assertEqual(store.reserve(signer, [38], request_for, NOW + 2), first)
        self.assertEqual(store.strangers(NOW + 2, open_ranges={38}), 1)
        with closing(sqlite3.connect(store.path)) as db:
            self.assertEqual(db.execute("SELECT owner,deadline FROM own_reservation_hours").fetchall(),
                             [(OWNER_ONE, first.deadline)])

    def _before_adoption(self, replacement):
        store, signer = self.store(), Signer(OWNER_ONE)
        first = piece(OWNER_ONE, 38, NOW + HOUR)
        if replacement == "served":
            self.assertIs(store.serve(first, NOW, open_ranges={38}, strangers=1), True)
        else:
            self.assertIs(store.receive(first, NOW, open_ranges={38}), True)
        if replacement == "local":
            self.assertEqual(store.reserve(signer, [39], request_for, NOW + 10).range, 39)
        else:
            second = piece(OWNER_ONE, 39, NOW + HOUR + 10, "12"*16)
            self.assertIs(store.receive(second, NOW+10, open_ranges={39}), True)
        return self.reopen(store), signer, first

    def test_withdrawn_door_offer(self):
        store, signer, first = self._before_adoption("relay")
        now = first.deadline - 1
        fresh = dict(owner=OWNER_ONE, offer_request=request_for)
        self.assertIsNone(store.draw([38], now, **fresh))
        self.assertEqual(store.draw([38, 40], now, **fresh), 40)
        self.assertEqual(store.draw([38], now, owner=OWNER_TWO, offer_request=request_for), 38)
        self.assertEqual(store.draw([38], now, owner=OWNER_ONE, offer_request=lambda n: "fe"*32), 38)
        self.assertEqual(store.draw([38], first.deadline, **fresh), 38)
        self.assertEqual(store.reserve(signer, [38], request_for, now), first)

    def _returns_before_adoption(self, mode):
        store, signer, first = self._before_adoption(mode)
        self.assertNotIn(38, store.live(NOW+11))
        self.assertEqual(store.strangers(NOW+11, open_ranges={38}), 0)
        self.assertEqual(store.reserve(signer, [38], request_for, NOW+30), first)
        self.assertEqual(store.reserve(signer, [38], request_for, first.deadline-1), first)
        again = store.reserve(signer, [38], request_for, first.deadline)
        self.assertNotEqual(again.generation, first.generation)
        self.assertEqual(again.deadline, first.deadline+HOUR)

    def test_early_withdrawal_local(self):
        self._returns_before_adoption("local")

    def test_early_withdrawal_relay(self):
        self._returns_before_adoption("relay")

    def test_early_withdrawal_served(self):
        self._returns_before_adoption("served")

    def test_early_withdrawal_no_second_hour(self):
        store, signer, first = self._before_adoption("relay")
        later = piece(OWNER_ONE, 38, NOW+HOUR+30, "13"*16)
        self.assertEqual(store.judge(later, NOW+30, open_ranges={38}), STALE)
        self.assertEqual(store.receive(later, NOW+30, open_ranges={38}), STALE)
        self.assertIs(store.receive(first, NOW+30, open_ranges={38}), True)
        self.assertEqual(store.reserve(signer, [38], request_for, NOW+31), first)

    def test_early_withdrawal_other_miner_is_independent(self):
        store, _, first = self._before_adoption("relay")
        other = store.reserve(Signer(OWNER_TWO), [38], request_for, NOW+30)
        self.assertEqual(other.owner, OWNER_TWO)
        self.assertEqual(other.deadline, NOW+30+HOUR)

    def test_claimed_range_spends_the_ticket(self):
        # Seen on the phase 5 bench: after its own Gold was in a block, the node kept offering the
        # claimed range until E, and Core refused it. A range out of the window is closed: next ticket.
        store = self.store()
        signer = Signer(OWNER_ONE)
        window = list(range(1000, 1500))
        first = store.reserve(signer, window, request_for, NOW)
        closed = [number for number in window if number != first.range]
        second = store.reserve(signer, closed, request_for, NOW + 600)
        self.assertNotEqual(second.range, first.range)
        self.assertIn(second.range, closed[:POOL])
        self.assertEqual(second.deadline, NOW + 600 + HOUR, "a new ticket, with its own hour")
        self.assertEqual(store.reserve(signer, closed, request_for, NOW + 700), second)
        self.assertNotIn(first.range, store.live(NOW + 700))

    def test_reported_range_is_spent_for_its_owner(self):
        # 8 Dec 2026, bench 8 "sansgold": a ticket without Gold stays in the window. Its node kept
        # serving it until E, then drew it again (the oldest range is favoured), and its miner, which
        # had already reported it, waited for good. Once the owner's report is staged, the ticket is
        # spent for that owner: a new range at once, and that range is never drawn again for it.
        class Lowest:
            def choice(self, pool):
                return min(pool)
        store = self.store(rng=Lowest())
        signer = Signer(OWNER_ONE)
        window = list(range(1000, 1500))
        first = store.reserve(signer, window, request_for, NOW)
        self.assertEqual(first.range, 1000)
        import sqlite3
        from contextlib import closing
        with closing(sqlite3.connect(store.path)) as db, db:
            db.execute("""CREATE TABLE compact_gold_reports (genesis TEXT NOT NULL, request_id TEXT NOT NULL,
                plan_anchor TEXT NOT NULL, range_hex TEXT NOT NULL, round INTEGER NOT NULL, actor_script TEXT NOT NULL,
                count_root TEXT NOT NULL, scientific_root TEXT NOT NULL, parent TEXT NOT NULL, signature TEXT NOT NULL,
                PRIMARY KEY (genesis, request_id))""")
            # Another owner's report on another range: that range is spent, this owner's piece is not.
            db.execute("INSERT INTO compact_gold_reports VALUES (?,?,?,?,?,?,?,?,?,?)",
                       (CHAIN, "c3" * 32, "a" * 64, f"{1001:016x}", 0, OWNER_TWO, "0" * 64, "0" * 64, "0" * 64, "s"))
        self.assertEqual(store.reserve(signer, window, request_for, NOW + 60), first, "no report yet: same piece")
        with closing(sqlite3.connect(store.path)) as db, db:
            db.execute("INSERT INTO compact_gold_reports VALUES (?,?,?,?,?,?,?,?,?,?)",
                       (CHAIN, first.request, "a" * 64, f"{first.range:016x}", 0, OWNER_ONE, "0" * 64, "0" * 64,
                        "0" * 64, "s"))
        self.assertEqual(store.spent(OWNER_ONE), {1000, 1001})
        second = store.reserve(signer, window, request_for, NOW + 120)
        self.assertEqual(second.range, 1002, "a new ticket at once, before E, past the range another miner reported")
        self.assertEqual(second.deadline, NOW + 120 + HOUR)
        self.assertNotIn(1000, store.live(NOW + 120))
        # Past both hours, the oldest range is still never drawn again for this owner.
        third = store.reserve(signer, window, request_for, NOW + 3 * HOUR)
        self.assertNotEqual(third.range, 1000)
        for _ in range(50):
            self.assertNotEqual(store.draw(window, NOW, owner=OWNER_ONE), 1000)
        # Nor by another owner: this node keeps one report per range, so a second one could never be staged.
        for _ in range(50):
            self.assertNotEqual(store.draw(window, NOW, owner=OWNER_TWO), 1000)

    def test_a_range_another_miner_reported_frees_this_miners_piece(self):
        # 9 Dec 2026: WIZZ and Dejan both held range 38. Dejan's report was staged first; WIZZ's node must
        # give WIZZ a new range at once instead of serving range 38 until E.
        class Lowest:
            def choice(self, pool):
                return min(pool)
        store = self.store(rng=Lowest())
        signer = Signer(OWNER_ONE)
        window = list(range(1000, 1500))
        first = store.reserve(signer, window, request_for, NOW)
        import sqlite3
        from contextlib import closing
        with closing(sqlite3.connect(store.path)) as db, db:
            db.execute("""CREATE TABLE compact_gold_reports (genesis TEXT NOT NULL, request_id TEXT NOT NULL,
                plan_anchor TEXT NOT NULL, range_hex TEXT NOT NULL, round INTEGER NOT NULL, actor_script TEXT NOT NULL,
                count_root TEXT NOT NULL, scientific_root TEXT NOT NULL, parent TEXT NOT NULL, signature TEXT NOT NULL,
                PRIMARY KEY (genesis, request_id))""")
            db.execute("INSERT INTO compact_gold_reports VALUES (?,?,?,?,?,?,?,?,?,?)",
                       (CHAIN, first.request, "a" * 64, f"{first.range:016x}", 0, OWNER_TWO, "0" * 64, "0" * 64,
                        "0" * 64, "s"))
        second = store.reserve(signer, window, request_for, NOW + 60)
        self.assertNotEqual(second.range, first.range)
        self.assertEqual(second.deadline, NOW + 60 + HOUR)
        self.assertNotIn(first.range, store.live(NOW + 60))

    def test_peers_forget_a_spent_ticket(self):
        # A peer still holds the owner's claimed range until E; once the range left the window, the
        # owner's next ticket is its one live range, not a second one (no strike).
        store = self.store()
        old = piece(OWNER_ONE, 1000, NOW + HOUR - 30)
        self.assertIs(store.receive(old, NOW), True)
        new = piece(OWNER_ONE, 1001, NOW + HOUR)
        self.assertIs(store.judge(new, NOW + 30), False)
        self.assertIs(store.judge(new, NOW + 30, open_ranges={1001, 1002}), True)
        self.assertIs(store.receive(new, NOW + 30, open_ranges={1001, 1002}), True)
        self.assertEqual(store.live(NOW + 30)[1001], new)

    def test_a_report_in_a_block_frees_its_owner_at_every_node(self):
        # 17 Dec 2026, ALEX started after WIZZ's report on ticket 92 had entered a block: its range stayed
        # open (audits pending) and ALEX never held the report, so it kept WIZZ on ticket 92 and refused
        # every later ticket of WIZZ until that hour ended: no grey line at ALEX.
        store = self.store()
        old = piece(OWNER_ONE, 1000, NOW + HOUR - 600)
        self.assertIs(store.receive(old, NOW), True)
        new = piece(OWNER_ONE, 1001, NOW + HOUR)
        opened = {1000, 1001}
        self.assertIs(store.judge(new, NOW + 30, open_ranges=opened), False, "the open range still holds its owner")
        self.assertIs(store.judge(new, NOW + 30, open_ranges=opened, placed={1000}), True)
        self.assertIs(store.receive(new, NOW + 30, open_ranges=opened, placed={1000}), True)
        self.assertEqual(store.live(NOW + 30), {1001: new}, "the new ticket is shown, the placed one gives way")

    def test_judging_new_owner_does_not_decode_unrelated_tickets(self):
        from unittest.mock import patch
        store = self.store()
        for i in range(24):
            owner = "0014" + format(1000 + i, "040x")
            self.assertIs(store.receive(piece(owner, i, NOW + HOUR)), True)
        incoming = piece(OWNER_TWO, 101, NOW + HOUR)
        decoded = []
        validate = SelfReservation.__post_init__

        def observe(row):
            decoded.append(row.range)
            validate(row)

        with patch.object(SelfReservation, "__post_init__", observe):
            self.assertEqual(store.live_ranges(), set(range(24)))
            self.assertIs(store.judge(incoming), True)
            self.assertIs(store.receive(incoming), True)
        self.assertEqual(decoded, [])

    def test_owner_view_includes_competition_on_the_previous_range(self):
        store = self.store()
        previous = piece(OWNER_TWO, 8, NOW + HOUR)
        earlier = piece(OWNER_ONE, 8, NOW + HOUR - 1)
        next_piece = piece(OWNER_TWO, 9, NOW + HOUR, "02" * 16)
        self.assertIs(store.receive(previous), True)
        self.assertIs(store.judge(next_piece), False)
        self.assertIs(store.receive(earlier), True)
        self.assertIs(store.judge(next_piece), True)
        self.assertIs(store.receive(next_piece), True)
        self.assertEqual(store.live(), {8: earlier, 9: next_piece})
        for item in (earlier, previous, next_piece):
            self.assertEqual(store.is_live(item), store.live().get(item.range) == item)

    def test_simultaneous_local_winners_converge_only_after_exchange(self):
        a, b = [self.store(rng=random.Random(44)) for _ in range(2)]
        choices = list(range(POOL))
        left = a.reserve(Signer(OWNER_ONE), choices, request_for, NOW)
        right = b.reserve(Signer(OWNER_TWO), choices, request_for, NOW)
        self.assertEqual(left.range, right.range)
        self.assertEqual(a.held(OWNER_ONE, NOW), left)
        self.assertEqual(b.held(OWNER_TWO, NOW), right)
        self.assertIs(a.receive(right, NOW), True)
        self.assertIs(b.receive(left, NOW), True)
        self.assertEqual(a.live(NOW), b.live(NOW))
        self.assertEqual(a.lost(left, NOW) + b.lost(right, NOW), 1)

    def test_unrelated_lease_end_is_not_decoded_for_a_new_owner(self):
        from unittest.mock import patch
        store = self.store()
        incoming = piece(OWNER_TWO, 101, NOW + HOUR)
        with patch.object(store, "_ended_set", wraps=store._ended_set) as ends:
            self.assertFalse(store.is_live(incoming))
            self.assertIs(store.judge(incoming), True)
            self.assertIs(store.receive(incoming), True)
            ends.assert_not_called()
        self.assertTrue(store.is_live(incoming))

    def test_same_winner_whatever_the_order(self):
        early = piece(OWNER_ONE, 1000, NOW + HOUR - 30)
        late = piece(OWNER_TWO, 1000, NOW + HOUR)
        same_one = piece(OWNER_ONE, 1001, NOW + HOUR, "03" * 16)
        same_two = piece(OWNER_TWO, 1001, NOW + HOUR, "04" * 16)
        a, b = self.store(), self.store()
        self.assertIs(a.receive(early, NOW), True)
        self.assertIs(a.receive(late, NOW), True)
        self.assertIs(b.receive(late, NOW), True)
        self.assertIs(b.receive(early, NOW), True)
        self.assertEqual(a.live(NOW)[1000], early)
        self.assertEqual(b.live(NOW)[1000], early)
        # Equal deadlines: the smaller digest wins on both nodes.
        c, d = self.store(), self.store()
        self.assertIs(c.receive(same_one, NOW), True)
        self.assertIs(c.receive(same_two, NOW), True)
        self.assertIs(d.receive(same_two, NOW), True)
        self.assertIs(d.receive(same_one, NOW), True)
        winner = min((same_one, same_two), key=lambda value: value.digest())
        self.assertEqual(c.live(NOW)[1001], winner)
        self.assertEqual(d.live(NOW)[1001], winner)

    def test_loser_draws_again_and_is_accepted(self):
        store = self.store(rng=random.Random(5))
        signer = Signer(OWNER_TWO)
        mine = store.reserve(signer, [1000], request_for, NOW)
        self.assertEqual(mine.range, 1000)
        rival = piece(OWNER_ONE, 1000, NOW + HOUR - 10)
        self.assertIs(store.receive(rival, NOW), True)
        self.assertEqual(store.live(NOW)[1000], rival)
        again = store.reserve(signer, [1000, 1001], request_for, NOW + 5)
        self.assertEqual(again.range, 1001)
        # Another node that still holds our lost piece accepts the new one.
        other = self.store()
        self.assertIs(other.receive(rival, NOW), True)
        self.assertIs(other.receive(mine, NOW), True)
        self.assertIs(other.receive(again, NOW + 5), True)
        self.assertEqual(other.live(NOW + 5)[1001], again)

    def test_rules_against_abuse(self):
        store = self.store()
        held = piece(OWNER_ONE, 1000, NOW + HOUR)
        self.assertIs(store.receive(held, NOW), True)
        self.assertEqual(store.receive(held, NOW), STALE)
        # The hour cannot be moved: same owner, same range, new signature.
        self.assertIs(store.receive(piece(OWNER_ONE, 1000, NOW + HOUR + 600, "05" * 16), NOW), False)
        self.assertIs(store.receive(piece(OWNER_ONE, 1000, NOW + HOUR - 600, "06" * 16), NOW), False)
        # One live range per owner.
        self.assertIs(store.receive(piece(OWNER_ONE, 1001, NOW + HOUR, "07" * 16), NOW), False)
        # Forged, foreign, future, expired.
        self.assertIs(store.receive(piece(OWNER_TWO, 1002, NOW + HOUR, signature="sig:" + "0" * 64), NOW), False)
        self.assertIs(store.receive(piece(OWNER_TWO, 1002, NOW + HOUR + SKEW + 1), NOW), False)
        self.assertEqual(store.receive(piece(OWNER_TWO, 1002, NOW), NOW), STALE)
        self.assertIs(store.receive(object(), NOW), False)
        # Backdating: an old piece cannot displace a known reservation on its range.
        late = NOW + 3 * SKEW
        backdated = piece(OWNER_TWO, 1000, NOW + HOUR - 1)
        self.assertEqual(store.receive(backdated, late), STALE)
        self.assertEqual(store.live(late)[1000], held)
        # Without a rival it only takes its range out of the pool.
        self.assertIs(store.receive(piece(OWNER_TWO, 1003, NOW + HOUR - 1), late), True)
        with self.assertRaises(ValueError):
            SelfReservation(CHAIN, OWNER_ONE, 1, REQUEST, NOW + HOUR, "00" * 16, "sig")
        with self.assertRaises(ValueError):
            SelfReservation.from_wire(dict(held.wire(), range="-1"))
        self.assertEqual(SelfReservation.from_wire(held.wire()), held)

    def test_a_newcomer_ranks_two_rivals_it_learns_late(self):
        """Trial of 22 Dec 2026, 15 miners switched on together: two of them drew one ticket in the same second. Nodes
        that joined minutes later and heard the loser first refused the winner as backdated: for an hour they took the
        loser's worker as busy and refused its next tickets."""
        winner, loser = piece(OWNER_ONE, 1000, NOW + HOUR), piece(OWNER_TWO, 1000, NOW + HOUR + 1)
        after = piece(OWNER_TWO, 1001, NOW + HOUR + 2 * SKEW, "07" * 16)
        joined = NOW + 2 * SKEW
        for order in ((winner, loser), (loser, winner)):
            store = self.store()
            for rival in order:
                self.assertIs(store.receive(rival, joined), True)
            self.assertEqual(store.live(joined), {1000: winner})
            self.assertIs(store.receive(after, joined), True)
        # A holder known in time, or for more than SKEW, is never displaced by an older piece.
        for known, late in ((NOW + 1 + SKEW, joined), (joined, joined + SKEW)):
            store = self.store()
            self.assertIs(store.receive(loser, known), True)
            self.assertEqual(store.receive(winner, late), STALE)
            self.assertEqual(store.live(late), {1000: loser})
        # Bench lot158, 31 Dec 2026: this node opened 15 s ago. What it heard first is not what came first, whether the
        # loser is a neighbour's or its own miner's; two minutes after its opening the ordinary order is back.
        for opened, verdict, holder in ((15, True, winner), (SKEW, STALE, loser)):
            store = self.store()
            store.open_for = lambda: opened
            self.assertIs(store.receive(loser, NOW + 1 + SKEW), True)
            self.assertEqual(store.receive(winner, joined), verdict)
            self.assertEqual(store.live(joined), {1000: holder})
            self.assertEqual(store.lost(loser, joined), holder is winner)

    def test_concurrent_receptions_judge_in_the_write_transaction(self):
        # Two pieces of one owner on two ranges, received at once (two relay threads, or two processes on the
        # same file): each is valid alone, only one may be kept. Both pass the signature check together, then
        # race to judge and write.
        from threading import Barrier, Thread
        for shared_file in (True, False):
            first = self.store()
            second = first if shared_file else SelfReservations(first.path, CHAIN, fake_verify,
                                                                rules=SELF_RESERVATION_RULES, clock=lambda: NOW)
            together = Barrier(2)

            def verify(actor, signature, challenge):
                together.wait(timeout=10)
                return fake_verify(actor, signature, challenge)

            first.verify = second.verify = verify
            pieces = [piece(OWNER_ONE, 3000, NOW + HOUR, "0a" * 16), piece(OWNER_ONE, 3001, NOW + HOUR, "0b" * 16)]
            verdicts = [None, None]

            def receive(index, store):
                verdicts[index] = store.receive(pieces[index], NOW)

            threads = [Thread(target=receive, args=(0, first)), Thread(target=receive, args=(1, second))]
            for thread in threads:
                thread.start()
            for thread in threads:
                thread.join(timeout=30)
            self.assertEqual(sorted(verdicts, key=repr), [False, True], f"one kept, one refused ({shared_file=})")
            import sqlite3
            from contextlib import closing
            with closing(sqlite3.connect(first.path)) as db:
                kept = [p for p in first._rows(db, NOW) if p.owner == OWNER_ONE]
            self.assertEqual(len(kept), 1, "only one piece of the owner is stored")
            self.assertEqual(kept[0], pieces[verdicts.index(True)])

    def test_draw_keeps_the_oldest_of_several_and_skips_others(self):
        store = self.store(rng=random.Random(81))
        window = list(range(2000, 3000))
        for number in (2000, 2001, 2002):
            self.assertIs(store.receive(piece("0014" + f"{number:040x}", number, NOW + HOUR), NOW), True)
        counts = Counter(store.draw(window, NOW) for _ in range(20_000))
        self.assertLessEqual(set(counts), set(window[3:3 + POOL]))  # the three taken are replaced at once
        # The k-th of n free ranges (k from 0) comes out with chance ((n-k)^d-(n-k-1)^d)/n^d for the oldest of d draws.
        free = window[3:3 + POOL]
        n = len(free)
        for k, number in enumerate(free):
            expected = 20_000 * ((n - k) ** OLDEST_OF - (n - k - 1) ** OLDEST_OF) / n ** OLDEST_OF
            self.assertLess(abs(counts[number] - expected), 0.35 * expected + 15, number)
        self.assertGreater(counts[free[0]], 5 * counts[free[-1]])
        self.assertIsNone(store.draw([2000, 2001, 2002], NOW))
        # Expired reservations go back to the pool at E, not before.
        self.assertNotIn(2000, {store.draw(window[:4], NOW + HOUR - 1) for _ in range(50)})
        self.assertIn(2000, {store.draw(window[:4], NOW + HOUR) for _ in range(200)})

    def test_no_old_ticket_falls_far_behind(self):
        """Robert, 30 Dec 2026: 1528 tickets between the oldest one left and the newest one drawn; 1250 at most."""
        store = self.store(rng=random.Random(81))
        free, newest, behind = list(range(POOL)), 0, []
        store.available = lambda *_args, **_kwargs: free
        store.hinted = set
        for turn in range(12_000):
            number = store.draw([], NOW)
            free.remove(number)
            free.append(POOL + turn)
            newest = max(newest, number)
            if turn > 4_000:
                behind.append(newest - free[0])
        # Over 900,000 draws: 764 on average, above 1250 for 0.33 % of the time. These 8000 follow one another, so one late
        # ticket weighs more here. The oldest of two draws gives 1720 and 99 %.
        self.assertLess(sum(behind) / len(behind), 1000)
        self.assertLess(sum(gap > 1250 for gap in behind) / len(behind), 0.05)

    def test_draw_leaves_the_ranges_a_neighbour_searched_for_last(self):
        """9 Dec 2026: WIZZ, its store empty after a reinstall, drew 28 tickets in a row among the lowest
        free ranges, all searched long ago by the others, and the chain had no block for three hours."""
        store = self.store(rng=random.Random(81))
        window = list(range(2000, 3000))
        self.assertEqual(store.hinted(), set())
        # Told of the 150 lowest ranges, of one outside the window (ignored) and of nothing twice.
        self.assertEqual(store.learn(window[:150] + [9999], window), 150)
        self.assertEqual(store.learn(window[:150], window), 0)
        self.assertEqual(store.hinted(), set(window[:150]))
        drawn = {store.draw(window, NOW) for _ in range(2_000)}
        self.assertTrue(drawn <= set(window[150:150 + POOL]) and len(drawn) > POOL // 3, sorted(drawn)[:5])
        # Hearsay never empties the draw: when every free range is hinted, they are drawn as before.
        self.assertEqual(store.learn(window[150:], window), 850)
        self.assertTrue({store.draw(window, NOW) for _ in range(500)} <= set(window[:POOL]))
        # A range that left the chain window (a Gold closed it) is forgotten: one window at most is kept.
        self.assertEqual(store.learn([], window[10:]), 0)
        self.assertEqual(store.hinted(), set(window[10:]))


class OpenTicketAssignmentsHookTest(unittest.TestCase):
    def test_hook(self):
        from open_ticket_assignments import OpenTicketAssignments
        import self_reservations
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        path = os.path.join(folder.name, "gateway.sqlite")
        local = Signer(OWNER_ONE, chain=OLD_GENESES[-1])
        tickets = OpenTicketAssignments(path, local, epoch_issuer=local, clock=lambda: NOW)
        # Old genesis: no self signer; the issuer rule (epoch_signer) still needs the issuer list.
        self.assertIsNone(tickets.self_signer(OLD_GENESES[-1]))
        self.assertIsNone(tickets.self_store(OLD_GENESES[-1]))
        epoch = type("Epoch", (), dict(genesis=OLD_GENESES[-1], issuers=("0014" + "33" * 20,),
                                       share=lambda self, script: 1))()
        self.assertIsNone(tickets.epoch_signer(epoch))
        # Issuer-free genesis: the node's own identity signs, without being in any list.
        original = self_reservations.rules_for
        import open_ticket_assignments
        open_ticket_assignments.rules_for = lambda genesis: SELF_RESERVATION_RULES
        self_reservations.rules_for = lambda genesis: SELF_RESERVATION_RULES
        try:
            own = Signer(OWNER_ONE)
            tickets = OpenTicketAssignments(path, own, epoch_issuer=own, clock=lambda: NOW)
            self.assertIs(tickets.self_signer(CHAIN), own)
            reserved = tickets.accept_self(CHAIN, list(range(10, 20)), request_for)
            self.assertEqual(reserved.owner, OWNER_ONE)
            self.assertEqual(reserved.deadline, NOW + HOUR)
            self.assertEqual(tickets.accept_self(CHAIN, list(range(10, 20)), request_for), reserved)
            self.assertIsNone(tickets.self_signer("a2" * 32))
        finally:
            open_ticket_assignments.rules_for = original
            self_reservations.rules_for = original


class IssuerFreeWorkProfileTest(unittest.TestCase):
    """The app launches its gateway with --provision-owned-work and never --common-owned-work."""

    def profile(self, genesis, *extra):
        from gold_gateway_server import issuer_free_work_profile
        from types import SimpleNamespace
        flags = set(extra)
        config = SimpleNamespace(genesis=genesis, owned="owned" in flags, common_owned_work="common" in flags,
                                 provision_owned_work="provision" in flags,
                                 early_audit_wallet="horizon-work" if "wallet" in flags else None)
        return issuer_free_work_profile(config).common_owned_work

    def test_app_profile_signs_its_own_tickets_on_the_issuer_free_chain(self):
        # Exactly the app's arguments: owned and provisioned, no common window asked.
        self.assertTrue(self.profile(BETA71_GENESIS, "owned", "provision"))
        self.assertTrue(self.profile(BETA71_GENESIS, "owned", "wallet"))
        self.assertTrue(self.profile(BETA71_GENESIS, "owned", "provision", "common"))

    def test_issuer_chains_and_foreign_gateways_are_unchanged(self):
        for genesis in OLD_GENESES:
            self.assertFalse(self.profile(genesis, "owned", "provision"))
            self.assertTrue(self.profile(genesis, "owned", "provision", "common"))
        # Not the app's own listener, or no Work identity: nothing is turned on.
        self.assertFalse(self.profile(BETA71_GENESIS, "provision"))
        self.assertFalse(self.profile(BETA71_GENESIS, "owned"))


class ProtectedKeyAwaitTest(unittest.TestCase):
    """A gateway started before the Light Miner's key restarts once the key exists, to sign with it."""

    def awaited(self, genesis, state, owned=True):
        from gold_gateway_server import protected_key_to_await
        from types import SimpleNamespace
        return protected_key_to_await(SimpleNamespace(genesis=genesis, owned=owned, protected_work_state=state))

    def test_waits_for_the_missing_key_on_the_issuer_free_chain(self):
        from light_wallet_worker import protected_key_path
        with tempfile.TemporaryDirectory() as folder:
            state = Path(folder)
            self.assertEqual(self.awaited(BETA71_GENESIS, state), protected_key_path(state))
            protected_key_path(state).write_bytes(b"placeholder")
            self.assertIsNone(self.awaited(BETA71_GENESIS, state))

    def test_nothing_to_wait_for_elsewhere(self):
        with tempfile.TemporaryDirectory() as folder:
            state = Path(folder)
            for genesis in OLD_GENESES:
                self.assertIsNone(self.awaited(genesis, state))
            self.assertIsNone(self.awaited(BETA71_GENESIS, state, owned=False))
            self.assertIsNone(self.awaited(BETA71_GENESIS, None))

    def test_watcher_restarts_once_the_key_appears(self):
        from gold_gateway_server import restart_when_present
        from threading import Event, Thread
        with tempfile.TemporaryDirectory() as folder:
            key = Path(folder) / "work-key.dpapi"
            restarted, stop = Event(), Event()
            watcher = Thread(target=restart_when_present, args=(key, restarted.set, stop, 0.01))
            watcher.start()
            self.assertFalse(restarted.wait(0.1))
            key.write_bytes(b"placeholder")  # created while the gateway already serves
            self.assertTrue(restarted.wait(2))
            watcher.join(2)
            self.assertFalse(watcher.is_alive())

    def test_watcher_ends_with_the_server_and_survives_a_failed_check(self):
        from gold_gateway_server import restart_when_present
        from threading import Event, Thread
        calls = []

        class Unreadable:
            def is_file(self):
                calls.append(1)
                raise PermissionError("denied")

        restarted, stop = Event(), Event()
        watcher = Thread(target=restart_when_present, args=(Unreadable(), restarted.set, stop, 0.01))
        with self.assertLogs(level="WARNING"):
            watcher.start()
            from time import monotonic
            deadline = monotonic() + 2
            while len(calls) < 3:
                if monotonic() > deadline:
                    self.fail("The watcher stopped checking after a failed check")
                stop.wait(0.01)
        stop.set()
        watcher.join(2)
        self.assertFalse(watcher.is_alive())
        self.assertFalse(restarted.is_set())

    def test_decision_comes_before_the_key_is_opened(self):
        # A key created while the gateway starts must still trigger the restart: main decides to wait
        # before it tries to open the key, never after.
        import inspect
        from gold_gateway_server import main
        source = inspect.getsource(main)
        self.assertLess(source.index("awaited = protected_key_to_await(config)"),
                        source.index("protected = Wallet(config.protected_work_state"))

    def test_a_fresh_node_creates_its_key_without_mining(self):
        # 17 Dec: a node that never mined showed an empty ticket table. The gateway now creates the
        # key the Light Miner would create, before opening it, so every node shows the tickets.
        import inspect
        from gold_gateway_server import main
        source = inspect.getsource(main)
        created = source.index(".identity(create=True)")
        self.assertLess(source.index("awaited = protected_key_to_await(config)"), created)
        self.assertLess(created, source.index("protected = Wallet(config.protected_work_state"))


class IssuerFreeGenesisAgreementTest(unittest.TestCase):
    """The app's list of issuer-free chains and the engine's rule table must name the same geneses."""

    def test_app_and_engine_agree(self):
        import re
        header = (SOURCE / "src/app/horizon_gold_host_config.h").read_text(encoding="utf-8")
        body = header[header.index("inline bool issuerFreeGenesis"):]
        body = body[:body.index("}")]
        in_app = set(re.findall(r"[0-9a-f]{64}", body))
        in_engine = {genesis for genesis, rules in RULE_TABLE if rules.self_reservation}
        self.assertEqual(in_app, in_engine)


if __name__ == "__main__":
    unittest.main()
