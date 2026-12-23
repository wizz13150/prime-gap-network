"""Expiry through the real reservation, report and batch paths. In-memory SQLite and simulated Core."""

from base64 import b64encode
from hashlib import sha256
from io import BytesIO
import json
from pathlib import Path
import sqlite3
import sys
from threading import Lock
from types import SimpleNamespace
import unittest
from unittest.mock import patch

SOURCE = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(SOURCE / d) for d in ("src/engine/gold", "src/engine/runtime_host", "src/protocol")]

from autonomous_rounds import AutonomousRounds
from gold_audit_proof import GoldReport
from gold_chain_rules import AUTONOMOUS_AUDIT_RULES
from light_gateway import CoreObservationError, HeadChanged, InvalidScope
from light_ticket_cycle import LightTicketCycle
from open_ticket_assignments import OpenTicketAssignments
from planned_gold_settlement import PlannedGoldSettlement
from light_work_client import LightReservations, LightWorkClient
from relay_reports import ReportKind, encode_report
from relay_self_reservations import LightDoor, ReservationKind, SearchedKind, add_self_reservation_kind
from self_reservations import BACKDATED, EXPIRED, HOUR, SKEW, STALE, SelfReservation, lane_request, reservation_challenge
from ticket_intent import _id, _script, _tagged_hash


CHAIN = "61589578f155ffb8dd337592e76a11519a726e7154845296afd6a4e18180b37c"
ANCHOR, PARENT, BLOCK, FORK = ("aa" * 32, "11" * 32, "22" * 32, "33" * 32)
ALICE, BOB, CAROL = "0014" + "12" * 20, "0014" + "34" * 20, "0014" + "56" * 20
UNIQUE = SimpleNamespace(unique_tickets_active=lambda height: True)  # one report settled per range
ISSUE = 1_800_000_000
HOLES = (26, 59, 70, 91)


def sign(actor, challenge):
    return b64encode(sha256((actor + challenge).encode()).digest()).decode()


def verify(actor, signature, challenge):
    return sign(actor, challenge) == signature


def reservation(number, actor=ALICE, issued=ISSUE):
    request = lane_request(CHAIN, ANCHOR, number)
    generation = f"{issued:032x}"
    msg = reservation_challenge(CHAIN, request, number, actor, generation, issued + HOUR)
    return SelfReservation(CHAIN, actor, number, request, issued + HOUR, generation, sign(actor, msg))


class Gateway:
    genesis = CHAIN
    archive_free_gold = True
    early_audit_challenges = None

    def __init__(self, path, clock):
        self.tip = PARENT
        self.window = [*HOLES, 38, 101]
        self.mode = "lowest_unsearched"
        self.roots, self.audits = {}, {}
        self.signer = SimpleNamespace(script=ALICE, chain=CHAIN, sign=sign, verify=verify)
        self.ticket_assignments = OpenTicketAssignments(path, self.signer, clock=clock, epoch_issuer=self.signer)
        self.gold_settlement = PlannedGoldSettlement(self, path)
        self.service = add_self_reservation_kind(None, self)

    def _head(self):
        return dict(ready=True, genesis=CHAIN, head_hash=self.tip, head_height=21 if self.tip == PARENT else 22)

    def _ready_head(self, tip, operation):
        if tip != self.tip:
            raise HeadChanged(operation)
        return self._head()

    def _call(self, method, args):
        if method == "getpgngoldticketplan":
            if len(args) == 6:  # is a claim valid on these ranges? This chain ends with its window.
                assert args[:5] == [self.tip, None, False, False, None]
                return dict(head_hash=self.tip, self_admitted=[n for n in args[5] if int(n) in self.window])
            assert args == [self.tip, None, False, True]
            return dict(head_hash=self.tip, anchor=ANCHOR, ticket_rule="self_reservation",
                        self_draw_from=self.mode, self_reservation_window=list(map(str, self.window)))
        if method == "getpgnworkview":
            assert args == ["tickets", 0, 100]
            return dict(schema="PGN_WORK_VIEW_V1", kind="tickets", offset=0, limit=100,
                        state=dict(genesis=CHAIN, bestblockhash=self.tip, lease_offset=0,
                                   active_lease_count=0, leases=[]))
        if method == "getpgnauditstate":
            assert args[4] == self.tip and 1 <= args[1] == len(args[3]) <= 100
            return [dict(request_id=k, audited=self.audits[k]) for k in args[3] if k in self.audits]
        if method == "getblockheader":
            assert args == [PARENT]
            return dict(height=21, confirmations=1 if self.tip == PARENT else 2)
        if method == "getblockhash":
            assert args == [22]
            return self.tip
        if method == "getblock":
            root = self.roots.get(args[0], "be" * 32)
            script = self.gold_settlement.batches._ROOT_PREFIX + root
            return {"tx": [{"vout": [{"scriptPubKey": {"hex": script}}]}]}
        if method == "decodescript":
            return {"address": args[0]}
        if method == "verifymessage":
            return verify(*args)
        raise AssertionError(method)

    def planned_work(self, payload):
        number = int.from_bytes(bytes.fromhex(payload["assigned_ticket"])[-8:], "little")
        return dict(self._head(), work=dict(request_id=lane_request(CHAIN, ANCHOR, number),
                                            range=str(number), start="0", end="100"))


