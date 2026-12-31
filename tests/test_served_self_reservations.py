"""Return of the Light Miner on the issuer-free chain: the reservation store side (rules 6 and 7).

A. The "point found" of the 9 Dec study: a miner that finishes its ticket before the hour takes the
   next one at once (rule 6). Before this change every other node refused that second piece with a
   strike until the first hour ended. Now a node that holds the owner's report accepts it.
B. A door keeps a reservation its Light Miner signed (serve): forged, backdated, future, taken,
   second-range and over-quota deposits are refused, each with its word; the same piece again is fine.
C. Proven work passes outside the door's quota of strangers.
D. The message a Light Miner signs is the one of the node's own reservation (same Core check).
"""
from contextlib import closing
from hashlib import sha256
from itertools import cycle, product
import os
from pathlib import Path
import sqlite3
import sys
import tempfile
from types import SimpleNamespace
import unittest

sys.dont_write_bytecode = True
SOURCE = Path(__file__).resolve().parent.parent
sys.path[:0] = [str(SOURCE / "src/engine/gold"), str(SOURCE / "src/engine/runtime_host"), str(SOURCE / "src/protocol")]
from gold_chain_rules import SELF_RESERVATION_RULES  # noqa: E402
from self_reservations import (AHEAD, BACKDATED, EXPIRED, FORGED, FULL, HELD, HOUR, SERVED, SERVED_PROVEN, SKEW,  # noqa: E402
                               STALE, TAKEN, SelfReservation, SelfReservations, reservation_challenge)

CHAIN = "a1" * 32
NOW = 1_800_000_000
NODE = "0014" + "aa" * 20
MINER = "0014" + "11" * 20
OTHER = "0014" + "22" * 20
WINDOW = set(range(1000, 1400))


def fake_sign(actor, challenge):
    return "sig:" + sha256((actor + "|" + challenge).encode()).hexdigest()


def fake_verify(actor, signature, challenge):
    return signature == fake_sign(actor, challenge)


class Signer:
    def __init__(self, script):
        self.script, self.chain = script, CHAIN
        self.sign, self.verify = fake_sign, fake_verify


def request_for(number):
    return sha256(b"request" + number.to_bytes(8, "little")).hexdigest()


def piece(owner, number, deadline=NOW + HOUR, generation="01" * 16, *, signature=None):
    request = request_for(number)
    challenge = reservation_challenge(CHAIN, request, number, owner, generation, deadline)
    return SelfReservation(CHAIN, owner, number, request, deadline, generation,
                           fake_sign(owner, challenge) if signature is None else signature)


def stranger(index):
    return "0014" + f"{index:040x}"


class Stores(unittest.TestCase):
    def setUp(self):
        self.folder = tempfile.TemporaryDirectory()
        self.addCleanup(self.folder.cleanup)
        self.count = 0

    def store(self, rng=None):
        self.count += 1
        path = os.path.join(self.folder.name, f"node{self.count}.sqlite")
        return SelfReservations(path, CHAIN, fake_verify, rules=SELF_RESERVATION_RULES, clock=lambda: NOW, rng=rng)

    @staticmethod
    def report(store, owner, number):
        """The owner's staged report for a range, as the Gold settlement keeps it (same database)."""
        with closing(sqlite3.connect(store.path)) as db, db:
            db.execute("""CREATE TABLE IF NOT EXISTS compact_gold_reports (genesis TEXT NOT NULL,
                request_id TEXT NOT NULL, plan_anchor TEXT NOT NULL, range_hex TEXT NOT NULL, round INTEGER NOT NULL,
                actor_script TEXT NOT NULL, count_root TEXT NOT NULL, scientific_root TEXT NOT NULL,
                parent TEXT NOT NULL, signature TEXT NOT NULL, PRIMARY KEY (genesis, request_id))""")
            db.execute("INSERT INTO compact_gold_reports VALUES (?,?,?,?,?,?,?,?,?,?)",
                       (CHAIN, request_for(number), "a" * 64, f"{number:016x}", 0, owner, "0" * 64, "0" * 64,
                        "0" * 64, "s"))

    @staticmethod
    def origins(store):
        with closing(sqlite3.connect(store.path)) as db:
            return {(owner, int(number)): local for owner, number, local in
                    db.execute("SELECT owner,range,local FROM self_reservations")}


