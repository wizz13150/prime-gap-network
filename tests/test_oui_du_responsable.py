"""One door decides each audit, and nobody computes one without its yes (bench zero-doublon58, 21 Dec 2026).

A signed its take at 05:25:55; it reached two doors 5 s and 7 s later. They waited 3 s, took the silence for a yes, and
one audit was computed by two miners. Here four real node services exchange their real pieces with chosen delays, losses
and stops, under a virtual clock: every miner is a thread, one runs at a time, a sleep hands the clock to the next."""
from pathlib import Path
from types import SimpleNamespace
from unittest.mock import patch
import hashlib
import heapq
import itertools
import random
import sys
import threading
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parent))
import test_audit_jamais_double as once

from light_wallet_worker import Wallet  # noqa: E402

m, ar = once.m, once.ar


def wallet_signature(owner, message):
    """The wallet's own rules on what it signs (sign_work); only its helper process is stood in for."""
    wallet = Wallet.__new__(Wallet)
    wallet.vault = None
    wallet.local = lambda operation, vault, data: hashlib.sha256(data).hexdigest()
    return wallet.sign_work(owner, message)

KINDS = [k for k in (ar.TakenKind, ar.SearchTakenKind, getattr(ar, "GrantKind", None),
                     getattr(ar, "ComputingKind", None)) if k]
COMPUTE = 20


class Clock:
    """Virtual seconds. Threads run one at a time, in the order of their wake-up."""

    def __init__(self):
        self.now, self.queue, self.order, self.idle = 1000.0, [], itertools.count(), threading.Semaphore(0)
        self.errors = []

    def at(self, when, job):
        heapq.heappush(self.queue, (when, next(self.order), job))

    def sleep(self, seconds):
        gate = threading.Semaphore(0)
        self.at(self.now + max(seconds, 0), gate.release)
        self.idle.release()
        gate.acquire()

    def spawn(self, when, job):
        def body():
            try:
                job()
            except Exception as error:
                self.errors.append(error)
            finally:
                self.idle.release()
        self.at(when, threading.Thread(target=body, daemon=True).start)

    def run(self):
        while self.queue:
            when, _, job = heapq.heappop(self.queue)
            self.now = max(self.now, when)
            waits = getattr(job, "__name__", "") in ("release", "start")
            job()
            if waits:
                self.idle.acquire()