class Expiry(unittest.TestCase):
    def setUp(self):
        self.now = ISSUE
        self.path = "file:m11?mode=memory&cache=shared"
        self.db = sqlite3.connect(self.path, uri=True)
        self.addCleanup(self.db.close)
        self.assertEqual(self.db.execute("PRAGMA database_list").fetchone()[2], "")
        connect = sqlite3.connect
        self.enterContext(patch.object(sqlite3, "connect",
                                       lambda path, **kw: connect(path, uri=True, **kw)))
        self.restart()

    def restart(self):
        self.g = Gateway(self.path, lambda: self.now)
        self.service = self.g.service
        self.store = self.service.store
        self.settlement = self.g.gold_settlement

    def payload(self, piece):
        claim = GoldReport(CHAIN, piece.request, piece.range, 0, piece.owner, "44" * 32,
                           "55" * 32, piece.lease_wire())
        return dict(anchor=ANCHOR, actor_script=piece.owner, round=0, head_hash=self.g.tip,
                    count_root=claim.count_root, scientific_root=claim.scientific_root,
                    assigned_ticket=piece.lease_wire(), signature=sign(piece.owner, claim.challenge(self.g.tip)))

    def stage(self, piece):
        self.assertTrue(self.settlement.stage_report(self.payload(piece))["report_staged"])
        return piece

    def batch(self, piece):
        prepared = self.settlement.batches.prepare(dict(head_hash=PARENT, request_id=piece.request))
        return prepared["commitment"]

    def archive(self):
        return self.db.execute("SELECT proof,deadline,evidence FROM expired_self_reports ORDER BY request_id").fetchall()

    def candidates(self):
        window = self.service.window()[2]
        return [i for i in HOLES if i in window and self.store.draw([i]) == i]

    def test_m10_empty_active_then_expired_with_one_inclusion(self):
        self.assertEqual(self.candidates(), list(HOLES))
        ticket60 = self.stage(reservation(59))
        self.g.roots[BLOCK] = self.batch(ticket60)
        for i in (26, 70, 91):
            self.stage(reservation(i))
        self.now += HOUR - 1
        self.assertEqual(self.candidates(), [])
        self.now += 3 * 86400
        self.g.tip = BLOCK
        self.assertFalse(self.store.live())
        self.assertEqual(self.candidates(), [26, 70, 91])
        self.assertEqual(len(self.archive()), 3)
        self.assertEqual(self.settlement.batches.report_place(ticket60.request, ALICE, 22)["block"], BLOCK)
        self.stage(reservation(26, BOB, self.now))
        self.assertEqual(self.candidates(), [70, 91])

    def test_undated_hints_inherited_and_received_by_empty_neighbour(self):
        relay = SearchedKind(self.service)
        with self.db:
            self.db.executemany("INSERT INTO searched_hints VALUES (?,?)", [(CHAIN, str(i)) for i in HOLES])
        data = relay.encode(HOLES)
        self.assertEqual(relay.verify(data), STALE)
        relay.deliver(data)
        self.assertEqual(self.store.hinted(), set())
        self.assertEqual(relay.pieces(), [])
        rng = self.enterContext(patch.object(self.store.rng, "choice", side_effect=min))
        self.assertEqual(self.store.draw(self.g.window), 26)
        self.assertTrue(set(HOLES).issubset(rng.call_args.args[0]))

    def reassign(self, actor):
        old = self.stage(reservation(38))
        self.g.window = [38]
        self.now = old.deadline - 1
        self.assertEqual(self.service.window()[2], (38,))
        self.assertIsNone(self.store.draw([38]))
        self.now += 1
        if actor == ALICE:
            new = self.service.reserve()
        else:
            self.service.window()
            new = reservation(38, actor, self.now)
            self.assertTrue(self.store.receive(new))
        self.assertEqual(new.request, old.request)
        self.assertEqual(new.issued, old.deadline)
        self.assertNotEqual(new.generation, old.generation)
        self.assertEqual(self.archive()[0][:2], (old.lease_wire(), old.deadline))
        self.assertEqual(self.store.receive(old), STALE)
        self.assertEqual(self.store.serve(old, open_ranges={38}, strangers=1), EXPIRED)
        with self.assertRaises(InvalidScope):
            self.stage(old)
        self.stage(new)
        self.stage(new)
        with self.assertRaises(InvalidScope):
            self.stage(old)
        self.assertEqual(self.db.execute("SELECT proof FROM compact_gold_assignments").fetchone(), (new.lease_wire(),))

    def test_range_38_same_owner(self):
        self.reassign(ALICE)

    def test_range_38_different_owner(self):
        self.reassign(BOB)

    def audits(self, requests):
        """What this node knows of the audits: the requests whose two audits are done."""
        self.g.open_audits = SimpleNamespace(autonomous=SimpleNamespace(
            audited_reports=lambda: requests, placed_ranges=lambda tip: frozenset()))

    def block_holds(self, piece, answers=()):
        """A block holds the report of this ticket; its audits known here are these."""
        rounds = AutonomousRounds.__new__(AutonomousRounds)
        report = SimpleNamespace(chain=CHAIN, request=piece.request, range_number=piece.range, owner=piece.owner,
                                 assigned_ticket=piece.lease_wire())
        rounds.__dict__.update(
            lock=Lock(), head=self.g.tip, height=self.g._head()["head_height"], _restored=True, prior={},
            draws={b"s": "draw"}, answers={b"s": dict.fromkeys(answers, "answer")}, pending={
                b"s": SimpleNamespace(deposit=SimpleNamespace(report=report))}, jobs={
                b"s": (SimpleNamespace(draw=SimpleNamespace(report=report)), None)})
        self.g.open_audits = SimpleNamespace(autonomous=rounds)
        self.enterContext(patch("autonomous_rounds.time.time", lambda: self.now))
        self.enterContext(patch("autonomous_rounds.rules_for", lambda chain: UNIQUE))
        return rounds

    def test_a_neighbour_keeps_the_next_reservation_of_a_returned_ticket(self):
        """Tickets 890 and 863 of bench zero-doublon76: a block held the report, its audits never came, the ticket went
        back at its hour. The neighbours refused the reservation of the next miner, and nobody stopped the third one."""
        old = self.stage(reservation(38))
        self.block_holds(old, answers=(0,))
        relay = ReservationKind(self.service)
        self.now = old.deadline - 1
        self.assertEqual(self.service.placed_ranges(PARENT), {38}, "within its hour the ticket is spent")
        self.now += 1
        first, second = reservation(38, BOB, self.now), reservation(38, CAROL, self.now + 5)
        self.assertIs(relay.verify(relay.encode(first)), True)
        relay.deliver(relay.encode(first))
        self.assertEqual(self.store.live()[38], first)
        self.now += 5
        self.assertIsNone(self.store.draw([38]), "never offered to a third miner")
        self.assertTrue(self.store.lost(second), "and a miner that drew it at the same time learns it lost it")

    def test_a_reservation_that_waited_for_its_owners_report_counts_from_its_arrival(self):
        """Ticket 1234 of bench zero-doublon76: C heard A's reservation in time but not yet the report of A's previous
        ticket. Judged minutes later it was refused as backdated, and C searched the ticket A had to its end."""
        relay = ReservationKind(self.service)
        previous = reservation(26, BOB)
        self.assertTrue(self.store.receive(previous))
        self.now += 600
        first = reservation(59, BOB, self.now)
        self.now += 2
        self.assertIsNone(relay.verify(relay.encode(first)), "its owner still holds its previous ticket here")
        self.now += 80
        mine = reservation(59, ALICE, self.now)
        self.assertTrue(self.store.receive(mine))
        self.assertFalse(self.store.lost(mine))
        self.now += 2 * SKEW
        self.stage(previous)
        self.assertIs(relay.verify(relay.encode(first)), True)
        relay.deliver(relay.encode(first))
        self.assertTrue(self.store.lost(mine), "the miner of this node learns that the ticket was taken")
        backdated = reservation(59, CAROL, first.issued - 1)
        self.assertEqual(relay.verify(relay.encode(backdated)), STALE, "first heard now: nothing proves its date")

    def test_an_audited_or_unread_report_of_a_block_stays_spent_past_its_hour(self):
        old = self.stage(reservation(38))
        rounds = self.block_holds(old, answers=(0, 1))
        relay = ReservationKind(self.service)
        self.now = old.deadline
        data = relay.encode(reservation(38, BOB, self.now))
        self.assertEqual(relay.verify(data), STALE, "both audits done: it waits for its block")
        self.assertEqual(rounds.placed_ranges(PARENT), {38})
        rounds.answers.clear()
        self.assertEqual(rounds.placed_ranges(PARENT), set(), "without them it went back at its hour")
        rounds.pending[b"s"].deposit.report.assigned_ticket = "00"
        self.assertEqual(rounds.placed_ranges(PARENT), {38}, "no hour to read: still spent, and nothing raised")
        rounds.pending[b"s"].deposit.report.assigned_ticket = old.lease_wire()
        rounds._restored = False
        self.assertEqual(rounds.placed_ranges(PARENT), {38})
        self.assertEqual(relay.verify(data), STALE, "audits not read back yet after a start")

    def test_a_report_audited_twice_waits_for_its_block_past_its_hour(self):
        """Alex, 7 Dec 2026: two audits passed, the ticket waits for its block and no longer expires. Tickets 201, 412 and
        472 of bench zero-doublon76 were given to a second miner because no block came for 27 minutes."""
        done, other = self.stage(reservation(26)), self.stage(reservation(59))
        self.audits(frozenset({done.request}))
        self.now += 3 * HOUR
        self.assertEqual(self.candidates(), [59, 70, 91], "only the ticket without its audits is offered again")
        self.assertEqual([proof for proof, _, _ in self.archive()], [other.lease_wire()])
        self.g.roots[BLOCK], self.g.tip = self.batch(done), BLOCK
        self.assertNotIn(26, self.candidates())
        self.assertEqual(self.settlement.batches.report_place(done.request, ALICE, 22)["block"], BLOCK)

    def test_audits_lost_with_their_branch_give_the_ticket_back(self):
        done = self.stage(reservation(26))
        self.audits(frozenset({done.request}))
        self.now += HOUR
        self.assertNotIn(26, self.candidates())
        self.audits(frozenset())
        self.assertIn(26, self.candidates())

    def test_a_node_that_just_started_gives_nothing_back_before_it_read_its_audits(self):
        self.stage(reservation(26))
        self.audits(None)
        self.now += HOUR
        with patch("planned_gold_settlement.rules_for", return_value=AUTONOMOUS_AUDIT_RULES):
            self.assertNotIn(26, self.candidates())
            self.assertEqual(self.archive(), [])
            self.audits(frozenset())
            self.assertIn(26, self.candidates())

    def test_restart_after_e_before_release(self):
        self.now += HOUR - 1
        old = self.stage(reservation(26))
        self.now += 1
        self.restart()
        self.assertIn(26, self.candidates())
        self.assertEqual(self.archive()[0][:2], (old.lease_wire(), old.deadline))
        self.restart()
        self.assertIn(26, self.candidates())
        self.assertEqual(len(self.archive()), 1)

    def test_inclusion_after_e_then_reorganisation(self):
        old = self.stage(reservation(59))
        root = self.g.roots[BLOCK] = self.batch(old)
        self.now = old.deadline + 1
        self.g.tip = BLOCK
        with self.db:
            self.settlement.batches.accept(self.db, (CHAIN, PARENT, old.request), root, BLOCK, 22)
        self.assertNotIn(59, self.candidates())
        self.assertFalse(self.archive())
        self.assertTrue(self.settlement.batches.has_canonical(old.request, self.g._head()))
        self.g.tip = FORK
        self.assertIn(59, self.candidates())
        evidence = json.loads(self.archive()[0][2])
        self.assertEqual(evidence["batches"][0][3], BLOCK)
        self.assertEqual(evidence["members"][0][3], old.request)
        self.assertEqual(evidence["places"][0][1], root)
        self.assertEqual(self.db.execute("SELECT count(*) FROM compact_gold_batches").fetchone()[0], 0)

    def test_relayed_place_alone_protects_ticket_60(self):
        old = self.stage(reservation(59))
        batches = self.settlement.batches
        fields = batches.REPORT_FIELDS
        rows = self.db.execute(f"SELECT {fields} FROM compact_gold_reports").fetchall()
        batch = batches.report_batch(CHAIN, rows, owned=True)
        self.g.roots[BLOCK] = batch.root
        self.now = old.deadline + 600
        self.g.tip = BLOCK
        batches.keep_placed(BLOCK, PARENT, 22, batch, rows, b"placed")
        self.assertFalse(batches.has_canonical(old.request, self.g._head()))
        self.assertNotIn(59, self.candidates())
        self.assertEqual(batches.report_place(old.request, ALICE, 22)["block"], BLOCK)
        self.assertFalse(self.archive())

    def test_evicted_neighbour_place_before_first_expiry_read(self):
        old = self.stage(reservation(59))
        batches = self.settlement.batches
        fields = batches.REPORT_FIELDS
        rows = self.db.execute(f"SELECT {fields} FROM compact_gold_reports").fetchall()
        batch = batches.report_batch(CHAIN, rows, owned=True)
        self.g.roots[BLOCK] = batch.root
        self.g.tip = BLOCK
        batches.keep_placed(BLOCK, PARENT, 22, batch, rows, b"placed")
        with self.db:
            self.db.execute("DELETE FROM compact_gold_report_places")
        self.now += HOUR
        self.assertNotIn(59, self.candidates())
        self.assertFalse(self.archive())
        self.assertEqual(batches.report_place(old.request, ALICE, 22)["block"], BLOCK)
        self.g.tip = FORK
        self.assertIn(59, self.candidates())
        self.assertEqual(len(self.archive()), 1)

    def test_gold_and_audit_registry_both_keys_and_degraded_window(self):
        pieces = [self.stage(reservation(n)) for n in HOLES]
        self.now += HOUR
        self.g.mode = "frontier"
        self.assertEqual(self.candidates(), [])
        self.assertFalse(self.archive())
        self.g.tip, self.g.mode = BLOCK, "lowest_unsearched"
        # Core skips a Gold and a qualified settled range before the local draw.
        self.g.window = [70, 91]
        self.g.audits[pieces[2].request] = True
        subject = _tagged_hash("PGN/GOLD/TICKET-AUDIT/1", _id(pieces[3].request) + _script(ALICE))
        self.g.audits[_tagged_hash("PGN/GOLD/CERTIFIED-BATCH-REPORT/1", _id(CHAIN) + _id(subject))] = False
        self.assertEqual(self.candidates(), [])
        self.assertEqual(self.store.spent(None), set(HOLES))
        self.assertFalse(self.archive())

    def test_rollback_restores_entire_batch_and_ack(self):
        old = self.stage(reservation(26))
        other = self.stage(reservation(70, BOB, ISSUE + 10))
        self.batch(old)
        with self.db:
            self.db.execute("INSERT INTO compact_gold_report_acks VALUES (?,?,?)", (CHAIN, old.request, "ack"))
            self.db.execute("""CREATE TRIGGER stop_archive BEFORE INSERT ON expired_self_reports
                              BEGIN SELECT RAISE(ABORT,'write failed'); END""")
        self.now = old.deadline
        with self.assertRaises((sqlite3.Error, CoreObservationError)):
            self.service.window()
        self.assertEqual(self.store.spent(None), {26, 70})
        self.assertEqual(self.db.execute("SELECT count(*) FROM compact_gold_batch_members").fetchone()[0], 2)
        self.assertEqual(self.db.execute("SELECT early_ack FROM compact_gold_report_acks").fetchone()[0], "ack")
        with self.db:
            self.db.execute("DROP TRIGGER stop_archive")
        self.assertIn(26, self.candidates())
        self.assertEqual(self.store.spent(None), {70})
        evidence = json.loads(self.archive()[0][2])
        self.assertEqual(evidence["compact_gold_report_acks"], [[CHAIN, old.request, "ack"]])
        self.assertEqual(evidence["compact_gold_reports"][0][1], old.request)
        self.assertEqual({row[3] for row in evidence["members"]}, {old.request, other.request})
        self.assertTrue(self.batch(other))

    def test_undecided_or_moving_head_is_not_an_absent_inclusion(self):
        piece = self.stage(reservation(26))
        self.now += HOUR
        self.service.store.verify = lambda *args: False
        self.assertNotIn(26, self.candidates())
        self.service.store.verify = verify
        call = self.g._call

        def unavailable(method, args):
            if method == "getpgnauditstate":
                raise CoreObservationError("busy")
            return call(method, args)

        with patch.object(self.g, "_call", unavailable):
            self.assertNotIn(26, self.candidates())
        head = self.g._head()
        with patch.object(self.g, "_head", side_effect=[head, dict(head, head_hash=FORK)]):
            with self.assertRaises(HeadChanged):
                self.service.window()
        self.assertEqual(self.store.spent(None), {piece.range})
        self.assertFalse(self.archive())

    def test_new_place_arriving_during_verification_is_preserved(self):
        piece = self.stage(reservation(26))
        self.now += HOUR
        batches = self.settlement.batches
        rows = self.db.execute(f"SELECT {batches.REPORT_FIELDS} FROM compact_gold_reports").fetchall()
        batch = batches.report_batch(CHAIN, rows, owned=True)
        self.g.roots[BLOCK] = batch.root
        self.g.tip = BLOCK

        def concurrent(*args):
            batches.keep_placed(BLOCK, PARENT, 22, batch, rows, b"placed")
            return verify(*args)

        with patch.object(self.store, "verify", concurrent):
            self.assertNotIn(26, self.candidates())
        self.assertFalse(self.archive())
        self.assertEqual(batches.report_place(piece.request, ALICE, 22)["block"], BLOCK)

    def test_receive_crossing_e_and_report_replay_after_clock_step_back(self):
        old = self.stage(reservation(26))
        self.now = old.deadline
        self.assertIn(26, self.candidates())
        self.now -= 1
        with self.assertRaises(InvalidScope):
            self.stage(old)
        def advance(*args):
            self.now += 1
            return verify(*args)
        with patch.object(self.store, "verify", advance):
            self.assertEqual(self.store.receive(old), STALE)
        self.assertFalse(self.store.live())

    def test_expired_report_never_reenters_by_relay_and_fresh_report_arrives_before_draw(self):
        old = self.stage(reservation(38))
        relay = ReportKind(self.g, clock=lambda: self.now)
        data = encode_report(CHAIN, self.payload(old))
        self.assertIs(relay.verify(data), True)
        self.now += HOUR
        self.assertEqual(relay.verify(data), STALE)
        self.stage(reservation(38, BOB, self.now))
        self.assertEqual(self.archive()[0][0], old.lease_wire())
        self.assertEqual(self.db.execute("SELECT actor_script FROM compact_gold_reports").fetchone()[0], BOB)

    def test_expired_hour_cannot_be_restored_by_relay_even_with_a_clock_step_back(self):
        old = reservation(38)
        self.assertTrue(self.store.receive(old))
        self.stage(old)
        self.now = old.deadline
        self.service.window()
        self.now -= 1
        self.assertEqual(self.store.receive(old), STALE)
        # The door refuses any new deposit older than SKEW before looking up its proof.
        self.assertEqual(self.store.serve(old, open_ranges={38}, strangers=1), BACKDATED)
        self.assertFalse(self.store.live())

    def test_light_miner_only_free_range_after_restart(self):
        old = self.stage(reservation(38, BOB))
        self.g.window = [38]
        self.g.light_door = LightDoor(clock=lambda: self.now)
        tickets = LightReservations(None, CHAIN, BOB)
        tickets.keep(old, ANCHOR)
        files = {}
        path = Path("light-reservations.json")
        tickets.path = path
        with patch("light_work_client.atomic_bytes", side_effect=files.__setitem__), patch.object(Path, "mkdir"):
            tickets.reported(old.request, old.lease_wire())
        with patch.object(Path, "is_file", return_value=True), patch.object(Path, "open", return_value=BytesIO(files[path])):
            tickets = LightReservations(Path("."), CHAIN, BOB)
        tickets.path = None
        self.assertEqual(tickets.exclusions(old.deadline - 1), ["38"])
        self.now = old.deadline
        client = object.__new__(LightWorkClient)
        client.genesis = CHAIN

        def local_exchange(gateway, route, payload, head, key):
            return (self.service.offer(payload) if key == "offer" else self.service.deposit(payload)), None

        client._door_exchange = local_exchange
        piece, _ = client._door_offer(tickets, self.g.tip, ANCHOR, BOB, lambda msg: sign(BOB, msg), self.now)
        self.assertEqual(piece.request, old.request)
        self.assertEqual(piece.issued, old.deadline)
        tickets.keep(piece, ANCHOR)
        tickets.reported(old.request, old.lease_wire())
        self.assertEqual(tickets.current(ANCHOR, self.now), piece)
        self.stage(piece)
        tickets.reported(piece.request, piece.lease_wire())
        self.assertEqual(tickets.exclusions(self.now), ["38"])

    def test_same_miner_local_commitment_retained_by_proof(self):
        cycle = object.__new__(LightTicketCycle)
        cycle.client = SimpleNamespace(genesis=CHAIN)
        cycle.script = ALICE
        cycle.verify = lambda who, challenge, signature: verify(who, signature, challenge)
        cycle.outbox = SimpleNamespace(root=Path("."))
        cycle.count_proof_helper = "unused"
        cycle._report_state_lock = Lock()
        files = {}

        def save(path, data, replace=True):
            if not replace and path in files:
                raise FileExistsError
            files[path] = json.loads(data)

        def compute(piece):
            work = dict(request_id=piece.request, ticket="39", range="38", assigned_ticket=piece.lease_wire())
            return cycle._owned_compact_report(ANCHOR, work, "aa" * 32, 0, None,
                {"computed": {"counts": [0] * 100}}, {"details_root": "55" * 32})

        helper = SimpleNamespace(count_root="44" * 32, pending_state=lambda: {"retained": True})
        with (patch("light_ticket_cycle.atomic_bytes", save),
              patch("light_ticket_cycle.read_state", side_effect=files.__getitem__),
              patch("light_ticket_cycle.time", side_effect=lambda: self.now),
              patch("light_ticket_cycle.EarlyGoldCountProof.create", return_value=helper),
              patch.object(Path, "is_file", lambda p: p in files), patch.object(Path, "mkdir")):
            old = reservation(38)
            _, path, original = compute(old)
            self.now = old.deadline
            with self.assertRaises(ValueError):
                compute(reservation(38, ALICE, self.now - 1))
            self.assertEqual(files[path], original)
            new = reservation(38, ALICE, self.now)
            _, _, renewed = compute(new)
            self.assertEqual(files[path]["assigned_ticket"], new.lease_wire())
            self.assertEqual([state for p, state in files.items() if p != path], [original])
            self.assertEqual(compute(new)[2], renewed)
            with self.assertRaises(ValueError):
                compute(old)
            self.assertEqual(files[path], renewed)

    def test_batch_becomes_canonical_after_local_release_then_leaves_again(self):
        old = self.stage(reservation(59))
        root = self.batch(old)
        self.now = old.deadline
        self.assertIn(59, self.candidates())  # no child block yet
        self.restart()
        self.g.roots[BLOCK] = root
        self.g.tip = BLOCK
        with self.assertRaises(InvalidScope):
            self.stage(reservation(59, BOB, self.now))
        self.assertNotIn(59, self.candidates())
        self.assertEqual(self.settlement.batches.report_place(old.request, ALICE, 22)["block"], BLOCK)
        self.assertFalse(self.store.live())
        self.assertEqual(self.db.execute("SELECT COUNT(*) FROM compact_gold_assignments").fetchone()[0], 0)
        with self.assertRaises(InvalidScope):
            self.stage(reservation(59, BOB, self.now))
        self.g.tip = FORK
        self.assertIn(59, self.candidates())
        self.stage(reservation(59, BOB, self.now))
        self.assertEqual(len(self.archive()), 1)

    def test_four_unplaced_reports_after_three_days_and_no_early_replacement(self):
        for number in HOLES:
            self.stage(reservation(number))
        self.now = ISSUE + HOUR - 1
        for actor in ALICE, BOB:
            with self.assertRaises(InvalidScope):
                self.stage(reservation(26, actor, self.now))
        self.assertEqual(self.store.spent(None), set(HOLES))
        self.now += 3 * 86400
        self.assertEqual(self.candidates(), list(HOLES))
        self.assertEqual(len(self.archive()), 4)
        self.stage(reservation(26, ALICE, self.now))
        self.assertNotIn(26, self.candidates())

    def test_known_gold_before_batch_index_and_retained_unreadable_proof(self):
        gold = self.stage(reservation(26))
        invalid = self.stage(reservation(91))
        with self.db:
            self.db.execute("""INSERT INTO genesis_gold_publications
                (genesis,request_id,parent,root,candidate_hash,candidate_height) VALUES (?,?,?,?,?,?)""",
                            (CHAIN, gold.request, PARENT, "aa" * 32, BLOCK, 22))
            self.db.execute("UPDATE compact_gold_assignments SET proof=? WHERE request_id=?",
                            (gold.lease_wire(), invalid.request))
        self.g.tip = BLOCK
        self.now += HOUR
        self.assertEqual(self.candidates(), [59, 70])
        self.assertFalse(self.archive())

    def test_late_neighbour_place_only_pins_the_signed_leaf(self):
        old = self.stage(reservation(59))
        batches = self.settlement.batches
        fields = batches.REPORT_FIELDS
        rows = self.db.execute(f"SELECT {fields} FROM compact_gold_reports").fetchall()
        self.now = old.deadline
        self.assertIn(59, self.candidates())
        batch = batches.report_batch(CHAIN, rows, owned=True)
        self.g.tip = BLOCK
        self.g.roots[BLOCK] = batch.root
        batches.keep_placed(BLOCK, PARENT, 22, batch, rows, b"placed")
        self.assertNotIn(59, self.candidates())
        self.assertEqual(batches.report_place(old.request, ALICE, 22)["block"], BLOCK)
        self.assertFalse(self.store.live())
        # The bounded relay index can evict a late place while its block is still canonical.
        with self.db:
            self.db.execute("DELETE FROM compact_gold_report_places")
        self.restart()
        self.g.tip = BLOCK
        self.g.roots[BLOCK] = batch.root
        self.assertNotIn(59, self.candidates())
        self.assertEqual(self.settlement.batches.report_place(old.request, ALICE, 22)["block"], BLOCK)
        self.g.tip = FORK
        self.assertIn(59, self.candidates())


if __name__ == "__main__":
    unittest.main()
