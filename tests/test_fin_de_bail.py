"""End of a lease (20 Dec 2026, synergy Claude + Astra; bench zero-doublon10 on ALEX).

A Light Miner reported range 48 at its door D and took range 5. A, B and C never received the report (on a
report-audited chain a report is valid only on the head it was signed on, and a block came first): they still held
its lease on 48 and kept its new ticket waiting, so range 5 was free for anyone there. The owner now signs the end of
its exact lease once its report is staged (self_reservations.LeaseEnd, Astra's amendment): every node that holds
that very lease frees the owner's worker at once. The lease still holds its range against every later rival until its
own hour E (nobody computes a reported range again), and an earlier rival is ranked exactly as without the end.

Astra's review (NO-GO, then these tests):
- the end is signed inside the Work envelope the native signer accepts;
- the node that keeps an end announces it (its own verify accepts the very end it keeps);
- the same verdicts whatever the order of arrival, tested through receive only;
- the origin door keeps an end only for the report it holds; the miner sends it in the background, bound to no head;
- a full node ends the lease of its own miner itself.
Decisive test: same owner, same range, same request, two successive generations: the end of the first never frees
the second.
"""
from base64 import b64encode
from contextlib import closing
from hashlib import sha256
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
from gold_audit_proof import GoldReport
from gold_chain_rules import SELF_RESERVATION_RULES
from self_reservations import (EXPIRED, HOUR, STALE, LeaseEnd, SelfReservation, SelfReservations, lease_end_challenge,
                               reservation_challenge)
from ticket_intent import CHALLENGE_TAG

CHAIN = "a1" * 32
OWNER_ONE = "0014751e76e8199196d454941c45d1b3a323f1433bd6"
OWNER_TWO = "0014" + "22" * 20
COUNT, SCIENCE = "c5" * 32, "d6" * 32
NOW = 1_800_000_000


def fake_sign(actor, challenge):
    return b64encode(sha256((actor + "|" + challenge).encode()).digest()).decode("ascii")


def fake_verify(actor, signature, challenge):
    return signature == fake_sign(actor, challenge)


def request_for(number):
    return sha256(b"request" + number.to_bytes(8, "little")).hexdigest()


def piece(owner, number, deadline, generation="01" * 16):
    request = request_for(number)
    return SelfReservation(CHAIN, owner, number, request, deadline, generation,
                           fake_sign(owner, reservation_challenge(CHAIN, request, number, owner, generation, deadline)))


def identity_of(lease):
    return GoldReport(CHAIN, lease.request, lease.range, 0, lease.owner, COUNT, SCIENCE).identity[::-1].hex()


def end_of(lease, signer=None, report=None):
    report = identity_of(lease) if report is None else report
    return LeaseEnd(lease, report, fake_sign(signer or lease.owner, lease_end_challenge(lease, report)))


def stage_report(store, lease, proof=None):
    """The report of this lease staged at this node, as the Gold settlement keeps it (same database)."""
    with closing(sqlite3.connect(store.path)) as db, db:
        db.execute("""CREATE TABLE IF NOT EXISTS compact_gold_reports (genesis TEXT NOT NULL, request_id TEXT NOT NULL,
            plan_anchor TEXT NOT NULL, range_hex TEXT NOT NULL, round INTEGER NOT NULL, actor_script TEXT NOT NULL,
            count_root TEXT NOT NULL, scientific_root TEXT NOT NULL, parent TEXT NOT NULL, signature TEXT NOT NULL,
            PRIMARY KEY (genesis, request_id))""")
        db.execute("""CREATE TABLE IF NOT EXISTS compact_gold_assignments (genesis TEXT NOT NULL,
            request_id TEXT NOT NULL, proof TEXT NOT NULL, PRIMARY KEY(genesis,request_id))""")
        db.execute("INSERT INTO compact_gold_reports VALUES (?,?,?,?,?,?,?,?,?,?)",
                   (CHAIN, lease.request, "a" * 64, f"{lease.range:016x}", 0, lease.owner, COUNT, SCIENCE, "0" * 64, "s"))
        db.execute("INSERT INTO compact_gold_assignments VALUES (?,?,?)",
                   (CHAIN, lease.request, lease.lease_wire() if proof is None else proof))


