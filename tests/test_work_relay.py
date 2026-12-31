"""Neighbour relay of signed pieces (plan 81) over a model of Core's Work transport.

CoreModel mirrors pgn/work_transport.h: 4 exchanges in flight per neighbour and
per direction, 32 per direction, 15 s lifetime, a received offer holds its slot
until answered, an own offer until its reply is polled, a refused offer is lost
silently (its sender's slot stays taken until expiry), and the network thread
sends at most one frame per neighbour per turn.
"""
from collections import Counter, deque
from pathlib import Path
import hashlib
import json
import sys
import threading
import time
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "src/engine/gold"))
import work_relay
from work_relay import WorkRelay, piece_id

MAX_PAYLOAD = 64 * 1024


class Clock:
    def __init__(self):
        self.t = 1000.0

    def __call__(self):
        return self.t


class CoreModel:
    """One node's Core Work transport; also the relay's injected transport."""

    def __init__(self, net, node, clock):
        self.net, self.node, self.clock = net, node, clock
        self.negotiated = set()
        self.exchanges = []        # dicts: peer, id, payload, here, state, expires
        self.completed = deque(maxlen=128)
        self.cond = threading.Condition()
        self.waits = Counter()

    # --- transport interface used by the relay
    def peers(self):
        with self.cond:
            return sorted(self.negotiated)

    def send(self, peer, xid, reply, payload):
        assert isinstance(payload, str) and payload.isascii()
        assert 0 < len(payload.encode()) <= MAX_PAYLOAD, "frame over 64 KB"
        with self.cond:
            if peer not in self.negotiated:
                return False
            self._expire()
            here = not reply
            found = self._find(peer, xid, here)
            if reply:
                if found is None or found["state"] != "OFFER_CLAIMED":
                    return False
                found["payload"], found["state"] = payload, "REPLY_QUEUED"
                return True
            if found is not None or (peer, xid, here) in self.completed or not self._capacity(peer, here):
                return False
            self.exchanges.append(dict(peer=peer, id=xid, payload=payload, here=True,
                                       state="OFFER_QUEUED", expires=self.clock() + 15.0))
            return True

    def poll(self, reply, wait_ms=0, peer=None, id=None):
        assert 0 <= wait_ms <= 250
        self.waits[wait_ms] += 1
        state = "REPLY_READY" if reply else "OFFER_READY"
        deadline = time.monotonic() + wait_ms / 1000.0
        with self.cond:
            while True:
                self._expire()
                for entry in self.exchanges:
                    if entry["state"] == state and (peer is None or (entry["peer"], entry["id"]) == (peer, id)):
                        message = dict(peer=entry["peer"], id=entry["id"], payload=entry["payload"])
                        if reply:
                            self._finish(entry)
                        else:
                            entry["state"] = "OFFER_CLAIMED"
                        return message
                remaining = deadline - time.monotonic()
                if remaining <= 0:
                    return None
                self.cond.wait(remaining)

    # --- Core internals
    def _find(self, peer, xid, here):
        for entry in self.exchanges:
            if (entry["peer"], entry["id"], entry["here"]) == (peer, xid, here):
                return entry
        return None

    def _capacity(self, peer, here):
        direction = [e for e in self.exchanges if e["here"] == here]
        return len(direction) < 32 and sum(e["peer"] == peer for e in direction) < 4

    def _finish(self, entry):
        self.completed.append((entry["peer"], entry["id"], entry["here"]))
        self.exchanges.remove(entry)

    def _expire(self):
        now = self.clock()
        for entry in list(self.exchanges):
            if now >= entry["expires"]:
                self._finish(entry)

    def receive(self, peer, reply, xid, payload):
        with self.cond:
            if peer not in self.negotiated:
                return False
            self._expire()
            found = self._find(peer, xid, reply)
            if reply:
                if found is None or found["state"] != "OFFER_SENT":
                    return False
                found["payload"], found["state"] = payload, "REPLY_READY"
            else:
                if found is not None or (peer, xid, False) in self.completed or not self._capacity(peer, False):
                    return False
                self.exchanges.append(dict(peer=peer, id=xid, payload=payload, here=False,
                                           state="OFFER_READY", expires=self.clock() + 15.0))
            self.cond.notify_all()
            return True

    def drain(self, peer):
        with self.cond:
            self._expire()
            for entry in self.exchanges:
                if entry["peer"] != peer or entry["state"] not in ("REPLY_QUEUED", "OFFER_QUEUED"):
                    continue
                payload, reply = entry["payload"], entry["state"] == "REPLY_QUEUED"
                if reply:
                    self._finish(entry)
                else:
                    entry["payload"], entry["state"] = "", "OFFER_SENT"
                return reply, entry["id"], payload
            return None

    def forget(self, peer):
        with self.cond:
            self.negotiated.discard(peer)
            self.exchanges = [e for e in self.exchanges if e["peer"] != peer]
            self.completed = deque((k for k in self.completed if k[0] != peer), maxlen=128)
            self.cond.notify_all()


class Net:
    """Nodes linked by Core connections; peer id of a neighbour = its node number."""

    def __init__(self, clock):
        self.clock = clock
        self.cores = {}
        self.refused = 0
        self.data_sent = Counter()      # (src, dst, hash) -> pieces carried in data replies
        self.data_to = Counter()        # (dst, hash)
        self.inv_to = Counter()         # (dst, hash)
        self.frames = Counter()
        self.max_frame = 0
        self.drop = None                # drop(src, dst, frame) -> True loses the frame

    def core(self, node):
        if node not in self.cores:
            self.cores[node] = CoreModel(self, node, self.clock)
        return self.cores[node]

    def link(self, a, b):
        self.core(a).negotiated.add(b)
        self.core(b).negotiated.add(a)

    def remove(self, node):
        for other in self.cores.values():
            if node in other.negotiated:
                other.forget(node)
        del self.cores[node]

    def deliver(self):
        for src, core in list(self.cores.items()):
            for dst in core.peers():
                frame = core.drain(dst)
                if frame is None or dst not in self.cores:
                    continue
                reply, xid, payload = frame
                self._spy(src, dst, payload)
                if self.drop is not None and self.drop(src, dst, json.loads(payload)):
                    continue  # lost on the way: the Core of dst never sees it
                if not self.cores[dst].receive(src, reply, xid, payload):
                    self.refused += 1

    def _spy(self, src, dst, payload):
        self.max_frame = max(self.max_frame, len(payload))
        frame = json.loads(payload)
        self.frames[frame["t"]] += 1
        if frame["t"] == "inv":
            for i in range(0, len(frame["h"]), 64):
                self.inv_to[dst, frame["h"][i:i + 64]] += 1
        if frame["t"] == "data":
            import base64
            for kind, text in frame["p"]:
                h = piece_id(kind, base64.b64decode(text)).hex()
                self.data_sent[src, dst, h] += 1
                self.data_to[dst, h] += 1


def signed(body):
    """Toy signed piece: body, then a sha256 tag over it."""
    return body + hashlib.sha256(b"bench-key" + body).digest()


def verify(kind, data):
    return len(data) > 32 and hashlib.sha256(b"bench-key" + data[:-32]).digest() == data[-32:]


def answered(relay, peer, items, again=(), later=(), now=0.0, malformed=False):
    """The neighbour's reply to a get of these {hash: size}, without one piece."""
    relay.clock = lambda: now
    relay._peers[peer].outstanding["answer"] = ("get", list(dict(items).items()), 1e9)
    relay.handle_reply(peer, "answer", "{" if malformed else work_relay._frame(
        "data", p=[], r="".join(h.hex() for h in again), w="".join(h.hex() for h in later)))


class Sim:
    def __init__(self, nodes, links, **caps):
        self.clock = Clock()
        self.net = Net(self.clock)
        self.arrivals = {n: {} for n in nodes}
        self.relays = {}
        for n in nodes:
            self.net.core(n)
        for a, b in links:
            self.net.link(a, b)
        verifiers = {n: caps.pop("verify_" + str(n), verify) for n in nodes}
        for n in nodes:
            self.relays[n] = WorkRelay(self.net.core(n), verifiers[n],
                                       on_piece=self._arrived(n), clock=self.clock, **caps)
        self.frozen = set()

    def _arrived(self, node):
        def record(hexid, kind, data):
            assert hexid not in self.arrivals[node], "piece delivered twice to the application"
            self.arrivals[node][hexid] = self.clock.t
        return record

    def tick(self, dt=0.01):
        for n, relay in self.relays.items():
            if n not in self.frozen and n in self.net.cores:
                relay.step()
        self.net.deliver()
        self.clock.t += dt

    def run_until(self, done, limit=5000, check=None, dt=0.01):
        for i in range(limit):
            if done():
                return i
            self.tick(dt)
            if check:
                check()
        self.fail_state = {n: r.stats for n, r in self.relays.items()}
        raise AssertionError(f"not done after {limit} ticks: {self.fail_state}")

    def have_all(self, nodes, ids):
        return all(self.relays[n].has(h) for n in nodes for h in ids)

    def publish(self, node, count, size=120, prefix=b"p"):
        return [self.relays[node].publish("audit", signed(prefix + b"%06d" % i + b"x" * size))
                for i in range(count)]


def ring(n):
    return [(i, i % n + 1) for i in range(1, n + 1)]


def line(n):
    return [(i, i + 1) for i in range(1, n)]