class SecondTicketOfOneOwner(Stores):
    """A. The second reservation of an owner whose first range is still in the window."""

    def test_without_its_report_the_second_piece_is_refused(self):
        # What the study read in _judge_known: one live range per owner (rule 5). Still true while this
        # node knows nothing that ended the first ticket.
        node = self.store()
        self.assertIs(node.receive(piece(MINER, 1000), NOW, open_ranges=WINDOW), True)
        second = piece(MINER, 1001, NOW + 600 + HOUR, "02" * 16)
        self.assertIs(node.judge(second, NOW + 600, open_ranges=WINDOW), False)

    def test_with_its_report_the_second_piece_is_accepted(self):
        # The honest case: the miner reported on 1000 after ten minutes and its node drew 1001 (rule 6).
        # Before this change the verdict here was False, a strike for the neighbour that relayed it.
        node = self.store()
        first = piece(MINER, 1000)
        self.assertIs(node.receive(first, NOW, open_ranges=WINDOW), True)
        self.report(node, MINER, 1000)
        second = piece(MINER, 1001, NOW + 600 + HOUR, "02" * 16)
        self.assertIs(node.judge(second, NOW + 600, open_ranges=WINDOW), True)
        self.assertIs(node.receive(second, NOW + 600, open_ranges=WINDOW), True)
        live = node.live(NOW + 600)
        self.assertEqual(live.get(1001), second)
        self.assertNotIn(1000, live, "the spent ticket gives its place to the next one")
        # Still one live range per owner: a third piece while 1001 is not reported is refused.
        self.assertIs(node.judge(piece(MINER, 1002, NOW + 700 + HOUR, "03" * 16), NOW + 700, open_ranges=WINDOW),
                      False)

    def test_the_owners_own_node_and_its_neighbour_agree(self):
        # End to end with the real reserve(): node A reserves, reports, reserves again; node B, which
        # received the first piece and the report, keeps the second.
        class Lowest:
            def choice(self, pool):
                return min(pool)
        a, b = self.store(rng=Lowest()), self.store()
        signer, window = Signer(MINER), sorted(WINDOW)
        first = a.reserve(signer, window, request_for, NOW)
        self.assertIs(b.receive(first, NOW, open_ranges=WINDOW), True)
        self.report(a, MINER, first.range)
        self.report(b, MINER, first.range)
        second = a.reserve(signer, window, request_for, NOW + 300)
        self.assertNotEqual(second.range, first.range)
        self.assertIs(b.receive(second, NOW + 300, open_ranges=WINDOW), True)
        self.assertEqual(b.held(MINER, NOW + 300, open_ranges=WINDOW), second)

    def test_a_spent_range_takes_no_new_piece_of_its_owner(self):
        # The hour cannot be moved by reporting first: a new piece for the reported range is not kept.
        node = self.store()
        self.assertIs(node.receive(piece(MINER, 1000), NOW, open_ranges=WINDOW), True)
        self.report(node, MINER, 1000)
        again = piece(MINER, 1000, NOW + 900 + HOUR, "04" * 16)
        self.assertEqual(node.judge(again, NOW + 900, open_ranges=WINDOW), STALE)
        self.assertEqual(node.receive(again, NOW + 900, open_ranges=WINDOW), STALE)
        # Another owner's report on this miner's range spends it for every miner (9 Dec 2026, WIZZ and
        # Dejan on range 38): this miner is freed at once and may take a new range.
        other = self.store()
        self.assertIs(other.receive(piece(MINER, 1000), NOW, open_ranges=WINDOW), True)
        self.report(other, OTHER, 1000)
        self.assertIs(other.judge(piece(MINER, 1001, NOW + HOUR, "05" * 16), NOW, open_ranges=WINDOW), True)