class Clocked(unittest.TestCase):
    def setUp(self):
        self.folder = tempfile.TemporaryDirectory()
        self.addCleanup(self.folder.cleanup)
        self.count = 0
        self.now = NOW

    def store(self, rng=None):
        self.count += 1
        return SelfReservations(os.path.join(self.folder.name, f"node{self.count}.sqlite"), CHAIN, fake_verify,
                                rules=SELF_RESERVATION_RULES, clock=lambda: self.now, rng=rng)


class LeaseEndTest(Clocked):
    def test_the_end_is_signed_inside_the_work_envelope(self):
        # The native signer signs only PGN/UNAPPROVED/SCRIPT-WORK/1:<64 hex> (native_work_signer.cpp).
        lease = piece(OWNER_ONE, 1000, NOW + HOUR)
        challenge = lease_end_challenge(lease, identity_of(lease))
        prefix, _, digest = challenge.partition(":")
        self.assertEqual(prefix, CHALLENGE_TAG)
        self.assertEqual(len(digest), 64)
        int(digest, 16)
        other = piece(OWNER_ONE, 1000, NOW + HOUR, "02" * 16)
        self.assertNotEqual(challenge, lease_end_challenge(other, identity_of(other)), "bound to the exact lease")

    def test_the_end_of_its_lease_frees_its_owner_before_the_block(self):
        store = self.store()
        old = piece(OWNER_ONE, 1000, NOW + HOUR - 600)
        self.assertIs(store.receive(old, NOW), True)
        new = piece(OWNER_ONE, 1001, NOW + HOUR)
        opened = {1000, 1001}
        self.assertIs(store.judge(new, NOW + 30, open_ranges=opened), False, "before the end: its lease holds it")
        end = end_of(old)
        self.now = NOW + 20
        self.assertIs(store.judge_end(end), True)
        self.assertIs(store.end(end), True)
        self.now = NOW + 30
        self.assertIs(store.judge(new, NOW + 30, open_ranges=opened), True)
        self.assertIs(store.receive(new, NOW + 30, open_ranges=opened), True)
        self.assertEqual(store.own_range(OWNER_ONE, NOW + 30), 1001, "its worker holds the new ticket only")
        self.assertEqual(store.live(NOW + 30), {1000: old, 1001: new}, "the reported range stays held until its E")
        window = list(range(1000, 1010))
        self.assertNotIn(1000, store.available(window, NOW + 30, owner=OWNER_TWO), "nobody computes it again")
        late = piece(OWNER_TWO, 1000, NOW + HOUR + 60)
        self.assertIs(store.receive(late, NOW + 30, open_ranges=opened), True)
        self.assertTrue(store.lost(late, NOW + 30), "a later rival still loses to the ended lease")
        self.assertEqual([e.lease for e in store.ended(NOW + 30)], [old], "announced until E")
        self.now = old.deadline
        self.assertEqual(store.ended(), [])

    def test_an_ended_lease_beats_a_rival_of_the_same_second_after_its_owner_moved_on(self):
        """Bench zero-doublon77, ticket 1318: the first reported it and took its next ticket, which removes its row;
        the second, which held it ahead, was told that it was its own and computed it again."""
        store = self.store()
        first, second = piece(OWNER_ONE, 1000, NOW + HOUR), piece(OWNER_TWO, 1000, NOW + HOUR + 1)
        for lease in (second, first):
            self.assertIs(store.receive(lease, NOW + 1), True)
        self.assertTrue(store.lost(second, NOW + 1))
        self.assertIs(store.end(end_of(first), NOW + 2), True)
        stage_report(store, first)
        self.assertIs(store.receive(piece(OWNER_ONE, 1001, NOW + HOUR + 3), NOW + 3), True)
        self.assertTrue(store.lost(second, NOW + 3))
        self.assertFalse(store.is_live(second, NOW + 3))
        self.assertIsNone(store.own_range(OWNER_TWO, NOW + 3), "its card draws another ticket")

    def test_the_end_of_one_lease_never_frees_another(self):
        store = self.store()
        first = piece(OWNER_ONE, 1000, NOW + HOUR - 600, "01" * 16)
        self.assertIs(store.receive(first, NOW), True)
        self.assertIs(store.end(end_of(first), NOW + 10), True)
        # Past the first lease's hour E, the same owner holds the same range again: same request, a new generation.
        later = self.now = first.deadline + 5
        second = piece(OWNER_ONE, 1000, later + HOUR, "02" * 16)
        self.assertEqual(second.request, first.request)
        self.assertIs(store.receive(second, later), True)
        nxt = piece(OWNER_ONE, 1001, later + HOUR + 10, "03" * 16)
        self.assertIs(store.judge(nxt, later + 10, open_ranges={1000, 1001}), False, "the second lease still holds it")
        self.assertIs(store.judge_end(end_of(first), later), STALE)
        forged = LeaseEnd(second, identity_of(second), end_of(first).signature)
        self.assertIs(store.judge_end(forged, later), False)

    def test_same_verdicts_whatever_the_order_of_arrival(self):
        # X holds 48 on two nodes; Y signed 48 thirty seconds before X. A: end of X, then Y. B: Y, then end of X.
        x = piece(OWNER_ONE, 48, NOW + HOUR)
        y = piece(OWNER_TWO, 48, NOW + HOUR - 30)
        a, b = self.store(), self.store()
        for node in (a, b):
            self.assertIs(node.receive(x, NOW), True)
        self.assertIs(a.end(end_of(x), NOW + 1), True)
        self.assertIs(a.receive(y, NOW + 2), True, "an earlier rival is ranked as without the end")
        self.assertIs(b.receive(y, NOW + 1), True)
        self.assertIs(b.end(end_of(x), NOW + 2), True, "kept even while the lease loses: it never moves the ranking")
        for node in (a, b):
            self.assertEqual(node.live(NOW + 3)[48], y)
            self.assertIsNone(node.own_range(OWNER_ONE, NOW + 3))
        nxt = piece(OWNER_ONE, 49, NOW + HOUR + 5, "05" * 16)
        self.assertEqual([node.judge(nxt, NOW + 4, open_ranges={48, 49}) for node in (a, b)], [True, True])
        for node in (a, b):
            self.assertIs(node.receive(nxt, NOW + 4, open_ranges={48, 49}), True)
        # Y's hour ends 30 s before X's: no node brings X back to 48 (Astra's reproduction).
        self.now = y.deadline
        for node in (a, b):
            self.assertEqual(node.own_range(OWNER_ONE, y.deadline), 49)
            self.assertEqual(node.live(y.deadline)[48], x, "the ended lease holds 48 again, for nobody")
            self.assertNotIn(48, node.available(list(range(40, 60)), y.deadline, owner=OWNER_TWO))

    def test_the_node_that_keeps_an_end_announces_it(self):
        store = self.store()
        lease = piece(OWNER_ONE, 1000, NOW + HOUR)
        self.assertIs(store.receive(lease, NOW), True)
        end = end_of(lease)
        self.assertIs(store.end(end, NOW), True)
        self.assertIs(store.judge_end(end, NOW + 1), True, "its own verify accepts the very end it keeps")
        self.assertIs(store.end(end, NOW + 1), True, "kept again without a second row")
        self.assertEqual(len(store.ended(NOW + 1)), 1)
        other = end_of(lease, report="e7" * 32)
        self.assertIs(store.judge_end(other, NOW + 1), STALE, "another end of the same lease is refused")

    def test_a_neighbour_door_serves_the_next_ticket_after_an_end(self):
        # A neighbour that got the end of 48 but not the report, then X's lease 49 (Astra's reproduction).
        store = self.store()
        old = piece(OWNER_ONE, 48, NOW + HOUR - 600)
        self.assertIs(store.receive(old, NOW), True)
        self.assertIs(store.end(end_of(old), NOW + 1), True)
        nxt = piece(OWNER_ONE, 49, NOW + HOUR)
        self.assertIs(store.receive(nxt, NOW + 2, open_ranges={48, 49}), True)
        self.assertEqual(store.own_range(OWNER_ONE, NOW + 2), 49)
        self.assertEqual(store.serve(old, NOW + 3, open_ranges={48, 49}, strangers=20), EXPIRED, "48 is done")
        self.assertIs(store.serve(nxt, NOW + 3, open_ranges={48, 49}, strangers=20), True, "49 is served")
        self.assertEqual(store.held(OWNER_ONE, NOW + 3), nxt)
        window = list(range(40, 60))
        for owner in (OWNER_ONE, OWNER_TWO):
            self.assertNotIn(48, store.available(window, NOW + 3, owner=owner), "48 is drawn by nobody until its E")

    def test_a_forged_end_is_refused(self):
        store = self.store()
        lease = piece(OWNER_ONE, 1000, NOW + HOUR)
        self.assertIs(store.receive(lease, NOW), True)
        self.assertIs(store.judge_end(end_of(lease, signer=OWNER_TWO), NOW), False)
        self.assertIs(store.end(end_of(lease, signer=OWNER_TWO), NOW), False)
        self.assertEqual(store.ended(NOW), [])

    def test_an_end_that_comes_before_its_lease_waits_for_it(self):
        store = self.store()
        lease = piece(OWNER_ONE, 1000, NOW + HOUR)
        self.assertIsNone(store.judge_end(end_of(lease), NOW), "judged again when the lease arrives")
        self.assertIs(store.receive(lease, NOW), True)
        self.assertIs(store.end(end_of(lease), NOW), True)

    def test_the_origin_door_ends_the_lease_it_already_retired(self):
        # At the origin door the report is staged: the owner's next ticket retires the reported lease at once.
        store = self.store()
        old = piece(OWNER_ONE, 1000, NOW + HOUR - 600)
        self.assertIs(store.receive(old, NOW), True)
        stage_report(store, old)
        new = piece(OWNER_ONE, 1001, NOW + HOUR)
        self.assertIs(store.receive(new, NOW + 10, open_ranges={1000, 1001}), True)
        self.assertNotIn(1000, store.live(NOW + 10))
        self.assertIs(store.end(end_of(old), NOW + 11), True, "the exact lease it retired still ends")
        self.assertEqual([e.lease for e in store.ended(NOW + 11)], [old])

    def test_an_over_lease_end_is_stale(self):
        store = self.store()
        lease = piece(OWNER_ONE, 1000, NOW + 10)
        self.assertIs(store.receive(lease, NOW), True)
        self.assertIs(store.judge_end(end_of(lease), NOW + 10), STALE)

    def test_the_staged_report_names_the_exact_lease(self):
        store = self.store()
        lease = piece(OWNER_ONE, 1000, NOW + HOUR)
        self.assertIsNone(store.staged_report(lease))
        stage_report(store, lease)
        self.assertEqual(store.staged_report(lease), identity_of(lease))
        self.assertIsNone(store.staged_report(piece(OWNER_ONE, 1000, NOW + HOUR, "02" * 16)), "another lease")
        self.assertIsNone(store.staged_report(piece(OWNER_TWO, 1000, NOW + HOUR)), "another owner")
        with closing(sqlite3.connect(store.path)) as db, db:
            db.execute("DELETE FROM compact_gold_assignments")
        self.assertIsNone(store.staged_report(lease), "a missing proof is no proof")

    def test_the_wire_form_is_exact(self):
        end = end_of(piece(OWNER_ONE, 1000, NOW + HOUR))
        self.assertEqual(LeaseEnd.from_wire(end.wire(), CHAIN), end)
        for bad in ({**end.wire(), "extra": 1}, {"lease": end.wire()["lease"], "report": "zz", "signature": "s"}):
            with self.assertRaises(ValueError):
                LeaseEnd.from_wire(bad, CHAIN)
        with self.assertRaises(ValueError):
            LeaseEnd.from_wire(end.wire(), "b2" * 32)


