"""The network index of Beta 136: each full node counts its load, announces it signed, and adds up the others.

etat-de-l-art/indice-reseau.md, steps 1, 3 and 4, with the thresholds Alex validated on 18 Dec 2026: busy at 70 % of
the places, saturated at 90 % or when more than half of the proven nodes refuse for lack of room, unknown under 2
proven nodes. Temporary refusals never count as congestion (the "20 refused in 10 min" of 10 Dec 2026).
"""
import json
from pathlib import Path
import sys
import tempfile
import threading
from threading import BoundedSemaphore
import unittest

SOURCE = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(SOURCE / "src/engine/gold"), str(SOURCE / "src/engine/runtime_host"), str(SOURCE / "src/protocol")]
sys.dont_write_bytecode = True

import light_frames  # noqa: E402
from light_frames import LightPeers  # noqa: E402
from light_gateway import CoreObservationError, SelfReservationNotAdmitted  # noqa: E402
import loopback_http  # noqa: E402
from loopback_http import GET_OPERATIONS, LIGHT_MINER_ROUTES, work_operation_result  # noqa: E402
import network_index  # noqa: E402
from network_index import BUSY, FLUID, SATURATED, UNKNOWN, StateHold, compute  # noqa: E402
import neighbour_relay  # noqa: E402
import node_load  # noqa: E402
from node_load import NodeLoadKind, NodeLoadService, ProvenScripts, challenge, decode  # noqa: E402
import service_load  # noqa: E402
from service_load import CAUSES, SATURATION, ServiceLoad, cause_class, semaphore_in_use  # noqa: E402
from work_relay import STALE, WorkRelay  # noqa: E402

GENESIS = "a" * 64
OWNER = "0014" + "11" * 20


class Clock:
    def __init__(self, now=1_000_000.0):
        self.now = now

    def __call__(self):
        return self.now


class FakeSigner:
    """Stands in for Core's signmessage / verifymessage: the signature is a keyed digest of the message."""

    def sign(self, script, message):
        from base64 import b64encode
        from hashlib import sha256
        return b64encode(sha256((script + message).encode()).digest()).decode()

    def verify(self, script, signature, message):
        return signature == self.sign(script, message)


