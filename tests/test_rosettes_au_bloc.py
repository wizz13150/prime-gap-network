"""The rosettes of an audited report leave at the block that carries its audit, not a minute later.

Bench zero-doublon21 (ALEX, 20 Dec 2026): ranges 67 and 27 audited in block 9 (04:22:28); blocks 10 and 11 came
4 s and 21 s later; their owners, two Light Miners in long tickets, posted /v1/rosette-claims in the minute of
04:23, 32 to 90 s after block 9, because the audit lookup learns that an audit is in a block only at its next pass
and an empty pass backs off up to a minute. Two Golds had passed without them (gate: rosettes_manquantes).
Astra's design (reponse-astra-rosettes.md, 20 Dec 2026): a new head seen by the status calls the miner makes anyway
wakes the lookup, without asking for an audit to take; an empty search offers every due record beside the lookup.
"""
import os
from pathlib import Path
import sys
import tempfile
import unittest
from unittest import mock

SOURCE = Path(os.environ.get("PGN_GOLD_SOURCE") or Path(__file__).resolve().parents[1] / "src/engine/gold")
sys.path[:0] = [str(SOURCE), str(SOURCE.parents[1] / "protocol"), str(SOURCE.parent / "runtime_host")]

from compact_audit_worker import CompactAuditHandoff  # noqa: E402
import light_ticket_cycle as cycle  # noqa: E402
import light_work_client as client  # noqa: E402

GENESIS = client.PRIVATE_FRESH_GOLD_GENESIS
ACTOR = "5120" + "1" * 64


def bare_client(statuses):
    """The real status path of LightWorkClient; only the gateway exchange is a fake."""
    light = object.__new__(client.LightWorkClient)
    light._owned_work = None
    light._audit_worker_leases, light._audit_paired_batches = {}, {}
    light._local_audit_progress, light._gold_followup_heads = {}, {}
    light.head_watchers, light._seen_head = [], None
    replies = iter(statuses)
    light._exchange_with_gateway = lambda method, route, schema, payload=None: (next(replies), "gateway")
    return light


class HeadWatch(unittest.TestCase):
    def test_each_new_head_the_status_calls_see_is_told_once(self):
        light = bare_client([dict(ready=True, head_hash="a" * 64), dict(ready=True, head_hash="a" * 64),
                             dict(ready=False, head_hash="b" * 64), dict(ready=True, head_hash="b" * 64)])
        seen = []
        light.head_watchers.append(seen.append)
        for _ in range(4):
            light.status()
        self.assertEqual(seen, ["a" * 64, "b" * 64], "once per head, never while the gateway is not ready")

    def test_a_failing_watcher_never_fails_a_status_call(self):
        light = bare_client([dict(ready=True, head_hash="c" * 64)])
        light.head_watchers.append(lambda head: 1 / 0)
        self.assertEqual(light.status()["head_hash"], "c" * 64)


class Lookup(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.work = mock.Mock(genesis=GENESIS)
        self.work.head_watchers = []
        self.miner = cycle.LightTicketCycle(self.work, actor="actor", actor_script=ACTOR, sign=None,
                                            state=Path(folder.name))
        self.miner._ready_head = lambda: "a" * 64
        self.handoff = CompactAuditHandoff(self.miner, None, None, lambda message: None, rosette_builder=object())

    def test_a_new_head_wakes_the_lookup_without_asking_for_an_audit(self):
        self.assertIn(self.handoff._head_moved, self.work.head_watchers)
        self.work.head_watchers[0]("b" * 64)
        self.assertTrue(self.handoff._lookup_wake.is_set(), "the lookup looks now")
        self.assertIsNone(self.handoff._lookup_asked_at, "no audit asked for: no take ahead of the ticket loop")
        self.assertEqual(self.handoff._lookup_waiting, [])

    def test_after_a_new_head_the_back_off_starts_again_from_one_second(self):
        # Bench zero-doublon57 (WIZZ, 21 Dec 2026): during a ticket the empty lookups backed off to 60 s; the block that
        # opened the miner's own report came meanwhile and its audits began 81 s late.
        sleeps, stop = [], []

        def round_(head):
            self.handoff._round_reached = True
            return []
        self.handoff.open_audit_round = round_
        self.handoff.try_one = lambda cancelled, head: None

        def sleep(seconds, cancelled):
            sleeps.append(seconds)
            if len(sleeps) == 6:
                self.work.head_watchers[0]("b" * 64)  # a block pushed by the node during the sixth wait
            if len(sleeps) == 8:
                stop.append(True)
        self.handoff._sleep_until_requested = sleep
        self.handoff.prepare_audits(lambda: bool(stop), 1)
        self.assertGreater(sleeps[5], 25, "the back-off had grown: about 32 s")
        self.assertLess(sleeps[6], 1.2, "the pass after the block waits 1 s, never the grown back-off")
        self.assertLess(sleeps[7], 2.4)

    def test_an_empty_search_offers_every_due_record_beside_the_lookup(self):
        calls, stop = [], []

        def round_(head):
            self.handoff._round_reached = True  # the node answered: nothing to audit
            return []
        self.handoff.open_audit_round = round_
        self.handoff.try_one = lambda cancelled, head: None
        self.handoff._rosettes_due.update({"r1": None, "r2": None, "r3": None})  # three reports audited in one block
        self.handoff._offer_due_rosettes = lambda cancelled: calls.append("offer")
        self.handoff._sleep_until_requested = lambda seconds, cancelled: stop.append(True)
        self.handoff.prepare_audits(lambda: bool(stop), 1)
        self.offers_finished()
        self.assertEqual(calls, ["offer"] * 3, "one attempt for each due record before the pass sleeps")

    def offers_finished(self):
        import threading
        for thread in [t for t in threading.enumerate() if t.name == "rosette-offers"]:
            thread.join(10)
            self.assertFalse(thread.is_alive())

    def test_the_ticket_loop_hears_nothing_found_before_the_rosettes_are_offered(self):
        # Bench zero-doublon56 (WIZZ, 21 Dec 2026): an empty pass offered every due rosette before answering the
        # ticket loop's lookup; the card waited 19 to 23 s (AUDIT_LOOKUP_WAIT_SECONDS is 20).
        import threading
        offering, go, stop = threading.Event(), threading.Event(), []

        def round_(head):
            self.handoff._round_reached = True
            return []
        self.handoff.open_audit_round = round_
        self.handoff.try_one = lambda cancelled, head: None
        self.handoff._rosettes_due.update({"r1": None, "r2": None})

        def offer(cancelled):
            offering.set()
            go.wait(10)
        self.handoff._offer_due_rosettes = offer
        self.handoff._sleep_until_requested = lambda seconds, cancelled: stop.append(True)
        request = self.handoff.request_lookup()
        lookup = threading.Thread(target=self.handoff.prepare_audits, args=(lambda: bool(stop), 1), daemon=True)
        lookup.start()  # its own thread, as in the miner: the ticket loop only waits for request.finished
        try:
            self.assertTrue(offering.wait(10), "the rosettes are still offered")
            self.assertTrue(request.finished.wait(1), "the ticket loop has its answer while the offers go on")
        finally:
            go.set()
            lookup.join(30)
            self.offers_finished()


if __name__ == "__main__":
    unittest.main()