class TheDoorAndTheNode(Clocked):
    def service(self, store, signer=None):
        from relay_self_reservations import SelfReservationService
        assignments = SimpleNamespace(self_store=lambda genesis: store, self_signer=lambda genesis: signer)
        service = SelfReservationService(SimpleNamespace(genesis=CHAIN, ticket_assignments=assignments))
        self.announced = []
        service.announce = lambda: self.announced.append(1)
        return service

    def test_the_door_keeps_an_end_only_for_the_report_it_holds(self):
        store = self.store()
        lease = piece(OWNER_ONE, 1000, NOW + HOUR)
        self.assertIs(store.receive(lease, NOW), True)
        service = self.service(store)
        end = end_of(lease)
        self.assertEqual(service.end({"end": end.wire()}), {"kept": False, "refusal": "no-report"})
        stage_report(store, lease)
        self.assertEqual(service.end({"end": end_of(lease, report="e7" * 32).wire()}),
                         {"kept": False, "refusal": "no-report"}, "the end of another report")
        self.assertEqual(service.end({"end": end.wire(), "head_hash": "ab" * 32}), {"kept": True}, "no head needed")
        self.assertEqual(self.announced, [1])

    def test_a_full_node_ends_the_lease_of_its_own_miner(self):
        store = self.store()
        lease = piece(OWNER_ONE, 1000, NOW + HOUR)
        self.assertIs(store.receive(lease, NOW), True)
        stage_report(store, lease)
        signer = SimpleNamespace(script=OWNER_ONE, sign=fake_sign)
        service = self.service(store, signer)
        self.assertIsNone(service.own_report_staged(lease.request, 1000, OWNER_TWO, lease.lease_wire()),
                          "never another owner's lease")
        import threading
        gate = threading.Event()
        signer.sign = lambda actor, challenge: (gate.wait(10), fake_sign(actor, challenge))[1]
        worker = service.own_report_staged(lease.request, 1000, OWNER_ONE, lease.lease_wire())
        self.assertIsNone(service.own_report_staged(lease.request, 1000, OWNER_ONE, lease.lease_wire()),
                          "one end per lease at a time")
        gate.set()
        worker.join(10)
        self.assertEqual(store.ended(NOW), [end_of(lease)])
        self.assertEqual(self.announced, [1])

    def test_the_relay_kind_accepts_the_end_it_publishes(self):
        from relay_self_reservations import ReservationEndKind
        store = self.store()
        lease = piece(OWNER_ONE, 1000, NOW + HOUR)
        self.assertIs(store.receive(lease, NOW), True)
        kind = ReservationEndKind(self.service(store))
        self.assertIs(store.end(end_of(lease), NOW), True)
        [data] = kind.pieces()
        self.assertIs(kind.verify(data), True, "published, never refused by its own node")
        kind.deliver(data)  # idempotent
        other = self.store()
        self.assertIsNone(ReservationEndKind(self.service(other)).verify(data), "unknown lease: held, judged later")
        self.assertIs(other.receive(lease, NOW), True)
        self.assertIs(ReservationEndKind(self.service(other)).verify(data), True)