# ---------------------------------------------------------------------------------------------------- step 1
class Counters(unittest.TestCase):
    def test_every_named_cause_is_classed_and_temporary_ones_never_saturate(self):
        for cause in ("light_places_full", "work_queue_full", "gateway_pool_full"):
            self.assertEqual(cause_class(cause), SATURATION)
        for cause in ("self_reservation_not_admitted", "core_observation_unavailable", "issuer_work_window_unavailable"):
            self.assertEqual(cause_class(cause), "temporary")
        self.assertEqual(cause_class("light_door_full"), "quota")
        self.assertEqual(cause_class("never_seen_before"), "unclassified")
        clock = Clock()
        load = ServiceLoad(clock=clock)
        for minute in range(10):
            load.refused("self_reservation_not_admitted")
            load.refused("light_door_full")
            clock.now += 60
        snapshot = load.snapshot()
        self.assertEqual(snapshot["refused"][SATURATION], 0)
        self.assertIsNone(snapshot["saturated_for"])

    def test_a_request_without_room_leaves_what_held_the_places_in_the_log_once_in_ten_minutes(self):
        clock = Clock()
        load = ServiceLoad(clock=clock)
        load.running = loopback_http.running_operations
        held = threading.Lock()   # as light_frames refuses with its own lock held, the one its places() needs

        def places():
            with held:
                return 32, 32
        load.place("pool", places)

        def refused(cause):
            load.refused(cause)
            for note in threading.enumerate():
                if note.name == "service-load-note" and not held.locked():
                    note.join(5)

        def work_view():
            with self.assertLogs("service_load", "WARNING") as said:
                with held:
                    refused("gateway_pool_full")
                for note in threading.enumerate():
                    if note.name == "service-load-note":
                        note.join(5)
            return said.output
        status, (line,) = loopback_http.work_operation_result(work_view)
        self.assertEqual(status, 200)
        self.assertIn("gateway_pool_full; running now: work_view 1; places taken: pool 32 of 32", line)
        self.assertEqual(loopback_http.running_operations(), {})
        with self.assertNoLogs("service_load", "WARNING"):
            refused("gateway_pool_full")
            clock.now += 700
            refused("core_observation_unavailable")   # not a lack of room
        with self.assertLogs("service_load", "WARNING"):
            refused("light_places_full")

    def test_the_causes_sent_by_the_code_are_all_in_the_table(self):
        # A refusal point that names a new cause must class it here first (risk R3 of the design).
        text = "".join((SOURCE / "src/engine/gold" / name).read_text(encoding="utf-8")
                       for name in ("light_frames.py", "gold_gateway_server.py", "loopback_http.py"))
        import re
        named = set(re.findall(r'_tally\("([a-z_]+)"\)', text)) | set(re.findall(r'_count_refusal\("([a-z_]+)"\)', text))
        named |= loopback_http._NAMED_REFUSALS
        self.assertTrue(named)
        self.assertEqual(named - CAUSES.keys(), set())

    def test_windows_slide_and_the_peak_skips_minutes_with_a_saturation_refusal(self):
        clock = Clock(600.0)
        load = ServiceLoad(clock=clock)
        load.served(5)
        clock.now += 60
        load.served(9)
        load.refused("light_places_full")    # the busiest minute, but it refused for lack of room
        clock.now += 60
        load.served(7)
        clock.now += 60
        snapshot = load.snapshot()
        self.assertEqual(snapshot["served_last_minute"], 7)
        self.assertEqual(snapshot["served_last_hour"], 21)
        self.assertEqual(snapshot["peak_minute_24h"], 7)
        self.assertEqual(snapshot["refused"][SATURATION], 1)
        clock.now += 61 * 60
        snapshot = load.snapshot()
        self.assertEqual((snapshot["served_last_hour"], snapshot["refused"][SATURATION]), (0, 0))
        self.assertEqual(snapshot["peak_minute_24h"], 7)
        clock.now += 24 * 3600
        self.assertEqual(load.snapshot()["peak_minute_24h"], 0)

    def test_one_refusal_does_not_make_a_node_saturated_three_minutes_do(self):
        clock = Clock(6000.0)
        load = ServiceLoad(clock=clock)
        load.refused("work_queue_full")
        self.assertIsNone(load.snapshot()["saturated_for"])
        clock.now += 60
        load.refused("work_queue_full")
        clock.now += 120
        load.refused("work_queue_full")
        self.assertEqual(load.snapshot()["saturated_for"], 180)
        clock.now += 10 * 60
        self.assertIsNone(load.snapshot()["saturated_for"])

    def test_a_quiet_or_refused_light_miner_is_released_once(self):
        # Bench zero-doublon56 (21 Dec 2026): node A called disconnectnode 109 times a minute for the same peers.
        clock = Clock(100.0)
        peers = LightPeers(object(), clock=clock, places=2)
        try:
            released = []
            for peer in (1, 2):
                self.assertEqual(peers._admit(peer), (True, []))
            admitted, leaving = peers._admit(3)  # no place: refused and released
            self.assertEqual((admitted, leaving), (False, [3]))
            clock.now += light_frames.QUIET_SECONDS  # 1 and 2 fall quiet
            for _ in range(50):
                released += peers._admit(4)[1]
                released += peers._admit(5)[1]
            self.assertEqual(sorted(released), [1, 2], "each quiet peer once, the refused one not again")
            clock.now += light_frames.QUIET_SECONDS  # 4 and 5 fall quiet: 1 comes back to a free place
            admitted, leaving = peers._admit(1)
            self.assertTrue(admitted)
            self.assertEqual(sorted(leaving), [4, 5], "the newly quiet ones once, never 2 or 3 again")
            self.assertEqual(peers._admit(1), (True, []))
            clock.now += light_frames.QUIET_SECONDS
            self.assertEqual(sorted(peers._admit(4)[1]), [1], "1 held a place, fell quiet: released again, once")
            self.assertEqual(peers._admit(4)[1], [])
            self.assertEqual(peers._admit(6), (True, []))
            self.assertEqual(peers._admit(3), (False, [3]), "a refused peer that asks again is released at its own message")
        finally:
            peers.stop()

    def test_a_fast_node_offers_more_places_and_a_slow_one_keeps_those_it_has(self):
        # Alex, 23 Dec 2026: each node measures its machine and announces the places it can really hold.
        clock = Clock(1000.0)
        peers = LightPeers(object(), clock=clock)
        try:
            self.assertEqual(peers.in_use(), (0, 12))
            for peer in range(20):
                self.assertEqual(peers._admit(peer), (True, []))
            self.assertEqual(peers.in_use(), (20, 32))
            peers._waited(clock.now - 1.5)
            self.assertEqual(peers.in_use(), (20, 32))
            peers._waited(clock.now - 2.5)  # a question waited too long: nobody leaves, nobody new comes
            self.assertEqual(peers.in_use(), (20, 20))
            self.assertEqual(peers._admit(99), (False, [99]))
            self.assertEqual(peers._admit(7), (True, []))
            clock.now += light_frames.SLOW_MEMORY + 1
            for peer in range(64):
                self.assertEqual(peers._admit(peer)[0], True)
            self.assertEqual(peers.in_use(), (64, 64))
            self.assertEqual(peers._admit(200), (False, [200]))
        finally:
            peers.stop()

    def test_the_owner_may_accept_fewer_light_miners(self):
        # Alex, 23 Dec 2026: the owner of a full node may limit them. The choice is read again while the node runs.
        clock = Clock(1000.0)
        with tempfile.TemporaryDirectory() as folder:
            limit = light_frames.OwnerLimit(Path(folder), clock=clock)
            peers = LightPeers(object(), clock=clock, owner_limit=limit)

            def choose(text):
                (Path(folder) / limit.NAME).write_text(text, encoding="utf-8")
                clock.now += limit.READ_SECONDS

            try:
                self.assertEqual(peers.in_use(), (0, 12))
                for peer in range(8):
                    self.assertEqual(peers._admit(peer), (True, []))
                choose('{"schema":"PGN_LIGHT_MINERS_V1","most":6}')
                self.assertEqual(peers.in_use(), (8, 8))
                self.assertEqual(peers._admit(3), (True, []), "those already here keep their place")
                self.assertEqual(peers._admit(50), (False, [50]))
                choose('{"schema":"PGN_LIGHT_MINERS_V1","most":48}')
                self.assertEqual(peers.in_use(), (8, 20))
                choose('{"schema":"PGN_LIGHT_MINERS_V1","most":0}')
                self.assertEqual(peers._admit(51), (False, [51]))
                self.assertEqual(peers.in_use(), (8, 8))
                for broken in ('{"schema":"PGN_LIGHT_MINERS_V1","most":65}', '{"most":3}', "[]", "{"):
                    choose(broken)
                    self.assertEqual(peers.in_use(), (8, 20), broken)
            finally:
                peers.stop()

    def test_light_places_full_is_counted_by_the_real_refusal_path(self):
        clock = Clock(100.0)
        load = ServiceLoad(clock=clock)
        peers = LightPeers(object(), clock=clock, places=1, load=load)
        try:
            answers, released = [], []
            peers._slots = BoundedSemaphore(0)  # the first Light Miner gets in, then finds no slot free
            peers.offer(1, "x", "{}", lambda status, value: answers.append((status, value["error"])), released.append)
            peers.offer(2, "y", "{}", lambda status, value: answers.append((status, value["error"])), released.append)
            self.assertEqual(answers, [(503, "work_queue_full"), (503, "light_places_full")])
            self.assertEqual(released, [2])
            self.assertEqual(load.snapshot()["causes"], {"work_queue_full": 1, "light_places_full": 1})
            self.assertEqual(peers.in_use(), (1, 1))
            clock.now += light_frames.QUIET_SECONDS
            self.assertEqual(peers.in_use(), (0, 1))
        finally:
            peers.stop()

    def test_route_refusals_are_counted_without_changing_the_answer(self):
        counted, served = [], []
        loopback_http.refusal_counter = counted.append
        loopback_http.served_counter = lambda: served.append(1)
        try:
            def raises(error):
                def operation():
                    raise error
                return operation
            answers = [work_operation_result(raises(SelfReservationNotAdmitted("closed"))),
                       work_operation_result(raises(CoreObservationError("light_door_full"))),
                       work_operation_result(raises(CoreObservationError("issuer_work_window_unavailable"))),
                       work_operation_result(raises(CoreObservationError("Core is busy")))]
            answered = work_operation_result(lambda value: {"echo": value}, 4)
        finally:
            loopback_http.refusal_counter = loopback_http.served_counter = None
        # Served is counted at the one point every transport shares, and a refusal is never also counted as served.
        self.assertEqual(served, [1])
        self.assertEqual((int(answered[0]), answered[1]), (200, {"echo": 4}))
        self.assertEqual(counted, ["self_reservation_not_admitted", "light_door_full",
                                   "issuer_work_window_unavailable", "core_observation_unavailable"])
        self.assertEqual([(int(status), value["error"]) for status, value in answers],
                         [(503, "self_reservation_not_admitted")] + [(503, "core_observation_unavailable")] * 3)
        # Without a counter (a Light Miner's own computer, an older engine) the answer is the same.
        self.assertEqual(work_operation_result(raises(CoreObservationError("light_door_full")))[1]["error"],
                         "core_observation_unavailable")

    def test_places_are_read_from_the_semaphore_and_a_failing_reader_is_left_out(self):
        load = ServiceLoad()
        pool = BoundedSemaphore(32)
        pool.acquire()
        load.place("pool", lambda: semaphore_in_use(pool, 32))
        load.place("work", lambda: 1 / 0)
        self.assertEqual(load.places(), {"pool": [1, 32]})