class TheOwnerSaysYes(once.OneSearchPerAudit):

    def setUp(self):
        super().setUp()
        self.vc = Clock()
        self.enterContext(patch.object(ar, "time", SimpleNamespace(
            time=lambda: 1.8e9 + self.vc.now, monotonic=lambda: self.vc.now, sleep=self.vc.sleep)))
        self.enterContext(patch.object(ar, "HEAD_WAIT_SECONDS", 0.5))
        self.nodes = [self.left, self.right, self.node(3), self.node(4)]
        self.every = [("0014" + f"{i + 1:040x}", str(i)) for i in range(4)]
        for i, node in enumerate(self.nodes):
            node.service.step()
            node.doors = list(self.every)
            node.service.gateway.node_loads = SimpleNamespace(
                doors=lambda node=node: list(node.doors), me=lambda i=i: self.every[i], heard=lambda door: 0,
                sign=wallet_signature,
                verify_signature=lambda owner, sig, msg: wallet_signature(owner, msg) == sig)
        self.kinds = [[kind(node.service.autonomous) for kind in KINDS] for node in self.nodes]
        self.reports = [(job.draw.report.request, job.draw.report.identity[::-1].hex(), job.draw.beacon)
                        for job, *_ in self.left.service.autonomous.prior.values()]
        self.assertEqual(len(self.reports), 3)

    # ------------------------------------------------------------------ one trial
    def begin(self, delay, down=(), lasts=200):
        """Fresh places, doors known for long; delay(src, dst, kind) -> seconds, None when lost (sent again)."""
        self.vc.now += 10_000
        self.delay, self.down, self.running, self.starts, self.sent = delay, set(down), {}, [], set()
        self.twice, self.waits = [], []
        for node in self.nodes:
            rounds = node.service.autonomous
            for name in ("held", "takes", "searches", "grants", "offered", "drawn_takes", "offerable"):
                rounds.__dict__.setdefault(name, {}).clear()
            rounds.given = set()
            rounds.silent.clear()
            with rounds.lock:
                rounds._owner_view()
        self.vc.now += 1000
        self.ends = self.vc.now + lasts
        self.vc.at(self.vc.now, self.sweep)

    def sweep(self):
        """The relay: what a node holds leaves at once, and is offered again until each neighbour has it."""
        for i, kinds in enumerate(self.kinds):
            if i in self.down:
                continue
            for k, kind in enumerate(kinds):
                for piece in kind.pieces():
                    for j in range(len(self.nodes)):
                        if j != i and (i, j, piece) not in self.sent:
                            late = self.delay(i, j, kind.name)
                            if late is not None:
                                self.sent.add((i, j, piece))
                                self.vc.at(self.vc.now + late, lambda j=j, k=k, piece=piece: self.arrive(j, k, piece))
        if self.vc.now < self.ends:
            self.vc.at(self.vc.now + 0.2, self.sweep)

    def arrive(self, j, k, piece):
        if j in self.down:
            return
        verdict = self.kinds[j][k].verify(piece)
        self.assertIsNot(verdict, False, "an honest piece is never refused")
        if verdict is True:
            self.kinds[j][k].deliver(piece)
        elif verdict is None and self.vc.now < self.ends:
            self.vc.at(self.vc.now + 1, lambda: self.arrive(j, k, piece))

    def miner(self, name, i, place, when, comes_back=0):
        """A miner at door i takes that place, computes it only once told yes, and asks again while it computes."""
        name = "0014" + hashlib.sha256(name.encode()).hexdigest()[:40]

        def life():
            rounds, (request, report, beacon), slot = self.nodes[i].service.autonomous, self.reports[place // 2], place % 2
            since, asked = int(ar.time.time()), self.vc.now
            taken = [[request, report, beacon, slot]]
            subject = ar.prior_key(request)
            if i in self.down:
                return
            with rounds.lock:
                if not rounds._free(subject, rounds.prior[request][0], slot, name):
                    return
                rounds.offered.setdefault(subject, set()).add((slot, name))

            def ask():
                nonlocal since
                for _ in range(2):  # a search its door forgot is asked for again, with a new second (_take)
                    said = rounds.note_taken(name, m.PARENT, self.sign(name, {"taken": taken, "since": since}),
                                             request, taken, since)
                    if not said.get("forgotten"):
                        break
                    since = int(ar.time.time())
                return said["accepted"]
            said = ask()
            self.waits.append(self.vc.now - asked)
            for _ in range(comes_back):  # refused: another work, then the same search again, as _take does
                if said is True:
                    break
                self.vc.sleep(20)
                said = ask()
            if said is not True or i in self.down:
                return
            if self.running.get(place):
                self.twice.append((place, name, set(self.running[place])))
            self.running.setdefault(place, set()).add(name)
            self.starts.append((place, name))
            for _ in range(COMPUTE // 3):
                self.vc.sleep(3)
                if i not in self.down and not ask():
                    break
            self.running[place].discard(name)
        self.vc.spawn(self.vc.now + when, life)

    def sign(self, actor, msg):
        return "sig:" + hashlib.sha256((actor + str(msg)).encode()).hexdigest()

    def finish(self):
        with patch.object(ar.AuditDraw if hasattr(ar, "AuditDraw") else type(
                next(iter(self.left.service.autonomous.prior.values()))[0].draw), "allowed", lambda *_: True), \
                patch.object(type(self.left.service), "_verify", lambda *_: True):
            self.vc.run()
        if self.vc.errors:
            raise self.vc.errors[0]

    def test_a_take_that_arrives_late_never_starts_a_second_computation(self):
        """A and E17 at two doors, two seconds apart, their takes 5, 7 and 30 s late."""
        for late in (5, 7, 30):
            for place in range(6):
                with self.subTest(late=late, place=place):
                    self.begin(lambda i, j, kind: late)
                    self.miner("A", 0, place, 0)
                    self.miner("E17", 3, place, 1.3)
                    self.finish()
                    self.assertEqual(self.twice, [])
                    self.assertLessEqual(max(self.waits), 11, "no miner waits more than the limit")

    def test_the_first_miner_heard_computes_at_once(self):
        for place in range(6):
            self.begin(lambda i, j, kind: 0.05)
            self.miner("A", 0, place, 0)
            self.miner("E17", 3, place, 0)
            self.finish()
            self.assertEqual(len(self.starts), 1, "one computes, one goes to other work")
            self.assertLess(max(self.waits), 1.5)

    def test_an_audit_refused_for_now_is_computed_later(self):
        """Two of three messages lost: no audit stays blocked behind a yes that came late."""
        draw = random.Random(5)
        self.begin(lambda i, j, kind: None if draw.random() < 0.66 else 6 * draw.random(), lasts=400)
        for place in range(6):
            self.miner(f"R{place}", place % 4, place, place, comes_back=12)
        self.finish()
        self.assertEqual((self.twice, sorted(place for place, _ in self.starts)), ([], list(range(6))))

    def test_the_audits_of_a_door_that_died_are_computed(self):
        """Each door dies in turn just before the takes; the others drop it 300 s later, as node_load does."""
        for dead in range(4):
            with self.subTest(dead=dead):
                self.begin(lambda i, j, kind: 0.3, down=(dead,), lasts=700)
                gone = [d for d in self.every if d != self.every[dead]]
                self.vc.at(self.vc.now + 300, lambda gone=gone: [setattr(n, "doors", gone) for n in self.nodes])
                alive = [i for i in range(4) if i != dead]
                for place in range(6):
                    self.miner(f"V{place}", alive[place % 3], place, place, comes_back=25)
                self.finish()
                for node in self.nodes:
                    node.doors = list(self.every)
                self.assertEqual((self.twice, sorted(place for place, _ in self.starts)), ([], list(range(6))))

    def test_a_miner_that_left_without_a_yes_blocks_nobody(self):
        """Ticket 146 (bench zero-doublon61, 21 Dec 2026): two miners asked while its owner was stopped, left for a
        ticket, and the owner said yes to one of them as it came back: 463 s before that audit was computed."""
        for node in self.nodes:  # the stopped door announces itself again as it comes back
            node.service.gateway.node_loads.heard = lambda door: len(self.down)
        left = {"0014" + hashlib.sha256(f"gone{p}".encode()).hexdigest()[:40] for p in range(6)}
        late = 0
        for owner in range(4):
            with self.subTest(owner=owner):
                self.begin(lambda i, j, kind: 0.05, down=(owner,), lasts=200)
                doors = [i for i in range(4) if i != owner]
                back = self.vc.now + 60
                self.vc.at(back, lambda: self.down.clear())
                for place in range(6):
                    self.miner(f"gone{place}", doors[place % 3], place, 0)
                    self.miner(f"next{place}", doors[(place + 1) % 3], place, 70)
                self.finish()
                late += sum(name not in left for _, name in self.starts)
                begun = sorted(place for place, _ in self.starts)
                self.assertEqual((self.twice, begun), ([], list(range(6))), "every audit is computed, once")
        self.assertEqual(late, 6, "each place of a stopped door goes to the miner that asks later")

    def test_a_yes_that_came_too_late_frees_its_audit(self):
        """Ticket of E05 (bench zero-doublon63, 21 Dec 2026): E02 asked at 12:35:34, left 10 s later without a yes, and
        the yes said meanwhile kept the audit for it until 13:35:34. A yes nobody uses lasts one lease."""
        late, e06 = 0, "0014" + hashlib.sha256(b"E06").hexdigest()[:40]
        for place in range(6):
            with self.subTest(place=place):
                self.begin(lambda i, j, kind: 9.7 if kind == ar.SEARCH_TAKEN and self.vc.now < slow else 0.6, lasts=400)
                slow = self.vc.now + 60
                self.miner("E02", 0, place, 0)
                self.miner("E06", 1, place, 10 + ar.TAKE_HOLD_SECONDS + 15)
                self.finish()
                self.assertEqual((self.twice, self.starts[-1:]), ([], [(place, e06)]))
                late += len(self.starts) == 1
        self.assertGreater(late, 0, "at least one yes came too late")

    def test_a_long_audit_keeps_its_place_while_its_miner_computes(self):
        with patch.object(sys.modules[__name__], "COMPUTE", 5 * ar.TAKE_HOLD_SECONDS):
            for place in range(6):
                with self.subTest(place=place):
                    self.begin(lambda i, j, kind: 0.3, lasts=6 * ar.TAKE_HOLD_SECONDS)
                    self.miner("slow", 0, place, 0)
                    for n in range(1, 5):
                        self.miner(f"other{n}", n % 4, place, n * ar.TAKE_HOLD_SECONDS + 5)
                    self.finish()
                    self.assertEqual((self.twice, len(self.starts)), ([], 1))

    def test_a_card_waits_once_at_most_for_a_door_that_stopped(self):
        """Node A stopped at 09:17 (bench zero-doublon60): the others offered its audits one after the other, and a
        card waited 10 s for each, up to 58 s. Its first silence is the last one waited for."""
        self.begin(lambda i, j, kind: 0.05, down=(0,))
        rounds, now = self.right.service.autonomous, lambda: self.vc.now
        dead = [((request, report), slot) for request, report, _ in self.reports for slot in (0, 1)
                if rounds._owner_of(self.every, (request, report, slot)) == self.every[0]]
        self.assertTrue(dead, "the stopped door owns places")
        waits = []

        def ask():
            for key, slot in dead * 3:
                began = now()
                rounds._await_grants([(key, slot, None)])
                waits.append(now() - began)
        self.vc.spawn(self.vc.now, ask)
        self.finish()
        self.assertAlmostEqual(waits[0], ar.GRANT_STEPS * ar.GRANT_STEP_SECONDS, places=3)
        self.assertEqual(sum(waits[1:]), 0)
        with rounds.lock:
            jobs = {(job.draw.report.request, job.draw.report.identity[::-1].hex()): job
                    for job, *_ in rounds.prior.values()}
            view, later = rounds._owner_view(), self.vc.now + 60
            offered = lambda: [rounds._offered_here(view, jobs[key], slot, later) for key, slot in dead]  # noqa: E731
            offered()
            later += 60
            self.assertFalse(any(offered()), "nobody can say yes: never offered")
            self.right.service.gateway.node_loads.heard = lambda door: 1
            offered()
            later += 60
            self.assertTrue(all(offered()), "a new announcement: offered again")

    def crowd(self, seed, trials):
        """Many miners on six places: slow, lost and cut messages, doors that stop, doors that join."""
        draw, total, started = random.Random(seed), 0, 0
        for trial in range(trials):
            slow = [draw.choice((0.05, 0.3, 2, 8)) for _ in range(4)]

            def delay(i, j, kind):
                if draw.random() < 0.15:
                    return None
                return draw.random() * (slow[i] + slow[j]) + (30 if draw.random() < 0.03 else 0)
            self.begin(delay)
            for n in range(24):
                self.miner(f"M{n}", draw.randrange(4), draw.randrange(6), draw.random() * 25)
                total += 1
            if trial % 3 == 1:  # a node dies: its messages stop, the others learn it later, all at one second
                dead = draw.randrange(4)
                self.vc.at(self.vc.now + draw.random() * 20, lambda dead=dead: self.down.add(dead))
                gone = [d for d in self.every if d != self.every[dead]]
                self.vc.at(self.vc.now + 25, lambda gone=gone: [setattr(n, "doors", gone) for n in self.nodes])
            if trial % 3 == 2:  # a node that starts: each one hears its announcement at its own second
                new = draw.randrange(4)
                for i, node in enumerate(self.nodes):
                    node.doors = [d for d in self.every if d != self.every[new]]
                    with node.service.autonomous.lock:
                        node.service.autonomous._owner_view()
                    self.vc.at(self.vc.now + 5 + (0 if i == new else draw.random() * 10),
                               lambda node=node: setattr(node, "doors", list(self.every)))
            self.finish()
            self.assertEqual(self.twice, [], f"trial {seed}/{trial}")
            started += len(self.starts)
            for node in self.nodes:
                node.doors = list(self.every)
        self.assertGreater(started, trials, "the audits are still computed")
        return total, started


for _seed in range(8):
    def _crowd(self, seed=_seed):
        total, started = self.crowd(seed, int(__import__("os").environ.get("PGN_ESSAIS", "12")))
        print(f"foule {seed}: {total} prises, {started} calculs, 0 double", file=sys.stderr)
    setattr(TheOwnerSaysYes, f"test_crowd_{_seed}", _crowd)


def load_tests(loader, tests, pattern):
    return loader.loadTestsFromNames(
        [f"{TheOwnerSaysYes.__name__}.{name}" for name in vars(TheOwnerSaysYes) if name.startswith("test_")],
        sys.modules[__name__])


if __name__ == "__main__":
    unittest.main()