class DoorDeposits(Stores):
    """B and C. serve(): what a door keeps for the Light Miners it serves."""

    def serve(self, store, item, now=NOW, *, strangers=20, proven=False):
        return store.serve(item, now, open_ranges=WINDOW, strangers=strangers, proven=proven)

    def test_a_signed_deposit_is_kept_and_announced(self):
        door = self.store()
        mine = piece(MINER, 1000)
        self.assertIs(self.serve(door, mine), True)
        self.assertEqual(door.live(NOW), {1000: mine})
        self.assertEqual(self.origins(door), {(MINER, 1000): SERVED})
        self.assertEqual(door.held(MINER, NOW, open_ranges=WINDOW), mine)
        # A neighbour judges the relayed piece exactly as any other reservation.
        self.assertIs(self.store().receive(mine, NOW, open_ranges=WINDOW), True)

    def test_the_same_piece_again_is_fine_even_much_later(self):
        # A retry, a restart, a change of door: the hour is the one the miner signed, never a new one.
        door = self.store()
        mine = piece(MINER, 1000)
        self.assertIs(self.serve(door, mine), True)
        self.assertIs(self.serve(door, mine, NOW + 3000), True)
        self.assertEqual(door.strangers(NOW + 3000, open_ranges=WINDOW), 1)
        self.assertEqual(self.serve(door, mine, NOW + HOUR), EXPIRED)
        # Known from a neighbour first, then deposited: held, and not counted against the door.
        other = self.store()
        self.assertIs(other.receive(mine, NOW, open_ranges=WINDOW), True)
        self.assertIs(self.serve(other, mine, NOW + 1000, strangers=0), True)
        self.assertEqual(other.strangers(NOW + 1000, open_ranges=WINDOW), 0)

    def test_forged_and_foreign_deposits(self):
        door = self.store()
        self.assertEqual(self.serve(door, piece(MINER, 1000, signature="sig:" + "0" * 64)), FORGED)
        signed_by_another = piece(MINER, 1000, signature=piece(OTHER, 1000).signature)
        self.assertEqual(self.serve(door, signed_by_another), FORGED)
        self.assertEqual(self.serve(door, object()), FORGED)
        foreign = SelfReservation("b2" * 32, MINER, 1000, request_for(1000), NOW + HOUR, "01" * 16, "sig")
        self.assertEqual(self.serve(door, foreign), FORGED)
        self.assertEqual(door.live(NOW), {})

    def test_no_backdating_and_no_future_through_a_door(self):
        door = self.store()
        self.assertEqual(self.serve(door, piece(MINER, 1000, NOW + HOUR - SKEW - 1)), BACKDATED)
        self.assertEqual(self.serve(door, piece(MINER, 1000, NOW + HOUR + SKEW + 1)), AHEAD)
        self.assertEqual(self.serve(door, piece(MINER, 1000, NOW)), EXPIRED)
        self.assertEqual(door.live(NOW), {})
        self.assertIs(self.serve(door, piece(MINER, 1000, NOW + HOUR - SKEW)), True)
        self.assertIs(self.serve(door, piece(OTHER, 1001, NOW + HOUR + SKEW)), True)

    def test_a_deposit_never_takes_a_held_range(self):
        # Between neighbours the earlier deadline wins a range. At a door the first one is kept, so a
        # piece dated up to SKEW seconds early cannot chase a reservation (audit B2, second form).
        door = self.store()
        node_own = door.reserve(Signer(NODE), [1000], request_for, NOW)
        earlier = piece(MINER, 1000, node_own.deadline - 60)
        self.assertLess(earlier.rank(), node_own.rank())
        self.assertEqual(self.serve(door, earlier), TAKEN)
        self.assertEqual(door.live(NOW)[1000], node_own)
        held = piece(OTHER, 1001)
        self.assertIs(door.receive(held, NOW, open_ranges=WINDOW), True)
        self.assertEqual(self.serve(door, piece(MINER, 1001, NOW + HOUR - 60)), TAKEN)
        self.assertEqual(door.live(NOW)[1001], held)

    def test_one_live_range_per_owner_until_its_report(self):
        door = self.store()
        first = piece(MINER, 1000)
        self.assertIs(self.serve(door, first), True)
        second = piece(MINER, 1001, NOW + 60 + HOUR, "02" * 16)
        self.assertEqual(self.serve(door, second, NOW + 60), HELD)
        # The hour cannot be moved: same range, new signature.
        self.assertEqual(self.serve(door, piece(MINER, 1000, NOW + 60 + HOUR, "03" * 16), NOW + 60), HELD)
        # Once its report is staged here, the next ticket is accepted and the first one dropped.
        self.report(door, MINER, 1000)
        self.assertIsNone(door.held(MINER, NOW + 60, open_ranges=WINDOW))
        self.assertIs(self.serve(door, second, NOW + 60), True)
        self.assertEqual(door.live(NOW + 60), {1001: second})
        self.assertEqual(self.serve(door, first, NOW + 60), EXPIRED)
        self.assertEqual(door.strangers(NOW + 60, open_ranges=WINDOW), 1)

    def test_the_quota_of_strangers_leaves_the_pool_to_others(self):
        # The local draw keeps the lower of two choices. Either can claim the fourth miner's range.
        for draws in product((min, max), repeat=2):
            with self.subTest(draws=draws):
                self._check_stranger_quota(draws)

    def _check_stranger_quota(self, draws):
        choices = cycle(draws)
        door = self.store(rng=SimpleNamespace(choice=lambda pool: next(choices)(pool)))
        for index in range(3):
            self.assertIs(self.serve(door, piece(stranger(index + 1), 1000 + index), strangers=3), True)
        self.assertEqual(door.strangers(NOW, open_ranges=WINDOW), 3)
        fourth = piece(stranger(4), 1003)
        self.assertEqual(self.serve(door, fourth, strangers=3), FULL)
        self.assertNotIn(1003, door.live(NOW))
        # The node's own miner is never counted, and still draws among the ranges left.
        own = door.reserve(Signer(NODE), sorted(WINDOW), request_for, NOW)
        self.assertNotIn(own.range, (1000, 1001, 1002))
        self.assertEqual(own.range == fourth.range, min in draws)
        # A place comes back when a stranger's hour ends, or when its report is staged.
        self.report(door, stranger(1), 1000)
        self.assertEqual(door.strangers(NOW, open_ranges=WINDOW), 2)
        if own.range == fourth.range:
            self.assertEqual(self.serve(door, fourth, strangers=3), TAKEN)
            self.assertEqual(door.live(NOW)[own.range], own)
            fourth = piece(stranger(4), 1004)
        self.assertIs(self.serve(door, fourth, strangers=3), True)
        self.assertEqual(door.strangers(NOW, open_ranges=WINDOW), 3)
        self.assertEqual(door.strangers(NOW + HOUR, open_ranges=WINDOW), 0)
        # A range that left the chain window (claimed by a Gold) no longer counts either.
        self.assertEqual(door.strangers(NOW, open_ranges=WINDOW - {1001}), 2)

    def test_proven_work_passes_outside_the_quota(self):
        door = self.store()
        self.assertIs(self.serve(door, piece(stranger(1), 1000), strangers=1), True)
        self.assertEqual(self.serve(door, piece(stranger(2), 1001), strangers=1), FULL)
        proven = piece(MINER, 1002)
        self.assertIs(self.serve(door, proven, strangers=1, proven=True), True)
        self.assertEqual(self.origins(door)[(MINER, 1002)], SERVED_PROVEN)
        self.assertEqual(door.strangers(NOW, open_ranges=WINDOW), 1, "proven work is not counted")
        # A closed door for strangers still serves proven work.
        self.assertIs(self.serve(door, piece(OTHER, 1003), strangers=0, proven=True), True)

    def test_a_hundred_fresh_keys_through_one_door(self):
        # Audit B2 through a door: 100 new identities get the quota, not the pool.
        door = self.store()
        verdicts = [self.serve(door, piece(stranger(index + 1), 1000 + index)) for index in range(100)]
        self.assertEqual(verdicts.count(True), 20)
        self.assertEqual(verdicts.count(FULL), 80)
        free = [number for number in sorted(WINDOW)[:100] if number not in door.live(NOW)]
        self.assertEqual(len(free), 80)

    def test_draw_for_a_served_owner(self):
        class Lowest:
            def choice(self, pool):
                return min(pool)
        door = self.store(rng=Lowest())
        window = sorted(WINDOW)
        self.assertIs(self.serve(door, piece(OTHER, 1000)), True)
        self.assertEqual(door.draw(window, NOW, owner=MINER), 1001, "another owner's range is skipped")
        self.assertEqual(door.draw(window, NOW, owner=MINER, exclude={1001, 1002}), 1003,
                         "ranges the miner says it computed elsewhere are skipped")
        self.report(door, MINER, 1003)
        self.assertEqual(door.draw(window, NOW, owner=MINER, exclude={1001, 1002}), 1004)


class SignedMessage(unittest.TestCase):
    """D. A Light Miner signs the very message of a node's own reservation: owner = issuer, the genesis
    self-reservation identity as epoch reference, the range as ordinal (Core VerifyGoldSelfReservation).
    The pinned values of tests/test_self_reservations.py (test_message_matches_core) cover the bytes."""

    def test_the_lease_names_the_owner_as_its_own_issuer(self):
        from base64 import b64encode
        owner = "0014751e76e8199196d454941c45d1b3a323f1433bd6"
        signature = b64encode(bytes(range(65))).decode("ascii")
        item = SelfReservation(CHAIN, owner, 7, "b2" * 32, NOW + HOUR, "07" * 16, signature)
        lease = bytes.fromhex(item.lease_wire())
        self.assertEqual(int.from_bytes(lease[:8], "little"), NOW + HOUR)
        self.assertEqual(lease[8:8 + 23], bytes([22]) + bytes.fromhex(owner))
        self.assertEqual(int.from_bytes(lease[-8:], "little"), 7)
        self.assertEqual(item.challenge(), reservation_challenge(CHAIN, "b2" * 32, 7, owner, "07" * 16, NOW + HOUR))


if __name__ == "__main__":
    unittest.main()
