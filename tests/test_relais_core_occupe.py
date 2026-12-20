"""Bench zero-doublon36 (20 Dec 2026): the relay thread waited on Core (getblockhash up to 2.4 s while Core connected a
block) for every piece, so a reservation reached a neighbour 3 s late. A block's height is asked once; the branch is
read from an immutable view of one tip's ancestors (CChain::Contains), built by refresh, answering only for its own
tip (Astra, 20 Dec 2026 07:20: a reorganisation read at the new tip never reuses the old tip's yes)."""
from pathlib import Path
from threading import RLock, Thread
from types import SimpleNamespace
import sys
import threading
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parent))
import test_audit_jamais_double  # noqa: F401  (sets the engine's import path)
import autonomous_rounds as ar


class Core:
    """Headers by hash; the active chain by height. A reorganisation replaces the active chain only."""

    def __init__(self):
        self.calls, self.headers, self.active = [], {}, {}

    def chain(self, name, upto, fork=None, base=None):
        prev = base
        for h in range(fork or 0, upto + 1):
            block = f"{name}{h}"
            self.headers[block] = dict(hash=block, height=h, previousblockhash=prev)
            self.active[h] = block
            prev = block
        return prev

    def call(self, method, params):
        self.calls.append(method)
        if method == "getblockhash":
            return self.active[params[0]]
        if method == "getblockheader":
            return dict(self.headers[params[0]])
        raise AssertionError(method)


def rounds(core):
    r = ar.AutonomousRounds.__new__(ar.AutonomousRounds)
    r.lock, r.head, r._heights, r._views, r._target = RLock(), None, {}, {}, threading.local()

    def header_height(block):
        try:
            return core.call("getblockheader", [block])["height"]
        except KeyError:
            return None
    r.service = SimpleNamespace(rpc=core, _header_height=header_height)
    return r


class CoreBusyNeverHoldsTheRelay(unittest.TestCase):
    def test_the_relay_reads_the_branch_of_its_head_without_core(self):
        core = Core()
        tip = core.chain("a", 100)
        r = rounds(core)
        r._follow(tip, 100)
        r.head = tip
        core.calls.clear()
        for _ in range(50):
            self.assertIs(r._on_branch("a99", 99), True)
            self.assertIs(r._on_branch("x99", 99), False)
            self.assertIs(r._on_branch("a101", 101), False)
        self.assertEqual(core.calls, [])

    def test_a_height_is_asked_once_and_a_silence_never_kept(self):
        core = Core()
        core.chain("a", 3)
        r = rounds(core)
        for _ in range(20):
            self.assertEqual(r._height_of("a2"), 2)
        self.assertIsNone(r._height_of("unknown"))
        self.assertIsNone(r._height_of("unknown"))
        self.assertEqual(core.calls.count("getblockheader"), 3)

    def test_a_refresh_after_a_reorganisation_never_reuses_the_old_tips_yes(self):
        # Astra's case: A100 seen on the branch, Core reorganises to B100-B101, refresh reads B101 while self.head is
        # still A100: every branch question of that pass is about B101.
        core = Core()
        a = core.chain("a", 100)
        r = rounds(core)
        r._follow(a, 100)
        r.head = a
        self.assertIs(r._on_branch("a100", 100), True)
        b = core.chain("b", 101, fork=100, base="a99")
        seen = {}

        def refresh_pass():
            r._follow(b, 101)
            r._target.tip = b
            try:
                seen["a100"], seen["b100"] = r._on_branch("a100", 100), r._on_branch("b100", 100)
            finally:
                r._target.tip = None
        t = Thread(target=refresh_pass)
        t.start()
        t.join()
        self.assertEqual(seen, {"a100": False, "b100": True})
        # The relay thread still answers for this node's head until refresh installs the new one...
        self.assertIs(r._on_branch("a100", 100), True)
        r.head = b
        # ...and then for the new head only.
        self.assertIs(r._on_branch("a100", 100), False)
        self.assertIs(r._on_branch("a99", 99), True)

    def test_the_new_view_is_built_from_the_old_one_down_to_the_fork(self):
        core = Core()
        a = core.chain("a", 300)
        r = rounds(core)
        r._follow(a, 300)
        core.calls.clear()
        b = core.chain("b", 301, fork=299, base="a298")
        r._follow(b, 301)
        self.assertEqual(core.calls.count("getblockheader"), 3)  # b301, b300, b299; a298 is in the old view
        r.head = b
        self.assertIs(r._on_branch("a298", 298), True)
        self.assertIs(r._on_branch("a299", 299), False)
        self.assertEqual(len(r._views), 2)

    def test_no_view_falls_back_to_core_as_before(self):
        core = Core()
        core.chain("a", 5)
        r = rounds(core)
        r.head = "a5"
        self.assertIs(r._on_branch("a4", 4), True)
        self.assertEqual(core.calls, ["getblockhash"])


class RefreshKeepsOnlyTheTargetBranch(unittest.TestCase):
    """Astra 07:45: a take delivered while refresh rebuilt for B101 brought back the draw on A100, reorganised away."""

    def setUp(self):
        self.core = Core()
        self.a = self.core.chain("a", 100)
        self.r = rounds(self.core)
        self.r._follow(self.a, 100)
        self.r.head = self.a
        self.b = self.core.chain("b", 101, fork=100, base="a99")
        self.r._follow(self.b, 101)
        placed = SimpleNamespace(deposit=SimpleNamespace(report=SimpleNamespace(request="req")), height=101)
        self.pending, self.subject = {"s": placed}, "s"
        self.rebuilt = SimpleNamespace(placed=placed, draw=SimpleNamespace(beacon="b101"))
        self.r.prior, self.r.answers, self.r.offered, self.r.refused, self.r.touched = {}, {}, {}, set(), {"req"}

    def merge(self, old_beacon, anchor):
        r = self.r
        r.jobs = {self.subject: (SimpleNamespace(placed=self.pending["s"], draw=SimpleNamespace(beacon=old_beacon)),)}
        r.anchors = {self.subject: anchor}
        jobs, anchors, moved = {self.subject: (self.rebuilt,)}, {self.subject: 101}, {}
        r._target.tip = self.b
        try:
            again = r._merge_touched(None, self.pending, jobs, moved, anchors)
        finally:
            r._target.tip = None
        return jobs[self.subject][0].draw.beacon, again

    def test_a_take_on_the_reorganised_away_block_never_comes_back(self):
        self.assertEqual(self.merge("a100", 100), ("b101", False))

    def test_a_take_on_the_target_branch_is_kept(self):
        self.assertEqual(self.merge("a99", 99), ("a99", False))


class TakesWokenOnceTheirReportShows(unittest.TestCase):
    """Astra 07:45: a take waits for its report in prior/jobs, not for its write: woken once the report shows."""

    def test_a_report_that_shows_here_wakes_its_takes_once(self):
        r = rounds(Core())
        woken = []
        r.wake = woken.append
        identity = bytes(range(32))
        job = SimpleNamespace(draw=SimpleNamespace(report=SimpleNamespace(identity=identity)))
        r.jobs, r.prior = {}, {}
        r._wake_visible()
        r.jobs = {"s": (job,)}
        r._wake_visible()
        r._wake_visible()
        self.assertEqual(woken, [{("report", identity[::-1].hex())}])


if __name__ == "__main__":
    unittest.main()