class WorkRelayTests(unittest.TestCase):
    def assert_no_resend(self, sim):
        self.assertEqual(max(sim.net.data_sent.values(), default=0), 1, "a piece went twice to a neighbour")
        self.assertEqual(max(sim.net.inv_to.values(), default=0) <= 2, True)

    def test_a_piece_dropped_after_its_hold_comes_back_when_announced_again(self):
        """Open audits, 10 Dec 2026: a neighbour on another branch cannot judge an opening yet (None). It holds it,
        drops it after its last check, and each hash is announced to it only once: reannounce() gives it again."""
        state = {"judge": None}
        sim = Sim([1, 2], line(2), verify_2=lambda kind, data: state["judge"] if verify(kind, data) else False)
        ids = sim.publish(1, 1)
        sim.run_until(lambda: sim.relays[2].stats["dropped_pending"] >= 1, limit=20000, dt=0.05)
        state["judge"] = True  # its branch changed: the piece is now valid there
        for _ in range(200):
            sim.tick()
        self.assertFalse(sim.relays[2].has(ids[0]), "announced once only: never asked again")
        self.assertEqual(sim.relays[1].reannounce({"audit", "other"}), 1)
        sim.run_until(lambda: sim.relays[2].has(ids[0]))
        self.assertEqual(sim.relays[1].reannounce({"other"}), 0, "only the kinds asked")

    def test_a_reservation_overtakes_a_flood_of_audits(self):
        """Bench 19 Dec 2026: reservations waited behind thousands of audit pieces (median 16 s, up to 224 s) and
        other miners drew the same tickets. Like blocks before transactions (BIP 152), they now jump the queue."""
        sim = Sim(range(1, 6), line(5), max_per_peer=2, max_in_flight=16)
        flood = sim.publish(1, 3000, prefix=b"a")
        for _ in range(3):
            sim.tick()
        reservation = sim.relays[1].publish("reservation", signed(b"r-ticket-297"))
        far = lambda: all(sim.relays[n].has(reservation) for n in range(2, 6))
        sim.run_until(far, limit=20000)
        self.assertTrue(far())
        behind = sum(1 for h in flood if sim.relays[5].has(h))
        self.assertLess(behind, 1500, "the reservation waited for the audits")
        sim.run_until(lambda: sim.have_all(range(1, 6), flood), limit=200000)
        self.assert_no_resend(sim)

    def test_a_node_that_opens_notes_then_asks_the_reservations_first(self):
        """Bench diff152-4h, 27 Dec 2026: a node that opened held its neighbours' reservations unjudged, up to 16 s after
        it could judge them, and drew its first ticket among tickets already taken."""
        sim = Sim([1, 2], line(2))
        relay = sim.relays[2]
        self.assertFalse(relay.heard())             # nobody has spoken
        relay.only_notes = True
        audits = sim.publish(1, 1500, prefix=b"o")
        taken = [sim.relays[1].publish("reservation", signed(b"r-%03d" % i)) for i in range(100)]
        for _ in range(200):
            sim.tick()
        self.assertEqual((relay._pending, len(relay._store), relay.stats["get_frames"]), ({}, 0, 0))
        self.assertFalse(relay.heard())             # named, not here
        relay.only_notes = False
        sim.run_until(relay.heard, limit=200)
        self.assertTrue(sim.have_all([2], taken))
        self.assertFalse(sim.have_all([2], audits))  # the first ticket does not wait for the rest
        sim.run_until(lambda: sim.have_all([2], audits), limit=20000)
        relay._pending[b"later"] = ("reservation", b"", 1, 0, 1e9)  # signed on a block this node does not have yet
        self.assertFalse(relay.heard())
        relay._pending[b"later"] = ("taken-audit", b"", 1, 0, 1e9)
        self.assertTrue(relay.heard())
        del relay._pending[b"later"]
        # Received before this node could judge, it is not left to its next look, 16 s later.
        early, audit = signed(b"r-early"), signed(b"a-early")
        for kind, data in (("reservation", early), ("audit", audit)):
            relay._hold(piece_id(kind, data), kind, data, 1, 4, relay.clock())
        self.assertEqual({entry[4] - relay.clock() for entry in relay._pending.values()}, {16})
        relay.judge_again()
        self.assertEqual(sorted(entry[4] - relay.clock() for entry in relay._pending.values()), [0, 16])
        sim.tick()
        self.assertTrue(relay.has(piece_id("reservation", early).hex()))
        relay.forget_heard()
        self.assertFalse(relay.heard())
        sim.relays[1].publish("reservation", signed(b"r-new"))
        sim.run_until(relay.heard, limit=200)
        self.assert_no_resend(sim)

    def test_a_full_queue_never_drops_the_reservation(self):
        """Fable audit of ac5c291e (D4): the reservation put first was the one a full queue dropped."""
        sim = Sim([1, 2], line(2), max_queue=8)
        relay = sim.relays[1]
        state = relay._peer(2)
        sim.publish(1, 8, prefix=b"q")
        reservation = bytes.fromhex(relay.publish("reservation", signed(b"r-full")))
        self.assertIn(reservation, state.invq)
        self.assertEqual(next(iter(state.invq)), reservation)
        self.assertLessEqual(len(state.invq), 8)

    def test_a_delivery_wakes_only_the_pieces_waiting_for_it(self):
        """Astra, 20 Dec 2026 (benches zero-doublon10 to 12: 64 urgent pieces judged five times a second filled the
        relay's thread at 25 miners): a delivered piece wakes only the pending pieces waiting for one of its keys,
        as Bitcoin Core's orphanage re-examines only the orphans of a parent that arrived."""
        judged = []

        def judge(kind, data):
            judged.append(data[:6])
            return None if kind == "taken-audit" else verify(kind, data)

        def keys(kind, data):
            if kind == "taken-audit":
                return {("report", data[:6])}, ()
            return (), {("report", b"wait-1")}
        sim = Sim([1, 2], line(2), verify_2=judge, wake_keys=keys)
        relay = sim.relays[2]
        for i, name in enumerate((b"wait-1", b"wait-2")):
            relay._hold(bytes([i + 2]) * 32, "taken-audit", signed(name + b"y" * 40), 1, 0, 0.0)
        report = signed(b"report" + b"p" * 60)
        relay._accept(b"\x01" * 32, "report", report, source=1)
        relay._wake_pending()
        relay._recheck_pending(1.0 / 3, control=True)
        self.assertEqual(judged, [b"wait-1"], "only the take waiting for this report is judged again")

    def test_a_wake_past_its_budget_goes_on_at_the_next_turns_and_a_local_piece_wakes_too(self):
        """Astra, 20 Dec 2026: past WAKE_MAX the other woken pieces keep their wake for the next turns, each judged
        once; a piece published here wakes the pieces waiting for it as one from a neighbour does."""
        from work_relay import WAKE_EVERY, WAKE_MAX
        judged = []

        def judge(kind, data):
            if kind == "taken-audit":
                judged.append(data)
                return None
            return verify(kind, data)

        def keys(kind, data):
            return ({("report", 1)}, ()) if kind == "taken-audit" else ((), {("report", 1)})
        sim = Sim([1, 2], line(2), verify_2=judge, wake_keys=keys)
        relay = sim.relays[2]
        for i in range(WAKE_MAX + 6):
            relay._hold(i.to_bytes(32, "big"), "taken-audit", signed(b"take%04d" % i), 1, 0, 0.0)
        relay.publish("report", signed(b"report" + b"p" * 60))
        relay._recheck_pending(0.3, control=True)
        self.assertEqual(len(judged), WAKE_MAX)
        relay._recheck_pending(0.3 + WAKE_EVERY, control=True)
        self.assertEqual((len(judged), len(set(judged))), (WAKE_MAX + 6, WAKE_MAX + 6), "the rest, each once")
        relay._recheck_pending(0.3 + 2 * WAKE_EVERY, control=True)
        self.assertEqual(len(judged), WAKE_MAX + 6, "nothing judged twice for one delivery")

    def test_a_joined_body_already_here_is_not_verified_again(self):
        """Astra, 20 Dec 2026: a body joined to an inv that a data reply already brought costs no second verify
        (each verify of a reservation asks Core; under load these doubles delayed the rosettes)."""
        calls = []
        sim = Sim([1, 2], line(2), verify_2=lambda kind, data: calls.append(kind) or verify(kind, data))
        relay = sim.relays[2]
        data = signed(b"report-joined" + b"p" * 60)
        h = relay.publish("report", data)
        calls.clear()
        relay._bodies.append((1, bytes.fromhex(h), "report", data))
        relay._take_bodies(0.0)
        self.assertEqual((calls, relay.stats["duplicate"] >= 1), ([], True))

    def test_an_urgent_hash_asked_again_stays_first(self):
        """Fable audit of ac5c291e (D5): a reservation whose request expired is asked again first, elsewhere too."""
        sim = Sim([1, 2], line(2))
        relay = sim.relays[2]
        state = relay._peer(1)
        others = ["%02x" % i * 32 for i in range(1, 4)]
        relay._on_inv("p", state, {"v": 1, "t": "inv", "h": "".join(others), "s": [10, 10, 10]}, 0.0)
        urgent = "ef" * 32
        relay._on_inv("p", state, {"v": 1, "t": "inv", "h": urgent, "s": [10], "u": [0]}, 0.0)
        key = next(iter(state.wanted))
        del state.wanted[key]
        relay._want(state, key, 10)
        self.assertEqual(next(iter(state.wanted)), key)

    def test_a_reservation_whose_answer_is_lost_comes_from_another_neighbour_within_seconds(self):
        """WIZZ bench, 19 Dec 2026: one reservation reached node B 70 s after A. A lost exchange cost the 15 s of its
        lifetime, then the silent backoff. As Bitcoin Core asks a stalled block of another peer after 2 s, an urgent
        piece not delivered within URGENT_STALL is asked of another neighbour that announced it."""
        for older_origin in (True, False):
            sim = Sim([1, 2, 3], [(1, 2), (1, 3), (2, 3)])
            if older_origin:  # an origin that does not put its urgent pieces in its inv: the stall fallback
                sim.relays[1]._own = type("Never", (), {"add": lambda *a: None, "__contains__": lambda *a: False})()
            lost = []

            def drop(src, dst, frame):
                carries = frame.get("t") == "data" or (frame.get("t") == "inv" and "p" in frame)
                if (src, dst) == (1, 2) and carries and not lost:
                    lost.append(frame)
                    return True
                return False
            sim.net.drop = drop
            start = sim.clock.t
            reservation = sim.relays[1].publish("reservation", signed(b"r-lost-answer"))
            sim.run_until(lambda: sim.relays[2].has(reservation), limit=20000)
            self.assertEqual(len(lost), 1, "the first frame carrying it to node 2 was lost")
            if older_origin:
                self.assertLess(sim.arrivals[2][reservation] - start, 3.0)
                self.assertGreaterEqual(sim.relays[2].stats["stalled"], 1)
            else:  # node 3 had it in the inv of node 1 and offers it to node 2 at once (Astra: 2 040 -> 50 ms)
                self.assertLess(sim.arrivals[2][reservation] - start, 0.5)
                self.assertGreaterEqual(sim.relays[3].stats["bodies_in"], 1)

    def test_an_urgent_piece_travels_in_the_inv_of_its_origin(self):
        """BIP 152 style: no get, no data frame for an urgent piece published here; an ordinary one keeps inv/get."""
        sim = Sim([1, 2], line(2))
        frames = []
        sim.net.drop = lambda src, dst, frame: frames.append(frame.get("t")) and False
        start = sim.clock.t
        reservation = sim.relays[1].publish("reservation", signed(b"r-in-inv"))
        sim.run_until(lambda: sim.relays[2].has(reservation), limit=2000)
        self.assertLess(sim.arrivals[2][reservation] - start, 0.1)
        self.assertNotIn("data", frames)
        audit = sim.publish(1, 1, prefix=b"q")[0]
        sim.run_until(lambda: sim.relays[2].has(audit), limit=2000)
        self.assertIn("data", frames)

    def test_a_failed_delivery_is_offered_again_never_lost(self):
        """Astra, 20 Dec 2026: the relay marked a piece seen before the application took it; one failed delivery
        (a report the gateway could not stage at that instant) lost it for good. It is offered again here."""
        sim = Sim([1, 2], line(2))
        original, failures = sim.relays[2].on_piece, []

        def flaky(hexid, kind, data):
            if not failures:
                failures.append(hexid)
                return False
            return original(hexid, kind, data)
        sim.relays[2].on_piece = flaky
        h = sim.relays[1].publish("report", signed(b"report-flaky" + b"r" * 60))
        sim.run_until(lambda: h in sim.arrivals[2], limit=300)
        self.assertEqual(failures, [h])
        self.assertGreaterEqual(sim.relays[2].stats["redelivered"], 1)

    def test_a_reservation_waiting_for_its_report_goes_on_when_the_report_arrives(self):
        """Astra, 20 Dec 2026 (bench zero-doublon10, range 5): a reservation waiting for its owner's report on its
        previous range was judged again only at 1, 3, 7, 15, 31 and 63 s. It is judged again when the report is
        delivered, whatever its count of tries."""
        reports = set()

        def judge(kind, data):
            if kind == "reservation":
                return True if reports else None
            if kind == "report":
                reports.add(data)
            return verify(kind, data)
        sim = Sim([1, 2], line(2), verify_2=judge)
        sim.run_until(lambda: sim.relays[1]._peers and sim.relays[2]._peers, limit=500)
        r = sim.relays[1].publish("reservation", signed(b"reservation-next" + b"n" * 60))
        key = bytes.fromhex(r)
        sim.run_until(lambda: key in sim.relays[2]._pending and sim.relays[2]._pending[key][3] >= 2, limit=1000)
        sim.relays[1].publish("report", signed(b"report-previous" + b"p" * 60))
        start = sim.clock.t
        sim.run_until(lambda: r in sim.arrivals[2], limit=2000)
        self.assertLess(sim.clock.t - start, 0.5, "judged again as soon as the report was delivered")

    def test_an_urgent_piece_never_waits_behind_ordinary_exchanges(self):
        """Bench zero-doublon9 (20 Dec 2026): a reservation reached node D 7 s after its door. With the relay's own
        exchanges to a neighbour all taken by ordinary pieces, an urgent one leaves at once on a reserved control
        exchange, still within the Core's limits (4 per neighbour, 32 in all), and alone urgent pieces use it."""
        sim = Sim([1, 2], line(2), max_per_peer=2, max_in_flight=16)
        sim.run_until(lambda: sim.relays[1]._peers and sim.relays[2]._peers, limit=500)
        sim.frozen.add(2)  # a busy neighbour: it answers nothing for now
        sim.publish(1, 40, size=2000)
        sim.relays[1].flush()
        state = next(iter(sim.relays[1]._peers.values()))
        self.assertEqual(len(state.outstanding), 2, "ordinary pieces fill the relay's own exchanges")
        sim.publish(1, 5, size=2000, prefix=b"more")
        sim.relays[1].flush()
        self.assertEqual(len(state.outstanding), 2, "an ordinary piece never takes the control exchange")
        sim.relays[1].publish("reservation", signed(b"reservation-1" + b"r" * 80))
        sim.relays[1].flush()
        self.assertEqual(len(state.outstanding), 3, "the urgent piece left at once")
        self.assertLessEqual(len(state.outstanding), work_relay.MAX_PER_PEER)
        kinds = [items for kind, items, _ in state.outstanding.values()]
        self.assertTrue(any(len(items) == 1 for items in kinds), "alone in its frame")

    def test_urgent_pieces_leave_together_before_the_work_that_follows_them(self):
        """WIZZ zero-doublon18 (20 Dec 2026): reservations that came with ordinary pieces were forwarded only once the
        whole turn was over (their judgements and deliveries, 1.5 to 5 s under load). They leave for the next
        neighbour before any ordinary piece is judged, and together in one frame: one frame per piece used up the
        control lane in a burst (Astra, NO-GO of 20 Dec 2026)."""
        seen, frames = [], []
        reservations = [signed(b"reservation-%d" % i + b"r" * 80) for i in range(4)]
        ids = [piece_id("reservation", r) for r in reservations]
        audit = signed(b"audit-3" + b"a" * 80)

        def slow_verify(kind, data):
            if kind == "audit":
                for _ in range(4):
                    sim.net.deliver()  # what node 2 sent so far reaches node 3's Core (one frame per call)
                seen.append([sim.net.inv_to[3, h.hex()] for h in ids])
            return verify(kind, data)
        sim = Sim([1, 2, 3], line(3), verify_2=slow_verify)
        sim.run_until(lambda: all(r._peers for r in sim.relays.values()), limit=500)
        spy = sim.net._spy

        def count(src, dst, payload):
            if (src, dst) == (2, 3) and json.loads(payload)["t"] == "inv":
                frames.append(payload)
            spy(src, dst, payload)
        sim.net._spy = count
        relay = sim.relays[2]
        relay._bodies.append((1, piece_id("audit", audit), "audit", audit))
        relay._bodies.extend((1, h, "reservation", r) for h, r in zip(ids, reservations))
        relay.control_turn()
        relay.maintain()
        self.assertEqual(seen, [[1, 1, 1, 1]], "announced to node 3 before node 2 judged the ordinary piece")
        self.assertEqual(len(frames), 2, "the first at once, the next ones together")

    def test_a_reservation_that_comes_during_a_costly_turn_waits_one_piece_at_most(self):
        """WIZZ zero-doublon22 (20 Dec 2026): on the relay's single thread a report took up to 1.7 s to judge and
        1.6 s to deliver; a reservation an inv brought during such a turn waited up to 12 s for its end. The
        network thread judges, sends and delivers it meanwhile."""
        seen = []
        reservation = signed(b"reservation-late" + b"r" * 80)
        rid = piece_id("reservation", reservation)
        reports = [signed(b"report-%d" % i + b"p" * 80) for i in range(3)]

        def costly(kind, data):
            if kind == "report":
                if not seen:
                    relay._bodies.append((1, rid, "reservation", reservation))  # meanwhile, from the offer thread
                    relay.control_turn()  # the network thread, while this one is inside the piece
                seen.append(relay.has(rid.hex()))
            return verify(kind, data)
        sim = Sim([1, 2], line(2), verify_2=costly)
        sim.run_until(lambda: all(r._peers for r in sim.relays.values()), limit=500)
        relay = sim.relays[2]
        relay._bodies.extend((1, piece_id("report", r), "report", r) for r in reports)
        relay._take_bodies(sim.clock())
        self.assertEqual(seen, [True, True, True], "judged during the costly piece")
        self.assertIn(rid.hex(), sim.arrivals[2], "and delivered")

    def test_an_urgent_hash_announced_during_a_costly_turn_is_asked_for_at_once(self):
        """WIZZ zero-doublon22: an urgent hash announced without its body during a long turn was asked for only at
        the turn's end. The network thread asks for it during the costly piece."""
        seen = []
        wanted = bytes([5]) * 32
        pieces = [signed(b"audit-%d" % i + b"p" * 80) for i in range(2)]

        def costly(kind, data):
            if kind == "audit":  # an ordinary piece: its own storing sends nothing at once
                if not seen:
                    with relay._lock:  # meanwhile, from the offer thread: an inv announced it without its body
                        relay._urgent.add(wanted, True)
                        relay._want(relay._peers[1], wanted, 200, front=True)
                    relay.control_turn()  # the network thread, while this one is inside the piece
                seen.append(any(wanted.hex() in e.get("payload", "") for e in sim.net.cores[2].exchanges))
            return verify(kind, data)
        sim = Sim([1, 2], line(2), verify_2=costly)
        sim.run_until(lambda: all(r._peers for r in sim.relays.values()), limit=500)
        relay = sim.relays[2]
        relay._bodies.extend((1, piece_id("audit", r), "audit", r) for r in pieces)
        relay._take_bodies(sim.clock())
        self.assertEqual(seen, [True, True])

    def _sent_to(self, sim, src, dst, h):
        text = h.hex()
        return (sim.net.inv_to[dst, text] > 0
                or any(text in e["payload"] for e in sim.net.cores[src].exchanges if e["here"] and e["peer"] == dst))

    def test_reports_never_take_the_exchange_a_reservation_needs(self):
        """Astra (NO-GO of 20 Dec 2026), reproduced: 1 -> 2 -> 3, six reports judged by 2 at 700 ms each while the
        network moves on; three report announcements took 2's exchanges towards 3 and a reservation accepted
        meanwhile was still queued 2 s later. The last exchange is kept for lease ends and reservations, and the acks
        already arrived are taken between two costly pieces."""
        judged = []
        reservation = signed(b"reservation-late" + b"r" * 80)
        rid = piece_id("reservation", reservation)
        reports = [signed(b"report-%d" % i + b"p" * 80) for i in range(6)]

        def costly(kind, data):
            if kind == "report":
                judged.append(self._sent_to(sim, 2, 3, rid))
                if len(judged) == 3:
                    relay._bodies.append((1, rid, "reservation", reservation))  # meanwhile, from the offer thread
                sim.clock.t += 0.7
                for _ in range(3):  # the network and node 3 go on while node 2 judges
                    sim.relays[3].step()
                    sim.net.deliver()
                    sim.net.deliver()
                    while (m := relay.transport.poll(True, 0)) is not None:
                        relay.handle_reply(m["peer"], m["id"], m["payload"])
                    relay.control_turn()  # node 2's network thread goes on too
            return verify(kind, data)
        sim = Sim([1, 2, 3], line(3), verify_2=costly, max_per_peer=2, max_in_flight=16)  # as NeighbourRelay
        sim.run_until(lambda: all(r._peers for r in sim.relays.values()), limit=500)
        relay = sim.relays[2]
        relay._bodies.extend((1, piece_id("report", r), "report", r) for r in reports)
        relay._take_bodies(sim.clock())
        self.assertEqual(judged, [False, False, False, True, True, True], "sent before the next costly piece")

    def test_an_audit_take_keeps_the_reserved_exchange(self):
        """Bench zero-doublon27 (20 Dec 2026): with the reserved exchange kept for reservations alone, an audit take
        never reached node C and a second miner began the same audit there. A take is a reservation of an audit."""
        judged = []
        take = signed(b"taken-audit-late" + b"t" * 80)
        tid = piece_id("taken-audit", take)
        reports = [signed(b"report-%d" % i + b"u" * 80) for i in range(6)]

        def costly(kind, data):
            if kind == "report":
                judged.append(self._sent_to(sim, 2, 3, tid))
                if len(judged) == 3:
                    relay._bodies.append((1, tid, "taken-audit", take))
                sim.clock.t += 0.7
                for _ in range(3):
                    sim.relays[3].step()
                    sim.net.deliver()
                    sim.net.deliver()
                    while (m := relay.transport.poll(True, 0)) is not None:
                        relay.handle_reply(m["peer"], m["id"], m["payload"])
                    relay.control_turn()  # node 2's network thread goes on too
            return verify(kind, data)
        sim = Sim([1, 2, 3], line(3), verify_2=costly, max_per_peer=2, max_in_flight=16)
        sim.run_until(lambda: all(r._peers for r in sim.relays.values()), limit=500)
        relay = sim.relays[2]
        relay._bodies.extend((1, piece_id("report", r), "report", r) for r in reports)
        relay._take_bodies(sim.clock())
        self.assertEqual(judged, [False, False, False, True, True, True])

    def test_a_ready_local_take_leaves_even_when_every_take_judged_waits(self):
        """Astra (NO-GO of 20 Dec 2026 on 6eb80889), reproduced: at each network turn an incoming take waits for its
        report (verdict None); it then sent nothing, and this node's own take stayed queued four passes."""
        judged = []
        mine = signed(b"taken-audit-mine" + b"k" * 80)
        mid = piece_id("taken-audit", mine)
        pieces = [signed(b"audit-%d" % i + b"w" * 80) for i in range(5)]  # costly, not urgent: storing them sends nothing

        def costly(kind, data):
            if kind == "taken-audit" and data.startswith(b"wait"):
                return None  # its report is not here yet: held, not refused
            if kind == "audit":
                judged.append(self._sent_to(sim, 2, 3, mid))
                if len(judged) == 1:
                    relay.publish("taken-audit", mine, flush=False)  # this node's take, ready
                late = signed(b"wait-%d" % len(judged) + b"z" * 80)
                relay._bodies.append((1, piece_id("taken-audit", late), "taken-audit", late))
                relay.control_turn()  # the network thread, while this one is inside the piece
            return verify(kind, data)
        sim = Sim([1, 2, 3], line(3), verify_2=costly)
        sim.run_until(lambda: all(r._peers for r in sim.relays.values()), limit=500)
        relay = sim.relays[2]
        relay._bodies.extend((1, piece_id("audit", r), "audit", r) for r in pieces)
        relay._take_bodies(sim.clock())
        self.assertEqual(judged, [False, True, True, True, True])

    def test_a_reservation_never_waits_behind_a_report_written_to_the_database(self):
        """Bench zero-doublon34 (20 Dec 2026): staging a report in the node's database took up to 2 s on the relay's
        single thread, and a reservation judged after it reached its neighbours 3 s late. A report is delivered by one
        writer thread; the reservation is delivered at once, the report once its write is done, and a refusal for
        now is offered again as before."""
        import threading
        sim = Sim([1, 2, 3], line(3))
        sim.run_until(lambda: all(r._peers for r in sim.relays.values()), limit=500)
        relay = sim.relays[2]
        relay.background_kinds = frozenset({"report"})
        writing, delivered, refused = threading.Event(), [], []

        def on_piece(hexid, kind, data):
            if kind == "report":
                writing.wait(5)
                if not refused:
                    refused.append(hexid)
                    return False  # refused for now: offered again later
            delivered.append(kind)
            return True
        relay.on_piece = on_piece
        report, reservation = signed(b"report-db" + b"d" * 80), signed(b"reservation-db" + b"e" * 80)
        relay._deliver([(piece_id("report", report), "report", report),
                        (piece_id("reservation", reservation), "reservation", reservation)])
        self.assertEqual(delivered, ["reservation"], "the reservation does not wait for the report's write")
        writing.set()
        relay._writes.join()
        self.assertEqual(len(relay._redeliver), 1, "a report refused for now is offered again")
        relay._retry_deliveries(sim.clock() + 10)
        relay._writes.join()
        self.assertEqual(delivered, ["reservation", "report"])
        self.assertEqual(relay.stats["background"], 2)

    def test_a_take_waiting_for_a_report_is_woken_once_the_writer_delivered_it(self):
        """Bench zero-doublon37 (20 Dec 2026): a take waiting for a report was woken when the report was received,
        judged before the writer thread had written it, stayed "not yet", and its wake was spent: the report's audits
        never reached a block. As Bitcoin Core's orphanage, the waiting pieces are judged again once the report is
        delivered, not when it is received."""
        import threading
        written, judged = threading.Event(), []

        def judge(kind, data):
            if kind == "taken-audit":
                judged.append(written.is_set())
                return True if written.is_set() else None
            return verify(kind, data)

        def keys(kind, data):
            return ({("report", 1)}, ()) if kind == "taken-audit" else ((), {("report", 1)})
        sim = Sim([1, 2], line(2), verify_2=judge, wake_keys=keys)
        relay = sim.relays[2]
        relay.background_kinds = frozenset({"report"})
        relay.on_piece = lambda hexid, kind, data: written.set() or True
        relay._hold(b"\x07" * 32, "taken-audit", signed(b"take-w" + b"y" * 40), 1, 0, 100.0)
        report = signed(b"report" + b"w" * 60)
        relay._accept(b"\x01" * 32, "report", report, source=1)
        relay._recheck_pending(1.0, control=True)
        self.assertEqual(judged, [], "not judged before the report is written")
        relay._deliver([(b"\x01" * 32, "report", report)])
        relay._writes.join()
        relay._recheck_pending(2.0, control=True)
        self.assertEqual(judged, [True], "judged once the report is written")

    def test_an_urgent_piece_is_never_held_behind_a_costly_judgement(self):
        """Astra (20 Dec 2026): judgements of 700, 50 and 700 ms held the second piece 700 ms, past URGENT_HOLD.
        What waits leaves before a costly piece is judged."""
        sent_before = []
        reports = [signed(b"report-%d" % i + b"q" * 80) for i in range(3)]
        ids = [piece_id("report", r) for r in reports]
        times = iter((0.7, 0.05, 0.7))

        def costly(kind, data):
            if kind == "report":
                sent_before.append([self._sent_to(sim, 2, 3, h) for h in ids])
                sim.clock.t += next(times)
            return verify(kind, data)
        sim = Sim([1, 2, 3], line(3), verify_2=costly)
        sim.run_until(lambda: all(r._peers for r in sim.relays.values()), limit=500)
        relay = sim.relays[2]
        relay._bodies.extend((1, h, "report", r) for h, r in zip(ids, reports))
        relay._take_bodies(sim.clock())
        self.assertTrue(sent_before[2][1], "the second report left before the third was judged")

    def test_a_burst_of_local_urgent_pieces_leaves_in_one_frame(self):
        """Astra, NO-GO of 20 Dec 2026, replayed: four local reservations published before any answer, then one
        flush, leave as one inv of four; a flush per publication sent three single-piece frames and kept the fourth."""
        sim = Sim([1, 2], line(2))
        sim.run_until(lambda: all(r._peers for r in sim.relays.values()), limit=500)
        relay = sim.relays[1]
        before = relay.stats["inv_frames"]
        for i in range(4):
            relay.publish("reservation", signed(b"burst-%d" % i + b"r" * 80), flush=False)
        relay.flush()
        self.assertEqual(relay.stats["inv_frames"] - before, 1)
        self.assertEqual(sum(len(s.invq) for s in relay._peers.values()), 0)

    def test_an_offer_put_back_never_goes_before_an_urgent_piece(self):
        """Astra, point 2 (20 Dec 2026): an ordinary offer that expired unanswered went back to the head of the queue,
        before the urgent piece waiting there, and the control lane, which looks at the head, no longer saw it."""
        sim = Sim([1, 2], line(2), max_per_peer=2, max_in_flight=16)
        sim.run_until(lambda: sim.relays[1]._peers and sim.relays[2]._peers, limit=500)
        sim.frozen.add(2)
        relay = sim.relays[1]
        peer, state = next(iter(relay._peers.items()))
        state.blocked_until = float("inf")  # its Core refuses for now: the urgent piece stays queued
        relay.publish("reservation", signed(b"reservation-2" + b"r" * 80), flush=False)
        urgent = next(iter(state.invq))
        ordinary = [(bytes([9]) * 32, 0)]
        relay._store[ordinary[0][0]] = ("audit", b"x")
        relay._undo(peer, state, "inv", ordinary)
        self.assertEqual(next(iter(state.invq)), urgent, "the urgent piece stays first")
        self.assertTrue(relay._urgent_first(state))

    def test_an_expired_ordinary_get_never_hides_an_urgent_hash_from_the_control_lane(self):
        """Astra, NO-GO of 20 Dec 2026, replayed: an ordinary get expired and went back to the head of the queue, in
        front of an urgent hash announced without its body; the control lane looked at the head only and the urgent
        hash waited. It is found wherever it sits, and a full queue drops an ordinary hash, never it."""
        sim = Sim([1, 2], line(2), max_queue=4)
        relay = sim.relays[1]
        peer = 2
        state = relay._peer(peer)
        urgent = bytes([7]) * 32
        relay._urgent.add(urgent, True)
        relay._want(state, urgent, 100)
        ordinary = bytes([8]) * 32
        relay._want(state, ordinary, 100, front=True)  # what _undo does with an expired ordinary get
        self.assertEqual(next(iter(state.wanted)), urgent, "an ordinary hash asked again goes behind it")
        state.wanted.move_to_end(urgent)  # wherever it sits
        self.assertTrue(relay._urgent_first(state))
        built = relay._build_get(peer, state, sim.clock(), urgent_only=True)
        self.assertEqual([h for h, _ in built[1]], [urgent], "the control lane asks for it, alone")
        relay._in_flight.pop(urgent, None)
        relay._want(state, urgent, 100)
        for i in range(10):
            relay._want(state, bytes([20 + i]) * 32, 100)
        self.assertIn(urgent, state.wanted, "a full queue never drops it")
        self.assertLessEqual(len(state.wanted), 4)
        for i in range(10):
            relay._want(state, bytes([40 + i]) * 32, 100, front=True)
        self.assertIn(urgent, state.wanted)

    def test_a_full_announce_queue_drops_an_ordinary_hash_never_an_urgent_one(self):
        """Astra, NO-GO of 20 Dec 2026: an ordinary piece added to a full queue dropped its head, the urgent piece."""
        sim = Sim([1, 2], line(2), max_queue=4)
        relay = sim.relays[1]
        state = relay._peer(2)
        state.blocked_until = float("inf")  # its Core refuses for now: everything stays queued
        reservation = bytes.fromhex(relay.publish("reservation", signed(b"r-head"), flush=False))
        for i in range(12):
            relay.publish("audit", signed(b"z%06d" % i + b"x" * 120), flush=False)
        self.assertIn(reservation, state.invq)
        self.assertLessEqual(len(state.invq), 4)
        self.assertEqual(relay._build_inv(state, urgent_only=True)[1][0][0], reservation)

    def test_a_wake_never_rejudges_pieces_waiting_for_a_block(self):
        """Astra, review of 20 Dec 2026 (and the rosettes of bench zero-doublon10): a wake at each delivery
        re-judged every waiting piece five times a second on the relay's single thread. Only pieces in their first
        wait are woken; one waiting for a block keeps its timer (1, 2, 4... s)."""
        calls = []

        def judge(kind, data):
            if kind == "rosette":
                calls.append(kind)
                return None  # its audit is not in a block yet
            return verify(kind, data)
        sim = Sim([1, 2], line(2), verify_2=judge)
        for i in range(50):
            sim.relays[1].publish("rosette", signed(b"ros%03d" % i), flush=False)
        sim.relays[1].flush()
        sim.run_until(lambda: len(sim.relays[2]._pending) == 50, limit=2000)
        sim.run_until(lambda: all(e[3] >= 1 for e in sim.relays[2]._pending.values()), limit=2000)
        before = len(calls)
        for i in range(30):  # a delivery every 0.1 s for 3 s
            sim.relays[1].publish("audit", signed(b"aud%03d" % i + b"x" * 40))
            for _ in range(10):
                sim.tick()
        self.assertLessEqual(len(calls) - before, 3 * 50, "timers only: at most a few checks per waiting piece")

    def test_a_wake_never_rejudges_a_fresh_ordinary_piece(self):
        """Benches zero-doublon10 and 11 (WIZZ, 25 miners, 20 Dec 2026): pieces under a second old were judged five
        times a second, each judgement asking Core on the relay's single thread. Only urgent pieces are woken."""
        calls = []

        def judge(kind, data):
            if kind == "rosette":
                calls.append(kind)
                return None
            return verify(kind, data)
        sim = Sim([1, 2], line(2), verify_2=judge)
        sim.run_until(lambda: sim.relays[1]._peers and sim.relays[2]._peers, limit=500)
        for i in range(20):
            sim.relays[1].publish("rosette", signed(b"fresh%03d" % i), flush=False)
        sim.relays[1].flush()
        sim.run_until(lambda: len(sim.relays[2]._pending) == 20, limit=2000)
        before = len(calls)
        for i in range(8):  # a delivery every 0.1 s during the rosettes' first second
            sim.relays[1].publish("audit", signed(b"aud-fresh%03d" % i + b"x" * 40))
            for _ in range(10):
                sim.tick()
        self.assertLessEqual(len(calls) - before, 20, "each fresh rosette judged again once, on its own timer")

    def test_a_take_that_comes_with_its_report_is_delivered_at_once(self):
        """Fable and Astra, 20 Dec 2026: a reply was judged whole before anything was delivered, so a take whose
        report came in the same reply waited for its report up to 32 s (A, bench zero-doublon5). Its report's
        delivery wakes it."""
        sim = Sim([1, 2], line(2), verify_2=lambda kind, data: (
            None if kind == "taken-audit" and not any(k == "report" for k in kinds) else verify(kind, data)))
        kinds, record = [], sim.relays[2].on_piece

        def arrived(hexid, kind, data):
            kinds.append(kind)
            record(hexid, kind, data)
        sim.relays[2].on_piece = arrived
        start = sim.clock.t
        take = sim.relays[1].publish("taken-audit", signed(b"t-1"), flush=False)
        report = sim.relays[1].publish("report", signed(b"rep-1"), flush=False)
        sim.relays[1].flush()
        sim.run_until(lambda: sim.relays[2].has(take) and sim.relays[2].has(report), limit=2000)
        self.assertLess(sim.arrivals[2][take] - start, 0.5)
        self.assertLessEqual(sim.relays[2].stats["not_yet"], 1, "woken by its report")

    def test_a_backed_off_neighbour_still_gets_an_urgent_piece(self):
        """A neighbour backed off for unanswered offers (up to SILENT_BACKOFF_MAX) still gets a reservation at once,
        one frame at a time. Once it answers, it is no longer backed off: the rest follows."""
        sim = Sim([1, 2], line(2))
        state = sim.relays[1]._peer(2)
        state.silent, state.quiet_until = 6, sim.clock.t + 600.0
        start = sim.clock.t
        audit = sim.publish(1, 1, prefix=b"o")[0]
        reservation = sim.relays[1].publish("reservation", signed(b"r-backed-off"))
        sim.run_until(lambda: sim.relays[2].has(reservation), limit=2000)
        self.assertLess(sim.arrivals[2][reservation] - start, 2.0)
        sim.run_until(lambda: sim.relays[2].has(audit), limit=2000)
        self.assertEqual((state.silent, state.quiet_until), (0, 0.0))

    def test_an_older_node_ignores_the_urgent_list(self):
        """The "u" list is optional: a frame without it is read as before, a bad one is refused."""
        sim = Sim([1, 2], line(2))
        relay = sim.relays[2]
        state = relay._peer(1)
        h = "ab" * 32
        self.assertIn('"ack"', relay._on_inv("p", state, {"v": 1, "t": "inv", "h": h, "s": [10]}, 0.0))
        with self.assertRaises(ValueError):
            relay._on_inv("p", state, {"v": 1, "t": "inv", "h": "cd" * 32, "s": [10], "u": [3]}, 0.0)

    def test_ring_of_five_reaches_everyone_once(self):
        sim = Sim(range(1, 6), ring(5))
        ids = sim.publish(1, 20)
        ticks = sim.run_until(lambda: sim.have_all(range(1, 6), ids))
        self.assertLess(ticks, 100)
        for n in range(2, 6):
            for h in ids:
                self.assertEqual(sim.net.data_to[n, h], 1, "each node receives each piece once")
        self.assert_no_resend(sim)
        self.assertEqual(sum(r.stats["full"] for r in sim.relays.values()), 0)
        self.assertEqual(sim.net.refused, 0)

    def test_line_of_five_both_ends(self):
        sim = Sim(range(1, 6), line(5))
        left, right = sim.publish(1, 50, prefix=b"L"), sim.publish(5, 50, prefix=b"R")
        sim.run_until(lambda: sim.have_all(range(1, 6), left + right))
        self.assert_no_resend(sim)
        self.assertEqual(sim.net.refused, 0)

    def test_burst_of_200_is_batched(self):
        sim = Sim(range(1, 6), ring(5))
        ids = sim.publish(1, 200)
        ticks = sim.run_until(lambda: sim.have_all(range(1, 6), ids))
        # Bench 0 sent one frame per message and per link: 200 offers per link.
        self.assertLess(sim.net.frames["data"], 40)
        self.assertLess(sim.net.frames["inv"], 60)
        self.assertLess(ticks, 100)
        self.assertEqual(sum(r.stats["full"] for r in sim.relays.values()), 0)
        self.assertEqual(sim.net.refused, 0)
        for n in range(2, 6):
            self.assertEqual(sum(sim.net.data_to[n, h] for h in ids), 200)
        self.assert_no_resend(sim)

    def test_node_removal_reroutes_and_releases_requests(self):
        sim = Sim(range(1, 6), ring(5))
        before = sim.publish(1, 30, prefix=b"a")
        sim.run_until(lambda: sim.have_all(range(1, 6), before))
        burst = sim.publish(1, 200, prefix=b"b")
        sim.tick(); sim.tick(); sim.tick()
        sim.net.remove(2)
        for _ in range(2):  # peer refresh happens once per second of model time
            sim.clock.t += 1.0
            sim.tick()
        rest = [3, 4, 5]
        sim.run_until(lambda: sim.have_all(rest, burst))
        for n in [1] + rest:
            self.assertNotIn(2, sim.relays[n]._peers)
            self.assertFalse([h for h, p in sim.relays[n]._in_flight.items() if p == 2])
        after = sim.publish(3, 20, prefix=b"c")
        sim.run_until(lambda: sim.have_all([1, 4, 5], after))
        self.assertGreaterEqual(sim.relays[1].stats["peer_lost"], 1)

    def test_invalid_piece_is_never_relayed(self):
        sim = Sim(range(1, 6), ring(5), verify_1=lambda kind, data: True)
        bad = sim.relays[1].publish("audit", b"forged" + b"\0" * 40)
        good = sim.publish(1, 5)
        sim.run_until(lambda: sim.have_all(range(1, 6), good))
        for _ in range(50):
            sim.tick()
        for n in range(2, 6):
            self.assertFalse(sim.relays[n].has(bad))
        self.assertEqual(sim.relays[2].stats["invalid"], 1)
        self.assertEqual(sim.relays[5].stats["invalid"], 1)
        for n in (3, 4):
            self.assertEqual(sim.net.inv_to[n, bad], 0, "a rejected piece was announced further")
            self.assertEqual(sim.net.data_to[n, bad], 0)
        for n in (2, 5):
            self.assertEqual(sim.net.data_to[n, bad], 1, "a rejected piece was requested again")
        # A local piece that fails verify is refused too.
        self.assertIsNone(sim.relays[2].publish("audit", b"forged" + b"\0" * 40))

    def test_duplicates_are_suppressed(self):
        sim = Sim(range(1, 4), [(1, 2), (2, 3), (1, 3)])
        piece = signed(b"same piece")
        h1 = sim.relays[1].publish("audit", piece)
        h3 = sim.relays[3].publish("audit", piece)  # published twice in the network
        self.assertEqual(h1, h3)
        self.assertEqual(sim.relays[1].publish("audit", piece), h1)  # no-op
        sim.run_until(lambda: sim.have_all([2], [h1]))
        for _ in range(30):
            sim.tick()
        self.assertEqual(sim.net.data_to[2, h1], 1, "requested from two neighbours")
        self.assertEqual(sim.net.data_to[1, h1] + sim.net.data_to[3, h1], 0)
        self.assertEqual(sum(r.stats["received"] for r in sim.relays.values()), 1)
        # Same bytes, other kind: another identity.
        self.assertNotEqual(sim.relays[1].publish("receipt", piece), h1)

    def test_one_request_in_flight_per_piece(self):
        sim = Sim(range(1, 5), [(1, 2), (1, 3), (2, 4), (3, 4)])
        ids = sim.publish(1, 100)
        peak = []
        sim.run_until(lambda: sim.have_all(range(1, 5), ids),
                      check=lambda: peak.append(len(sim.relays[4]._in_flight)))
        self.assertEqual(sum(sim.net.data_to[4, h] for h in ids), 100)
        self.assertLessEqual(max(peak), 100)

    def test_memory_caps(self):
        caps = dict(max_pieces=50, max_bytes=50 * 200, max_seen=120, max_known=64, max_queue=64)
        sim = Sim([1, 2, 3], line(3), **caps)
        worst = Counter()

        def check():
            for relay in sim.relays.values():
                snap = relay.snapshot()
                for key, value in snap.items():
                    worst[key] = max(worst[key], value)
        for i in range(10):
            sim.publish(1, 50, size=120, prefix=b"m%d-" % i)
            for _ in range(5):
                sim.tick()
                check()
        for _ in range(200):
            sim.tick()
            check()
        self.assertLessEqual(worst["pieces"], 50)
        self.assertLessEqual(worst["bytes"], 50 * 200)
        self.assertLessEqual(worst["seen"], 120)
        self.assertLessEqual(worst["known"], 64)
        self.assertLessEqual(worst["sent"], 64)
        self.assertLessEqual(worst["invq"], 64)
        self.assertLessEqual(worst["wanted"], 64)
        self.assertLessEqual(worst["outstanding"], work_relay.MAX_PER_PEER)
        self.assertGreater(sim.relays[3].stats["received"], 0)
        # The newest pieces are kept and reached the far end.
        last = sim.publish(1, 10, prefix=b"last")
        sim.run_until(lambda: sim.have_all([3], last))

    def test_stuck_neighbour_blocks_nobody_and_catches_up(self):
        sim = Sim([1, 2, 3], [(1, 2), (1, 3)])
        sim.frozen.add(2)  # Core connected, relay asleep: its slots fill up
        ids = sim.publish(1, 200)
        sim.run_until(lambda: sim.have_all([3], ids), limit=200)
        self.assertLessEqual(len(sim.relays[1]._peers[2].outstanding), 4)
        self.assertLessEqual(sim.relays[1].stats["full"], 5)
        for _ in range(10):
            sim.clock.t += 2.0  # past the 15 s lifetime
            sim.tick()
        sim.frozen.clear()
        sim.run_until(lambda: sim.have_all([2], ids))
        self.assertGreater(sim.relays[1].stats["expired"], 0)
        self.assert_no_resend(sim)

    def test_frames_stay_under_64_kb(self):
        sim = Sim([1, 2], [(1, 2)], max_pieces=5000, max_seen=10000)
        many = sim.publish(1, 2000, size=10, prefix=b"t")
        big = [sim.relays[1].publish("report", signed(b"B%d" % i + b"y" * 40000)) for i in range(5)]
        sim.run_until(lambda: sim.have_all([2], many + big))
        self.assertLessEqual(sim.net.max_frame, 64 * 1024)
        self.assertLess(sim.net.frames["inv"], 10)
        with self.assertRaises(ValueError):
            sim.relays[1].publish("report", b"z" * (work_relay.MAX_PIECE + 1))
        with self.assertRaises(ValueError):
            sim.relays[1].publish("Bad Kind", b"z")

    def test_garbage_is_answered_and_ignored(self):
        sim = Sim([1, 2], [(1, 2)])
        relay = sim.relays[1]
        for junk in ("{", "[]", '{"v":"pgnrelay1","t":"inv","h":"zz","s":[1]}',
                     '{"v":"pgnrelay1","t":"get","h":"' + "a" * 63 + '"}',
                     '{"v":"pgnrelay1","t":"what"}', '{"v":"other","t":"inv"}'):
            answer = relay.handle_offer(2, "0" * 32, junk)
            self.assertTrue(work_relay.is_relay_frame(answer))
        self.assertEqual(relay.stats["bad_frame"], 6)
        self.assertFalse(relay.handle_reply(2, "1" * 32, '{"v":"pgnrelay1","t":"data","p":[]}'))
        # A forged data reply cannot inject an unrequested piece.
        relay.refresh_peers()
        relay._peers[2].outstanding["2" * 32] = ("get", [(b"\1" * 32, 10)], 1e9)
        import base64
        sneaky = signed(b"sneaky")
        relay.handle_reply(2, "2" * 32, json.dumps({"v": "pgnrelay1", "t": "data",
                                                   "p": [["audit", base64.b64encode(sneaky).decode()]]}))
        self.assertFalse(relay.has(piece_id("audit", sneaky).hex()))
        self.assertEqual(relay.stats["unrequested"], 1)

    # --- review of 3d21adc: one test per robustness fix

    def test_lost_data_reply_is_sent_again_at_most_three_times(self):
        sim = Sim([1, 2, 3], line(3))
        lost = []

        def drop_two(src, dst, frame):
            if (src, dst) == (2, 3) and frame["t"] == "data" and frame["p"] and len(lost) < 2:
                lost.append(sim.clock.t)
                return True
            return False
        sim.net.drop = drop_two
        ids = sim.publish(1, 1)
        sim.run_until(lambda: sim.have_all([3], ids), limit=4000, dt=0.05)
        self.assertEqual(len(lost), 2)
        self.assertEqual(sim.net.data_sent[2, 3, ids[0]], 3)
        self.assertEqual(sim.relays[2].stats["resent"], 2)
        self.assertGreaterEqual(lost[1] - lost[0], work_relay.EXCHANGE_LIFETIME)
        # Every reply lost: three sends, then the neighbour refuses; nothing stays in flight.
        sim = Sim([1, 2, 3], line(3))
        sim.net.drop = lambda src, dst, frame: (src, dst) == (2, 3) and frame["t"] == "data" and bool(frame["p"])
        ids = sim.publish(1, 1)
        for _ in range(3000):
            sim.tick(0.05)
        self.assertEqual(sim.net.data_sent[2, 3, ids[0]], work_relay.RESEND_LIMIT)
        self.assertGreater(sim.relays[2].stats["resend_refused"], 0)
        self.assertFalse(sim.relays[3]._in_flight)

    def test_missing_answer_goes_back_to_other_neighbours(self):
        clock = Clock()

        class Recorder:
            sent = []

            def peers(self):
                return [2, 3]

            def send(self, peer, xid, reply, payload):
                self.sent.append((peer, xid, payload))
                return True

            def poll(self, reply, wait_ms, peer=None, id=None):
                return None
        transport = Recorder()
        relay = WorkRelay(transport, verify, clock=clock)
        relay.refresh_peers()
        piece = signed(b"wanted piece")
        h = piece_id("audit", piece)
        inv = work_relay._frame("inv", h=h.hex(), s=[len(piece)])
        relay.handle_offer(2, "a" * 32, inv)
        relay.handle_offer(3, "b" * 32, inv)
        relay.flush()
        asked = [(peer, xid) for peer, xid, payload in transport.sent if '"t":"get"' in payload]
        self.assertEqual(len(asked), 1, "asked from one neighbour only")
        first, xid = asked[0]
        other = 5 - first
        relay._peers[other].wanted.clear()  # e.g. trimmed: the fallback must not depend on it
        relay.handle_reply(first, xid, work_relay._frame("data", p=[], r="", w=""))
        self.assertNotIn(h, relay._in_flight)
        self.assertIn(h, relay._peers[other].wanted)
        transport.sent.clear()
        relay.flush()
        self.assertEqual([peer for peer, _, payload in transport.sent if h.hex() in payload], [other])

    def test_two_empty_replies_exhaust_the_sources_until_a_new_announcement(self):
        relay = WorkRelay(Net(Clock()).core(1), verify)
        h = piece_id("prior-answer", signed(b"old"))
        inv = work_relay._frame("inv", h=h.hex(), s=[35])
        for peer in (2, 3):
            relay.handle_offer(peer, "inv", inv)
        for peer in (2, 3):
            state = relay._peers[peer]
            _, items, _ = relay._build_get(peer, state, 0)
            answered(relay, peer, items)
        self.assertFalse(any(s.wanted for s in relay._peers.values()))
        relay.handle_offer(2, "fresh", inv)
        self.assertEqual(relay._build_get(2, relay._peers[2], 1)[1], [(h, 35)])

    def test_a_control_body_does_not_overtake_a_larger_predecessor(self):
        sim = Sim([1, 2], line(2))
        relay = sim.relays[1]
        state = relay._peer(2)
        for size in (100, 4000, 47000):
            relay.publish("reservation", signed(b"x" * size), flush=False)
        _, _, payload = relay._build_inv(state)
        self.assertEqual([i for i, _, _ in json.loads(payload)["p"]], [0])

    def test_a_new_answer_gets_a_turn_during_a_backlog_of_ordinary_requests(self):
        sim = Sim([1, 2], line(2), max_per_peer=2)
        relay = sim.relays[1]
        state = relay._peer(2)
        for i in range(24):
            relay._want(state, bytes([i]) * 32, 12000)
        answer = relay.publish("deposit-answer", signed(b"new"), flush=False)
        relay.flush()
        self.assertCountEqual([k for k, _, _ in state.outstanding.values()], ["inv", "get"])
        self.assertIn(bytes.fromhex(answer), state.known)

    def test_ordinary_inv_keeps_the_queued_order_of_successive_reservations(self):
        for with_answer in (False, True):
            with self.subTest(with_answer=with_answer):
                sim = Sim([1, 2], line(2))
                relay = sim.relays[1]
                state = relay._peer(2)
                first, second = [bytes.fromhex(relay.publish("reservation", signed(p), flush=False))
                                 for p in (b"first", b"second")]
                if with_answer:
                    relay.publish("deposit-answer", signed(b"reply"), flush=False)
                _, items, _ = relay._build_inv(state)
                self.assertEqual([h for h, _ in items[:2]], [second, first])
                relay._undo(2, state, "inv", items)
                expected = [h for h in state.invq if h in (first, second)]
                _, retried, _ = relay._build_inv(state)
                self.assertEqual([h for h, _ in retried[:2]], expected)
                relay._undo(2, state, "inv", retried)
                reserved = relay._control_inv(state)
                _, control, _ = relay._build_inv(state, urgent_only=True)
                self.assertEqual([h for h, _ in control], reserved)

    def test_answers_never_evict_a_reservation_from_a_full_queue(self):
        sim = Sim([1, 2], line(2), max_queue=3)
        relay = sim.relays[1]
        state = relay._peer(2)
        for i in range(3):
            relay.publish("prior-answer", signed(bytes([i])), flush=False)
        r = relay.publish("reservation", signed(b"r"), flush=False)
        self.assertIn(bytes.fromhex(r), state.invq)
        self.assertEqual(relay._control_inv(state), [bytes.fromhex(r)])

    def test_reservation_gets_the_last_inbound_slot_before_an_answer(self):
        sim = Sim([1, 2], line(2))
        sender, receiver = sim.relays.values()
        state = sender._peer(2)
        r = sender.publish("reservation", signed(b"r"), flush=False)
        answer = sender.publish("deposit-answer", signed(b"answer"), flush=False)
        _, _, payload = sender._build_inv(state)
        receiver._bodies.extend([None] * (work_relay.MAX_BODIES - 1))
        receiver.handle_offer(1, "offer", payload)
        self.assertEqual(receiver._bodies[-1][1], bytes.fromhex(r))
        self.assertNotIn(bytes.fromhex(answer), receiver._peers[1].urgent_get)

    def test_reloaded_answers_cannot_push_a_reservation_out_of_the_control_index(self):
        sim = Sim([1, 2], line(2))
        relay = sim.relays[1]
        state = relay._peer(2)
        r = relay.publish("reservation", signed(b"r"), flush=False)
        report = relay.publish("report", signed(b"parent"), flush=False)
        for i in range(2048):
            relay.publish("prior-answer", signed(i.to_bytes(2, "big")), flush=False)
        self.assertEqual(relay._control_inv(state), [bytes.fromhex(r)])
        _, items, _ = relay._build_inv(state)
        self.assertEqual([h.hex() for h, _ in items[:2]], [r, report])

    def test_answers_leave_room_for_reservations_and_do_not_make_replays_urgent(self):
        sim = Sim([1, 2], line(2))
        relay = sim.relays[1]
        state = relay._peer(2)
        r = relay.publish("reservation", signed(b"r" * 2500), flush=False)
        kinds = ("deposit-answer", "open-answer", "prior-answer")
        replies = [relay.publish(kind, signed(bytes([i]) * 24000), flush=False)
                   for i, kind in enumerate(kinds)]
        _, items, payload = relay._build_inv(state)
        frame = json.loads(payload)
        carried = {items[i][0].hex() for i, _, _ in frame["p"]}
        urgent = {items[i][0].hex() for i in frame["u"]}
        self.assertIn(r, carried)
        self.assertTrue(carried.intersection(replies))
        self.assertEqual(urgent, carried, "an omitted answer must not take the reserved get slot")
        relay.reannounce(kinds)
        _, _, replay = relay._build_inv(state)
        self.assertNotIn("u", json.loads(replay))
        self.assertNotIn("p", json.loads(replay))

    def test_exhausted_resends_do_not_starve_new_answers_between_two_pairs(self):
        # Bench 65: A and D need older pieces from B and C. Both sources reach the resend cap.
        def judge(kind, data):
            return None if data.startswith(b"old") else verify(kind, data)

        sim = Sim(range(1, 5), [(1, 2), (1, 3), (4, 2), (4, 3), (2, 3), (1, 4)],
                  verify_1=judge, verify_4=judge, max_per_peer=2, max_in_flight=16)
        a, b, c, d = sim.relays.values()
        for donor in (b, c):
            for i in range(24):
                donor.publish("prior-answer", signed(b"old" + bytes([i]) + b"x" * 12000), flush=False)
        for _ in range(2 * work_relay.RESEND_LIMIT + 1):
            for donor in (b, c):
                donor.reannounce({"prior-answer"})
            for _ in range(18):
                sim.tick(.1)
            for delay in work_relay.RETRY_DELAYS:
                sim.clock.t += delay
                sim.tick(.1)
                sim.tick(.1)
        for donor in (b, c):
            self.assertGreater(donor.stats["resend_refused"], 0)
        began = sim.clock.t
        answers = [a.publish("prior-answer", signed(b"196")), a.publish("deposit-answer", signed(b"254")),
                   d.publish("deposit-answer", signed(b"236")), d.publish("open-answer", signed(b"open"))]
        reservation = a.publish("reservation", signed(b"new"))
        for _ in range(155):
            sim.tick(1.0)
        self.assertEqual(sim.net.refused, 0)
        self.assertTrue(sim.have_all([2, 3], [reservation]))
        for h in answers:
            with self.subTest(answer=h):
                for node in (2, 3):
                    self.assertIn(h, sim.arrivals[node])
                    self.assertLess(sim.arrivals[node][h] - began, 5)
        self.assertFalse(any(s.wanted or s.outstanding for r in (a, d) for s in r._peers.values()))

    def test_not_yet_is_neither_rejected_nor_a_strike(self):
        ready = {"ok": False}
        sim = Sim([1, 2, 3], line(3),
                  verify_2=lambda kind, data: verify(kind, data) if ready["ok"] else None)
        ids = sim.publish(1, 3)
        for _ in range(100):
            sim.tick()
        second = sim.relays[2]
        self.assertEqual(len(second._pending), 3)
        self.assertEqual(second.stats["invalid"], 0)
        self.assertFalse(second._peers[1].strikes)
        self.assertTrue(all(second._seen.get(bytes.fromhex(h)) is None for h in ids))
        self.assertFalse(any(sim.relays[3].has(h) for h in ids))
        ready["ok"] = True
        sim.run_until(lambda: sim.have_all([2, 3], ids), limit=400, dt=0.05)
        self.assertEqual(sim.net.data_to[2, ids[0]], 1, "kept aside, not fetched again")
        # Never judgeable: dropped quietly after the bounded checks.
        sim = Sim([1, 2], line(2), verify_2=lambda kind, data: None)
        ids = sim.publish(1, 1)
        for _ in range(2000):
            sim.tick(0.05)
        second = sim.relays[2]
        self.assertFalse(second._pending)
        self.assertEqual(second.stats["dropped_pending"], 1)
        self.assertEqual(second.stats["not_yet"], len(work_relay.RETRY_DELAYS))
        self.assertEqual(second.stats["invalid"], 0)
        self.assertFalse(second._peers[1].strikes)
        self.assertEqual(sim.net.data_to[2, ids[0]], 1)

    def test_one_neighbour_cannot_push_the_others_out_of_the_waiting_room(self):
        """Hostile-peer audit I2: pieces nobody can judge yet are shared fairly, per neighbour."""
        relay = WorkRelay(Net(Clock()).core(1), verify, max_pending=64, max_pending_bytes=1 << 20)
        piece = lambda n: (hashlib.sha256(b"%d" % n).digest(), b"x" * 100)
        honest = [piece(n) for n in range(4)]
        for h, data in honest:
            relay._hold(h, "k", data, 2, 0, 0.0)
        for n in range(100, 1100):  # a neighbour floods pieces nobody can judge
            h, data = piece(n)
            relay._hold(h, "k", data, 3, 0, 0.0)
        self.assertTrue(all(h in relay._pending for h, _ in honest), "honest pieces kept")
        flooded = [entry for entry in relay._pending.values() if entry[2] == 3]
        self.assertEqual(len(flooded), 8, "one neighbour holds at most an eighth")
        self.assertEqual(relay._pending_bytes, sum(len(entry[1]) for entry in relay._pending.values()))
        # Our own pieces are never pushed out by a neighbour's.
        own = [piece(n) for n in range(2000, 2010)]
        for h, data in own:
            relay._hold(h, "k", data, None, 0, 0.0)
        for source in range(10, 30):
            for n in range(8):
                h, data = piece(source * 10000 + n)
                relay._hold(h, "k", data, source, 0, 0.0)
        self.assertLessEqual(len(relay._pending), 64)
        self.assertTrue(all(h in relay._pending for h, _ in own))
        self.assertEqual(relay._pending_bytes, sum(len(entry[1]) for entry in relay._pending.values()))

    def test_a_neighbour_that_announces_without_delivering_is_asked_last(self):
        """Hostile-peer audit I3: no strike, but its announces no longer delay the honest copy."""
        relay = WorkRelay(Net(Clock()).core(1), verify)
        liar, honest = relay._peer(2), relay._peer(3)
        h = hashlib.sha256(b"wanted").digest()
        for state in (liar, honest):
            state.known.add(h)
            relay._want(state, h, 100)
        for _ in range(work_relay.MISS_LIMIT):
            liar.misses.append(0.0)
        self.assertIsNone(relay._build_get(2, liar, 1.0), "the honest neighbour is asked first")
        kind, items, _ = relay._build_get(3, honest, 1.0)
        self.assertEqual([x for x, _ in items], [h])
        self.assertIn(h, liar.wanted, "still a fallback")
        self.assertFalse(liar.strikes, "never a strike")
        # Alone with the hash, it is still asked: nothing is lost.
        relay._in_flight.clear()
        honest.known.discard(h)
        kind, items, _ = relay._build_get(2, liar, 1.0)
        self.assertEqual([x for x, _ in items], [h])
        # Misses are forgotten after the window.
        self.assertFalse(relay._unreliable(liar, work_relay.STRIKE_WINDOW + 1.0))

    def test_a_deferred_hash_goes_back_to_the_unreliable_neighbour_when_no_one_else_can_serve(self):
        """Audit of 05193f7 (I3-1): the reliable neighbour answered without the piece; ask the other one."""
        relay = WorkRelay(Net(Clock()).core(1), verify)
        liar, honest = relay._peer(2), relay._peer(3)
        h = hashlib.sha256(b"evicted").digest()
        for state in (liar, honest):
            state.known.add(h)
            relay._want(state, h, 100)
        for _ in range(work_relay.MISS_LIMIT):
            liar.misses.append(0.0)
        kind, items, _ = relay._build_get(3, honest, 1.0)
        self.assertEqual([x for x, _ in items], [h])
        answered(relay, 3, items, now=2.0)  # answered, without the piece
        kind, items, _ = relay._build_get(2, liar, 2.0)
        self.assertEqual([x for x, _ in items], [h], "asked of the only neighbour left")
        # A reliable neighbour that is backed off does not hold the hash either.
        g = hashlib.sha256(b"quiet").digest()
        for state in (liar, honest):
            state.known.add(g)
            relay._want(state, g, 100)
        honest.quiet_until = 100.0
        kind, items, _ = relay._build_get(2, liar, 3.0)
        self.assertEqual([x for x, _ in items], [g])

    def test_deferred_hashes_do_not_hide_the_ones_only_this_neighbour_knows(self):
        relay = WorkRelay(Net(Clock()).core(1), verify)
        liar, honest = relay._peer(2), relay._peer(3)
        for n in range(5 * work_relay.GET_MAX):
            h = hashlib.sha256(b"both%d" % n).digest()
            for state in (liar, honest):
                state.known.add(h)
                relay._want(state, h, 10)
        only = hashlib.sha256(b"only").digest()
        liar.known.add(only)
        relay._want(liar, only, 10)
        for _ in range(work_relay.MISS_LIMIT):
            liar.misses.append(0.0)
        kind, items, _ = relay._build_get(2, liar, 1.0)
        self.assertEqual([x for x, _ in items], [only])

    def test_one_expired_request_is_one_miss(self):
        relay = WorkRelay(Net(Clock()).core(1), verify)
        state = relay._peer(2)
        items = [(hashlib.sha256(b"x%d" % n).digest(), 10) for n in range(300)]
        state.outstanding["x"] = ("get", items, 0.5)
        relay.control_turn(now=1.0)
        self.assertEqual(len(state.misses), 1)
        answered(relay, 2, items, now=2.0, malformed=True)
        self.assertEqual(len(state.misses), 2, "a malformed answer is one miss too")

    def test_an_empty_answer_counts_a_miss_but_a_deferral_does_not(self):
        relay = WorkRelay(Net(Clock()).core(1), verify)
        state = relay._peer(2)
        a, b, c = (hashlib.sha256(x).digest() for x in (b"a", b"b", b"c"))
        answered(relay, 2, {a: 10, b: 10, c: 10}, again=[b], later=[c])
        self.assertEqual(len(state.misses), 1)
        self.assertFalse(state.strikes)

    def test_a_piece_held_twice_counts_its_bytes_once(self):
        relay = WorkRelay(Net(Clock()).core(1), verify)
        h = hashlib.sha256(b"twice").digest()
        relay._hold(h, "k", b"z" * 500, 2, 0, 0.0)
        relay._hold(h, "k", b"z" * 500, 3, 1, 0.0)
        self.assertEqual(len(relay._pending), 1)
        self.assertEqual(relay._pending_bytes, 500)

    def test_a_large_piece_flood_is_bounded_by_bytes_per_neighbour(self):
        relay = WorkRelay(Net(Clock()).core(1), verify, max_pending=1024, max_pending_bytes=8 << 20)
        for n in range(400):
            relay._hold(hashlib.sha256(b"big%d" % n).digest(), "k", b"y" * 47000, 7, 0, 0.0)
        held = sum(len(entry[1]) for entry in relay._pending.values() if entry[2] == 7)
        self.assertLessEqual(held, (8 << 20) // 8)

    def test_stale_is_refused_without_a_strike(self):
        # An expired ticket hour: refused like an invalid piece, never asked again,
        # never relayed further, but the neighbour who sent it in good faith is not punished.
        sim = Sim([1, 2, 3], line(3), verify_2=lambda kind, data: work_relay.STALE)
        ids = sim.publish(1, 3)
        for _ in range(200):
            sim.tick()
        second = sim.relays[2]
        self.assertEqual(second.stats["stale"], 3)
        self.assertEqual(second.stats["invalid"], 0)
        self.assertFalse(second._peers[1].strikes)
        self.assertFalse(second._pending)
        for h in ids:
            self.assertFalse(second.has(h))
            self.assertFalse(sim.relays[3].has(h))
            self.assertEqual(sim.net.data_to[2, h], 1, "a stale piece was requested again")
        # A local stale piece is refused too, without counting as invalid.
        self.assertIsNone(second.publish("audit", b"late" + b"\0" * 40))
        self.assertEqual(second.stats["invalid"], 0)
        self.assertEqual(second.stats["stale"], 4)

    def test_verify_exception_never_leaks_in_flight(self):
        calls = []

        def flaky(kind, data):
            calls.append(1)
            if len(calls) == 1:
                raise RuntimeError("chain not ready")
            return verify(kind, data)
        sim = Sim([1, 2], line(2), verify_2=flaky)
        ids = sim.publish(1, 1)
        sim.run_until(lambda: sim.relays[2].stats["verify_error"] == 1, limit=200)
        self.assertFalse(sim.relays[2]._in_flight)
        self.assertEqual(sim.relays[2].stats["invalid"], 0)
        sim.run_until(lambda: sim.have_all([2], ids), limit=400, dt=0.05)
        # Even an exception verify does not swallow releases the requested hashes (finally).
        clock = Clock()
        relay = WorkRelay(CoreModel(None, 9, clock), lambda kind, data: (_ for _ in ()).throw(SystemExit()),
                          clock=clock)
        relay._peers[2] = work_relay._Peer(16)
        piece = signed(b"exit")
        h = piece_id("audit", piece)
        relay._in_flight[h] = 2
        relay._peers[2].outstanding["3" * 32] = ("get", [(h, len(piece))], 1e9)
        import base64
        relay.handle_reply(2, "3" * 32, work_relay._frame(
            "data", p=[["audit", base64.b64encode(piece).decode()]], r="", w=""))
        self.assertEqual(relay._in_flight, {h: 2}, "asked of nobody else while it waits to be judged")
        with self.assertRaises(SystemExit):
            relay._take_bodies(0.0)
        self.assertFalse(relay._in_flight)

    def test_strikes_age_out(self):
        sim = Sim([1, 2], line(2), verify_1=lambda kind, data: True)
        for i in range(work_relay.INVALID_LIMIT):
            sim.relays[1].publish("audit", b"forged%d" % i + b"\0" * 40)
        for _ in range(100):
            sim.tick()
        self.assertEqual(sim.relays[2].stats["invalid"], work_relay.INVALID_LIMIT)
        muted = sim.publish(1, 1, prefix=b"g1")
        for _ in range(100):
            sim.tick()
        self.assertFalse(sim.relays[2].has(muted[0]), "8 strikes in the hour: not listened to")
        sim.clock.t += work_relay.STRIKE_WINDOW + 1
        heard = sim.publish(1, 1, prefix=b"g2")
        sim.run_until(lambda: sim.have_all([2], heard), limit=200)