# ---------------------------------------------------------------------------------------------------- step 3
def service(load=None, *, owner=OWNER, wall=None, proven=None):
    wall = wall or Clock(1_700_000_000.0)
    signer = FakeSigner()
    load = load or ServiceLoad()
    load.place("light", lambda: (3, 12))
    load.place("work", lambda: (5, 24))
    return NodeLoadService(GENESIS, owner, signer.sign, signer.verify, load, head=lambda: {"head_height": 42},
                           proven=proven, wall=wall, clock=Clock(0.0))


def signed(fields):
    fields = dict(fields)
    fields.pop("signature", None)
    fields["signature"] = FakeSigner().sign(fields["owner"], challenge(fields))
    return node_load._canonical(fields)


class Announcement(unittest.TestCase):
    def setUp(self):
        self.mine = service()
        self.other = service(owner="0014" + "22" * 20, wall=self.mine.wall)
        self.piece = self.other.announcement()
        self.fields = json.loads(self.piece)

    def test_a_piece_is_small_canonical_and_accepted(self):
        self.assertLess(len(self.piece), 1024)
        self.assertEqual(decode(self.piece)["places"], {"light": [3, 12], "work": [5, 24]})
        self.assertIs(self.mine.judge(self.piece), True)
        self.assertIs(self.mine.judge(self.mine.announcement()), True)  # its own, when the relay publishes it

    def test_a_restarted_node_keeps_its_name(self):
        """Bench zero-doublon63 (21 Dec 2026): under a new name, its old one kept its audits for five minutes."""
        name = node_load.kept_node(b"this installation's key")
        self.assertRegex(name, r"\A[0-9a-f]{16}\Z")
        self.assertNotEqual(name, node_load.kept_node(b"another key"))
        signer = FakeSigner()
        for _ in range(2):  # started, then started again
            node = NodeLoadService(GENESIS, "0014" + "33" * 20, signer.sign, signer.verify, service().load,
                                   wall=self.mine.wall, clock=Clock(0.0), node=node_load.kept_node(b"this installation's key"))
            piece = node.announcement()
            self.assertIs(self.mine.judge(piece), True)
            self.mine.receive(piece)
            self.mine.wall.now += 60
        self.assertEqual([node for owner, node in self.mine.doors() if owner == "0014" + "33" * 20], [name])

    def test_a_node_that_cannot_say_yes_owns_no_audit(self):
        """A node not updated yet announces the first schema: it is counted in the index, never as a door."""
        old = signed(dict(self.fields, schema=node_load.OLD_SCHEMA))
        self.assertIs(self.mine.judge(old), True)
        self.mine.receive(old)
        self.assertEqual(self.mine.doors(), [])
        self.mine.receive(signed(dict(self.fields, time=self.fields["time"] + 60)))
        self.assertEqual(self.mine.doors(), [(self.fields["owner"], self.fields["node"])])

    def test_a_saturated_node_announces_a_unix_time_its_neighbours_accept(self):
        # The counters run on the monotonic clock (hours since boot); the announcement carries a Unix time.
        monotonic = Clock(5_000.0)
        load = ServiceLoad(clock=monotonic)
        for _ in range(3):
            load.refused("light_places_full")
            monotonic.now += 60
        busy = service(load, owner="0014" + "66" * 20, wall=self.mine.wall)
        fields = json.loads(busy.announcement())
        self.assertEqual(fields["saturated_since"], int(self.mine.wall.now) - 200)  # from the start of its first minute (4980)
        self.assertIs(self.mine.judge(busy.announcement()), True)

    def test_a_node_with_the_protected_key_is_heard(self):
        # 21 Dec 2026: the key provider refused the old message, and such a node never announced itself.
        from light_wallet_worker import Wallet
        wallet = Wallet.__new__(Wallet)
        wallet.vault, wallet.local = None, lambda operation, vault, data: FakeSigner().sign(*data.decode().splitlines())
        protected = NodeLoadService(GENESIS, "0014" + "33" * 20, wallet.sign_work, FakeSigner().verify, ServiceLoad(),
                                    wall=self.mine.wall, clock=Clock(0.0))
        piece = protected.announcement()
        self.assertIs(self.mine.judge(piece), True)
        self.mine.receive(piece)
        self.assertIn(protected.me(), self.mine.doors())

    def test_a_node_of_the_version_before_is_still_heard(self):
        old = signed(dict(self.fields, schema=node_load.OLD_SCHEMA))
        self.assertTrue(challenge(json.loads(old)).startswith("PGN node load "))
        self.assertIs(self.mine.judge(old), True)
        # Its signature says nothing about a piece of this version.
        self.assertIs(self.mine.judge(node_load._canonical(dict(json.loads(old), schema=node_load.PIECE_SCHEMA))), False)

    def test_a_bad_signature_is_a_strike(self):
        forged = dict(self.fields, signature=FakeSigner().sign(OWNER, challenge(self.fields)))
        self.assertIs(self.mine.judge(node_load._canonical(forged)), False)

    def test_another_genesis_is_stale_without_a_strike(self):
        self.assertEqual(self.mine.judge(signed(dict(self.fields, genesis="b" * 64))), STALE)

    def test_places_beyond_this_version_are_left_out_without_a_strike(self):
        # A later version may announce more places or another kind: never counted here, never a strike.
        for places in ({"light": [65, 65]}, {"work": [1, 97]}, {"pool": [0, 1]}, {"disk": [1, 2]}):
            self.assertEqual(self.mine.judge(signed(dict(self.fields, places=places))), STALE, places)
        for places in ({"light": [5, 4]}, {"light": [0, 0]}, {"light": [1]}, {"light": "12"}, []):
            self.assertIs(self.mine.judge(signed(dict(self.fields, places=places))), False, places)

    def test_a_later_version_of_the_piece_is_stale_never_a_strike(self):
        self.assertEqual(self.mine.judge(signed(dict(self.fields, schema="PGN_NODE_LOAD_V3"))), STALE)
        self.assertEqual(self.mine.judge(signed(dict(self.fields, disk_free=3))), STALE)
        self.assertEqual(self.mine.judge(signed({key: value for key, value in self.fields.items()
                                                 if key != "peak_minute_24h"})), STALE)
        with self.assertRaises(node_load.Foreign):
            decode(signed(dict(self.fields, schema="PGN_NODE_LOAD_V3")))
        # A later version may also grow the piece beyond 1 KB (the relay bounds every piece itself).
        bigger = signed(dict(self.fields, schema="PGN_NODE_LOAD_V3", notes="x" * 1200))
        self.assertGreater(len(bigger), node_load.MAX_BYTES)
        self.assertEqual(self.mine.judge(bigger), STALE)

    def test_a_node_that_cannot_verify_its_own_signature_publishes_nothing_and_retries_once_a_minute(self):
        signs, clock = [], Clock(0.0)

        def sign(script, message):
            signs.append(message)
            return "c2lnbmF0dXJl"
        lonely = NodeLoadService(GENESIS, OWNER, sign, lambda *given: False, ServiceLoad(), wall=self.mine.wall,
                                 clock=clock)
        kind = NodeLoadKind(lonely)
        for _ in range(30):  # the relay sweeps every 2 seconds
            self.assertEqual(kind.pieces(), [])
            clock.now += 1.9
        self.assertEqual(len(signs), 1)
        clock.now += 10
        self.assertEqual(kind.pieces(), [])
        self.assertEqual(len(signs), 2)

    def test_light_change_uses_the_first_permitted_piece_and_the_same_relay(self):
        self.mine.receive(self.piece)
        kind = NodeLoadKind(self.other)
        work_reads = []
        self.other.load.place("work", lambda: (work_reads.append(True) or 5, 24))
        self.other.load.place("light", lambda: (4, 12))
        self.other.clock.now = 29
        self.mine.wall.now += 30
        self.assertEqual(kind.pieces(), [self.piece])
        self.other.clock.now = 30
        self.mine.wall.now -= 1
        self.assertEqual(kind.pieces(), [self.piece])
        self.mine.wall.now += 1
        updated, = kind.pieces()
        self.assertEqual(decode(updated)["places"]["light"], [4, 12])
        self.assertIs(self.mine.judge(updated), True)
        self.mine.receive(updated)
        self.assertEqual(self.mine.judge(self.piece), STALE)
        self.other.clock.now += 30
        self.mine.wall.now += 30
        self.other.load.place("light", lambda: (3, 12))
        self.other.load.place("light", lambda: (4, 12))
        self.assertEqual(kind.pieces(), [updated])
        self.other.clock.now += 29
        self.mine.wall.now += 29
        self.assertEqual(kind.pieces(), [updated])
        self.assertEqual(len(work_reads), 1)
        self.other.clock.now += 1
        self.mine.wall.now += 1
        self.assertNotEqual(kind.pieces(), [updated])

    def test_early_failure_never_signs_on_every_sweep(self):
        attempts = []
        def fail(*args):
            attempts.append(True)
            raise ValueError("unavailable")
        self.other.sign = fail
        self.other.load.place("light", lambda: (0, 12))
        self.other.clock.now = 30
        self.mine.wall.now += 30
        with self.assertRaises(ValueError):
            self.other.announcement()
        for delta in range(1, 60):
            self.other.clock.now = 30 + delta
            self.mine.wall.now += 1
            self.assertEqual(self.other.announcement(), self.piece)
        self.assertEqual(len(attempts), 1)

    def test_a_delayed_clock_keeps_the_last_valid_piece(self):
        self.other.clock.now = 60
        self.mine.wall.now -= 10
        self.assertEqual(self.other.announcement(), self.piece)
        self.mine.wall.now += 40
        self.assertNotEqual(self.other.announcement(), self.piece)

    def test_one_node_announces_once_a_minute_and_an_old_piece_expires(self):
        self.mine.receive(self.piece)
        again = signed(dict(self.fields, time=self.fields["time"] + 29))
        self.assertEqual(self.mine.judge(again), STALE)
        early = signed(dict(self.fields, time=self.fields["time"] + 55))  # the two clocks of a WIZZ node
        self.assertIs(self.mine.judge(early), True)
        later = signed(dict(self.fields, time=self.fields["time"] + 60))
        self.assertIs(self.mine.judge(later), True)
        self.assertEqual(self.mine.judge(signed(dict(self.fields, time=self.fields["time"] - 301))), STALE)
        self.assertEqual(self.mine.judge(signed(dict(self.fields, time=self.fields["time"] + 121))), STALE)

    def test_one_key_keeps_at_most_four_nodes(self):
        for n in range(6):
            self.mine.receive(signed(dict(self.fields, node="%016x" % n, time=self.fields["time"] + n)))
        names = {node for owner, node in self.mine._held if owner == self.fields["owner"]}
        self.assertEqual(names, {"%016x" % n for n in range(2, 6)})

    def test_malformed_pieces_are_refused(self):
        for data in (b"", b"{}", b'{"schema":2}', b"[]", b"x" * 1000, self.piece.replace(b'"time"', b' "time"')):
            self.assertIs(self.mine.judge(data), False)

    def test_the_kind_offers_only_the_own_latest_piece(self):
        kind = NodeLoadKind(self.mine)
        self.mine.receive(self.piece)
        self.assertEqual(kind.pieces(), [self.mine.announcement()])

    def test_replaced_and_expired_pieces_leave_the_relay_store(self):
        withdrawn = []
        kind = NodeLoadKind(self.mine, withdraw=withdrawn.extend)
        own = kind.pieces()[0]
        self.mine.receive(self.piece)
        later = signed(dict(self.fields, time=self.fields["time"] + 60))
        self.mine.receive(later)
        self.mine.receive(self.piece)  # an older copy arriving late is not held either
        self.mine.clock.now += node_load.EVERY  # this node signs again: its previous piece is retired
        self.mine.wall.now += node_load.EVERY
        self.assertNotEqual(kind.pieces()[0], own)
        kind.pieces()  # the previous own piece leaves at the next sweep, once the new one is out
        ids = node_load.piece_id
        self.assertEqual(withdrawn, [ids(node_load.NODE_LOAD, self.piece), ids(node_load.NODE_LOAD, self.piece),
                                     ids(node_load.NODE_LOAD, own)])
        del withdrawn[:]
        self.mine.wall.now += node_load.FRESH + 61  # everyone silent for five minutes, this node included
        self.mine.clock.now += 15
        self.mine.index()
        kind.pieces()
        self.assertIn(ids(node_load.NODE_LOAD, later), withdrawn)

    def test_the_piece_held_stays_in_the_store_when_it_comes_again(self):
        withdrawn = []
        kind = NodeLoadKind(self.mine, withdraw=withdrawn.extend)
        self.mine.receive(self.piece)
        self.mine.receive(self.piece)  # offered again after the relay forgot it had seen it
        kind.pieces()
        self.assertNotIn(node_load.piece_id(node_load.NODE_LOAD, self.piece), withdrawn)

    def test_withdrawn_pieces_leave_the_real_relay_store(self):
        class Quiet:
            def peers(self):
                return []
        relay = WorkRelay(Quiet(), lambda k, d: True)
        kind = NodeLoadKind(self.mine, withdraw=relay.withdraw_publications)
        relay.publish(node_load.NODE_LOAD, kind.pieces()[0])
        for _ in range(2):
            self.mine.clock.now += node_load.EVERY
            self.mine.wall.now += node_load.EVERY
            relay.publish(node_load.NODE_LOAD, kind.pieces()[0])
        kind.pieces()  # the sweep after the last one withdraws its predecessor
        self.assertEqual(len(relay._store), 1)

    def test_an_older_node_judges_the_new_kind_stale_never_a_strike(self):
        relay = neighbour_relay.NeighbourRelay.__new__(neighbour_relay.NeighbourRelay)
        relay.kinds = {}  # an engine of Beta 134: it carries no node_load
        self.assertEqual(relay.verify(node_load.NODE_LOAD, self.piece), STALE)

    def test_the_piece_travels_between_two_relays(self):
        class Wire:
            def __init__(self):
                self.relays = {}

            def transport(self, me):
                wire = self

                class T:
                    def peers(self):
                        return [peer for peer in wire.relays if peer != me]

                    def send(self, peer, xid, reply, payload):
                        wire.queue.append((me, peer, xid, reply, payload))
                        return True

                    def poll(self, reply, wait_ms, peer=None, id=None):
                        return None
                return T()
        wire = Wire()
        wire.queue = []
        receiver = service(owner="0014" + "33" * 20, wall=self.mine.wall)
        relays = {}
        for name, svc in (("a", self.other), ("b", receiver)):
            kind = NodeLoadKind(svc)
            relays[name] = WorkRelay(wire.transport(name), lambda k, d, kind=kind: kind.verify(d),
                                     on_piece=lambda h, k, d, kind=kind: kind.deliver(d))
            wire.relays[name] = relays[name]
        relays["a"].publish(node_load.NODE_LOAD, self.piece)
        for _ in range(20):
            for relay in relays.values():
                relay.maintain()
                relay.flush()
            while wire.queue:
                sender, peer, xid, reply, payload = wire.queue.pop(0)
                if reply:
                    relays[peer].handle_reply(sender, xid, payload)
                else:
                    answer = relays[peer].handle_offer(sender, xid, payload)
                    relays[sender].handle_reply(peer, xid, answer)
        self.assertIn((self.fields["owner"], self.fields["node"]), receiver._held)