def _door_client(lwc):
    class Alone(lwc.LightWorkClient):
        door_dialogue = True  # a Light Miner alone on an issuer-free chain
        END_RETRIES = (0, 0, 0)
    client = Alone.__new__(Alone)
    client.genesis = CHAIN
    client._gateways = ("door",)
    client._preferred = "door"
    client._door_signer = lambda challenge: fake_sign(OWNER_ONE, challenge)
    return client


def _report(lease):
    return GoldReport(CHAIN, lease.request, lease.range, 0, lease.owner, COUNT, SCIENCE, lease.lease_wire())


class TheMinerSignsTheEndOfItsLease(unittest.TestCase):
    """The miner side: once its report is staged at its door, the Light Miner signs and sends the end."""

    def test_the_end_is_signed_over_the_exact_lease_and_sent_in_the_background(self):
        import time
        import light_work_client as lwc
        lease = piece(OWNER_ONE, 1000, int(time.time()) + HOUR)
        client = _door_client(lwc)
        sent = []

        def at(gateway, method, route, schema, payload):
            sent.append((gateway, route, payload))
            time.sleep(0.2)
            return {"end": {"kept": True}}
        client._exchange_at = at
        worker = client._door_end(_report(lease), "d5" * 32, "door")
        self.assertIsNone(client._door_end(_report(lease), "d5" * 32, "door"), "once per lease")
        worker.join(10)
        self.assertEqual(len(sent), 1)
        gateway, route, payload = sent[0]
        self.assertEqual((gateway, route, set(payload)), ("door", "/v1/self-reservation-end", {"end"}), "no head")
        end = LeaseEnd.from_wire(payload["end"], CHAIN)
        self.assertEqual((end.lease, end.report), (lease, identity_of(lease)))
        self.assertTrue(fake_verify(OWNER_ONE, end.signature, end.challenge()))

    def test_an_unknown_lease_is_tried_again_an_older_door_never_stops_the_miner(self):
        import time
        import light_work_client as lwc
        lease = piece(OWNER_ONE, 1000, int(time.time()) + HOUR)
        client = _door_client(lwc)
        answers = [{"end": {"kept": False, "refusal": "unknown"}}, lwc.WorkConnectionError("HTTP 404"),
                   {"end": {"kept": True}}]
        calls = []

        def at(*args):
            calls.append(1)
            answer = answers.pop(0)
            if isinstance(answer, Exception):
                raise answer
            return answer
        client._exchange_at = at
        client._door_end(_report(lease), "d5" * 32, "door").join(10)
        self.assertEqual(len(calls), 3)
        answers[:] = [lwc.WorkConnectionError("HTTP 404")] * 3
        client._door_end(_report(lease), "d5" * 32, "door").join(10)  # gives up quietly, no exception
        self.assertEqual(len(calls), 6)

    def test_a_busy_signer_is_asked_again_and_its_signature_kept(self):
        import time
        import light_work_client as lwc
        lease = piece(OWNER_ONE, 1000, int(time.time()) + HOUR)
        client = _door_client(lwc)
        signed = []

        def sign(challenge):
            signed.append(1)
            if len(signed) == 1:
                raise TimeoutError("the wallet is busy")
            return fake_sign(OWNER_ONE, challenge)
        client._door_signer = sign
        answers = [{"end": {"kept": False, "refusal": "unknown"}}, {"end": {"kept": True}}]
        client._exchange_at = lambda *args: answers.pop(0)
        client._door_end(_report(lease), "d5" * 32, "door").join(10)
        self.assertEqual((len(signed), answers), (2, []), "signed again once, then the same signature is sent twice")

    def test_the_route_is_open_to_light_miners(self):
        from loopback_http import LIGHT_DOOR_OPERATIONS, LIGHT_MINER_ROUTES, POST_OPERATIONS
        self.assertEqual(POST_OPERATIONS["/v1/self-reservation-end"], "self_reservation_end")
        self.assertIn("/v1/self-reservation-end", LIGHT_MINER_ROUTES & LIGHT_DOOR_OPERATIONS)
        import planned_work_gateway
        self.assertTrue(callable(getattr(planned_work_gateway.PlannedWorkGateway, "self_reservation_end", None)))
        import work_relay
        self.assertIn("reservation-end", work_relay.URGENT_KINDS)


if __name__ == "__main__":
    unittest.main()