# ---------------------------------------------------------------------------------------------------- step 4
def node(owner, *, light=(0, 12), work=(0, 24), proven=True, age=10, saturated=False, own=False, temporary=0, served=0):
    return {"owner": owner, "node": "0" * 16, "time": 10_000 - age, "places": {"light": list(light), "work": list(work)},
            "refused": {"saturation": 5 if saturated else 0, "temporary": temporary, "quota": 0},
            "served_last_minute": served, "served_last_hour": served * 60, "peak_minute_24h": served * 2,
            "saturated_since": 9_500 if saturated else None, "proven": proven, "own": own}


class Index(unittest.TestCase):
    def test_zero_one_two_and_ten_nodes(self):
        self.assertEqual(compute([], 10_000)["state"], UNKNOWN)
        self.assertEqual(compute([node("a", own=True)], 10_000)["state"], UNKNOWN)
        two = compute([node("a", own=True), node("b")], 10_000)
        self.assertEqual((two["state"], two["coverage"]["proven"]), (FLUID, 2))
        ten = compute([node(str(n), light=(4, 12), work=(8, 24), served=3) for n in range(10)], 10_000)
        self.assertEqual(ten["capacity"]["light_places"], 120)
        self.assertEqual(ten["capacity"]["work_places"], 240)
        self.assertEqual(ten["capacity"]["served_last_minute"], 30)
        self.assertEqual(ten["capacity"]["light_miners_estimate"], 20)
        self.assertAlmostEqual(ten["load"]["ratio"], 1 / 3)

    def test_an_unproven_liar_stays_out_of_the_total(self):
        index = compute([node("a"), node("b"), node("liar", light=(12, 12), work=(24, 24), proven=False)], 10_000)
        self.assertEqual(index["state"], FLUID)
        self.assertEqual(index["coverage"], {"proven": 2, "declared": 1, "known": 3})
        self.assertEqual(index["capacity"]["light_places"], 24)

    def test_a_node_silent_for_six_minutes_leaves_the_index(self):
        index = compute([node("a"), node("b", age=360)], 10_000)
        self.assertEqual((index["state"], index["coverage"]["known"]), (UNKNOWN, 1))

    def test_each_threshold_exactly(self):
        def state(light, work=(0, 24), **more):
            return compute([node("a", light=light, work=work, **more), node("b", light=light, work=work)], 10_000)["state"]
        self.assertEqual(state((8, 12)), FLUID)        # 66 %
        self.assertEqual(state((0, 10), work=(16, 24)), FLUID)  # 66.7 % of the inbound Work places
        self.assertEqual(state((0, 10), work=(17, 24)), BUSY)   # 70.8 %: the fuller kind decides
        self.assertEqual(compute([node("a", light=(7, 10)), node("b", light=(7, 10))], 10_000)["state"], BUSY)  # 70 %
        self.assertEqual(compute([node("a", light=(9, 10)), node("b", light=(9, 10))], 10_000)["state"], SATURATED)
        self.assertEqual(compute([node("a", light=(8, 10)), node("b", light=(9, 10))], 10_000)["state"], BUSY)  # 85 %

    def test_more_than_half_of_the_proven_nodes_refusing_is_saturated(self):
        half = [node("a", saturated=True), node("b")]
        self.assertEqual(compute(half, 10_000)["state"], FLUID)
        most = [node("a", saturated=True), node("b", saturated=True), node("c")]
        index = compute(most, 10_000)
        self.assertEqual((index["state"], index["reason"]), (SATURATED, "most_nodes_refusing"))
        self.assertEqual(index["congestion"]["saturated_since"], 9_500)

    def test_temporary_refusals_never_count_as_congestion(self):
        index = compute([node("a", temporary=500), node("b", temporary=500)], 10_000)
        self.assertEqual(index["state"], FLUID)
        self.assertEqual(index["congestion"]["refused_10_min"]["temporary"], 1000)

    def test_an_audit_waiting_half_an_hour_makes_the_network_busy(self):
        nodes = [node("a"), node("b")]
        self.assertEqual(compute(nodes, 10_000, oldest_audit_seconds=1799)["state"], FLUID)
        self.assertEqual(compute(nodes, 10_000, oldest_audit_seconds=1800)["reason"], "audit_waiting_30_min")

    def test_the_word_holds_two_minutes_and_leaves_ten_points_under(self):
        hold = StateHold()

        def at(light, now):
            return hold.feed(compute([node("a", light=(light, 10)), node("b", light=(light, 10))],
                                     10_000), now)["state"]
        self.assertEqual(at(5, 0), FLUID)
        self.assertEqual(at(7, 10), FLUID)       # busy measured, not held yet
        self.assertEqual(at(7, 129), FLUID)
        self.assertEqual(at(7, 131), BUSY)
        self.assertEqual(at(6, 400), BUSY)       # 60 % is not 10 points under 70 %
        self.assertEqual(at(5, 500), BUSY)
        self.assertEqual(at(5, 621), FLUID)
        self.assertEqual(hold.feed(compute([], 10_000), 622)["state"], UNKNOWN)  # unknown at once

    def test_saturated_steps_down_through_busy_never_straight_to_fluid(self):
        hold = StateHold()

        def at(percent, now):
            return hold.feed(compute([node("a", light=(percent, 100)), node("b", light=(percent, 100))],
                                     10_000), now)["state"]
        self.assertEqual(at(90, 0), SATURATED)
        self.assertEqual(at(85, 200), SATURATED)  # 85 % is not 10 points under 90 %
        self.assertEqual(at(65, 300), SATURATED)  # busy measured, not held yet
        self.assertEqual(at(65, 421), BUSY)       # under 80 %, still over 60 %: busy, not fluid
        self.assertEqual(at(55, 500), BUSY)
        self.assertEqual(at(55, 621), FLUID)

    def test_the_route_is_served_to_light_miners(self):
        self.assertIn("/v1/network-index", LIGHT_MINER_ROUTES)
        self.assertEqual(GET_OPERATIONS["/v1/network-index"], "network_index")
        import light_local_gateway
        remote = light_local_gateway.RemoteGateway(type("F", (), {"genesis": GENESIS,
                                                                   "ask": lambda self, route, *a: route})())
        self.assertEqual(remote.network_index(), "/v1/network-index")

    def test_a_script_beyond_the_listed_aliases_is_found_by_its_operator(self):
        asked = []

        def call(method, params):
            asked.append(method)
            if method == "getpgnleaderboard":
                return {"total": 1, "rows": [{"operator_id": "07", "last_activity_height": 5, "signing_scripts": ["aa"],
                                              "signing_scripts_more": True}]}
            if method == "getblockhash":
                return "h"
            if method == "getblockheader":
                return {"time": 1_000_000}
            if method == "decodescript":
                return {"address": "pgn1" + params[0]}
            if method == "getpgnparticipants":
                return {"participants": [{"operator_id": "07" if params[2] == "pgn1bb" else "08"}]}
            raise AssertionError(method)
        proven = ProvenScripts(call, clock=Clock(0.0))
        proven.refresh(1_000_100)
        self.assertTrue(proven.contains("aa"))
        self.assertTrue(proven.contains("bb"))      # an alias the row did not list
        self.assertFalse(proven.contains("cc"))     # another operator
        self.assertEqual(asked.count("getpgnleaderboard"), 1)
        proven.refresh(1_000_200)                   # within 10 minutes: no new read
        self.assertEqual(asked.count("getpgnleaderboard"), 1)

    def test_the_new_route_is_bounded_like_the_other_reads(self):
        # test_full_node_unchanged leaves this route out of the Beta 130 trace: it is checked here instead.
        from types import SimpleNamespace

        def probe(path):
            handler = object.__new__(loopback_http._Handler)
            handler.requestline, handler.client_address = f"GET {path} HTTP/1.1", ("127.0.0.1", 1)
            values = {"Host": ["here"], "Content-Length": ["5"]}
            handler.headers = SimpleNamespace(defects=(), get_all=lambda name, default=None: values.get(name, default))
            handler.server = SimpleNamespace(gateway=SimpleNamespace(archive_free_gold=True, genesis=GENESIS),
                                             expected_host="here", server_port=1)
            seen = []
            handler._read_body = lambda _lengths, limit: seen.append(limit)
            handler._error = lambda *given: seen.append([str(item) for item in given])
            handler._route()
            return seen
        self.assertEqual(probe("/v1/network-index"), probe("/v1/network-metrics"))

    def test_the_service_serves_its_own_node_and_the_proven_others(self):
        wall = Clock(1_700_000_000.0)

        class Chain:
            def __call__(self, method, params):
                if method == "getpgnleaderboard":
                    return {"total": 2, "rows": [
                        {"operator_id": "01", "last_activity_height": 90, "signing_scripts": ["0014" + "22" * 20]},
                        {"operator_id": "02", "last_activity_height": 10, "signing_scripts": ["0014" + "44" * 20]}]}
                if method == "getblockhash":
                    return "h%d" % params[0]
                if method == "getblockheader":
                    return {"time": int(wall.now) - (100 if params[0] == "h90" else 90_000)}
                raise AssertionError(method)
        mine = service(wall=wall, proven=ProvenScripts(Chain(), clock=Clock(0.0)))
        for owner in ("22", "44", "55"):
            mine.receive(service(owner="0014" + owner * 20, wall=wall).announcement())
        index = mine.index()
        self.assertEqual(index["coverage"], {"proven": 2, "declared": 2, "known": 4})
        self.assertEqual(index["state"], FLUID)
        self.assertEqual(index["proof_source"], "chain_24h")
        self.assertTrue(index["nodes"][0]["own"])
        self.assertLess(len(json.dumps(index)), 8192)

    def test_a_slow_core_never_holds_a_light_miner_reading_the_index(self):
        from threading import Event
        release, asked = Event(), Event()

        class SlowChain:
            available = True

            def refresh(self, now):
                asked.set()
                release.wait(5)

            def contains(self, script):
                return True
        mine = service(proven=SlowChain())
        mine.start()
        try:
            self.assertTrue(asked.wait(5))
            first = mine.index()  # answered at once while the index thread waits for Core
            self.assertEqual((first["state"], first["reason"], first["proof_source"]), (UNKNOWN, "starting", "unavailable"))
            release.set()
            for _ in range(100):
                if mine._index is not None:
                    break
                asked.clear()
                asked.wait(0.05)
            self.assertEqual(mine.index()["proof_source"], "chain_24h")
        finally:
            mine.stop()
        self.assertIsNone(mine._thread)
        # After the stop, a reader still never waits for Core: it gets the last index, then "stale".
        mine.proven = None
        mine._compute = lambda: self.fail("computed on the request path")
        self.assertEqual(mine.index()["proof_source"], "chain_24h")
        mine.clock.now += node_load.STALE_INDEX + 1
        stale = mine.index()
        self.assertEqual((stale["state"], stale["reason"]), (UNKNOWN, "stale"))


# ---------------------------------------------------------------------------------------------------- step 6
# One truth for both sides: these indexes are made here by network_index.compute, and the Horizon test
# (tests/network_index_view_test.cpp) draws the same file. PGN_WRITE_INDEX_CASES=1 writes it again.
CASES_FILE = SOURCE / "tests/fixtures/network_index_cases.json"


def shared_cases():
    def nodes(lights, works, *, saturated=0, served=6):
        return [dict(node("%02d" % n + "ab" * 20, light=light, work=work, own=n == 0, served=served + n),
                     node="%016x" % (n + 1), saturated_since=9_400 if n < saturated else None,
                     refused={"saturation": 4 if n < saturated else 0, "temporary": 2, "quota": 0})
                for n, (light, work) in enumerate(zip(lights, works))]
    cases = {
        "fluid": compute(nodes([(3, 12), (5, 12), (2, 12)], [(6, 24), (9, 24), (4, 24)]) +
                         [node("ff" + "cd" * 20, light=(12, 12), proven=False)], 10_000, oldest_audit_seconds=240),
        "busy": compute(nodes([(9, 12), (10, 12), (8, 12)], [(15, 24), (18, 24), (14, 24)]), 10_000, oldest_audit_seconds=600),
        "saturated": compute(nodes([(12, 12), (11, 12), (12, 12)], [(22, 24), (20, 24), (23, 24)], saturated=2), 10_000,
                             oldest_audit_seconds=900),
        "unknown": compute(nodes([(4, 12)], [(7, 24)]), 10_000),
    }
    for name, index in cases.items():
        index.update(genesis=GENESIS, proof_source="chain_24h", measured_state=index["state"])
    return cases


class SharedCases(unittest.TestCase):
    def test_the_file_horizon_draws_is_what_the_full_node_computes(self):
        cases = shared_cases()
        self.assertEqual({name: index["state"] for name, index in cases.items()},
                         {name: name for name in cases})
        text = json.dumps(cases, sort_keys=True, indent=1) + "\n"
        if __import__("os").environ.get("PGN_WRITE_INDEX_CASES") == "1":
            CASES_FILE.parent.mkdir(exist_ok=True)
            CASES_FILE.write_text(text, encoding="ascii", newline="\n")
        self.assertEqual(CASES_FILE.read_text(encoding="ascii"), text)


if __name__ == "__main__":
    unittest.main()
