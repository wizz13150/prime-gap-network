"""Rosettes handed over with the report, kept by the node until a block carries the audit (bench zero-doublon41-w25).

20 Dec 2026, WIZZ, 25 light miners: the reports of plages 71 (E05) and 34 (E08) settled at blocks 9 and 11. Their
owners were computing their next ticket and never looked again: no claim was built, none reached a node, and two
Golds left without them (rosettes_manquantes). The owner learnt its report was audited only from its own look.

Known solution: Bitcoin's orphan pool (TxOrphanage). A transaction that arrives before its parent is kept, bounded,
and judged again when the parent arrives. Here the owner hands its rosettes over at its first look after the report;
the node keeps the claims of a report it holds until a block carries the audit, then queues and relays them.
"""
from contextlib import closing
from pathlib import Path
import sqlite3
from time import monotonic, sleep
from types import SimpleNamespace
import unittest
from unittest.mock import Mock, patch

import test_compact_gold_rosettes as r  # noqa: I100 (sets the engine path)
import compact_gold_rosettes as module  # noqa: E402
import test_rosette_early as early
from ticket_intent import _id, _script, _tagged_hash  # noqa: E402


class OwnerNeverComesBack(early.EarlyRosettes):
    def setUp(self):
        super().setUp()
        with closing(sqlite3.connect(self.queue.database)) as db, db:
            db.execute("CREATE TABLE compact_gold_reports (genesis TEXT, request_id TEXT, actor_script TEXT)")
            db.execute("INSERT INTO compact_gold_reports VALUES (?,?,?)",
                       (early.data.CHAIN, early.data.REQUEST, early.data.OWNER))
        header, self.target = self.queue.gateway._call, 1885571  # 28.77 in Q16, the one the ticket was computed with

        def call(method, params):
            if method == "getpgnauditstate":
                return [dict(request_id=r, audited=7 in self.core.audited, jobs=[dict(issued=self.core.height)] * 2)
                        for r in params[3]]
            if method == "getblockhash":
                return self.core.branch[params[0]]
            return dict(header(method, params), merit_target_q16=self.target)
        self.queue.gateway._call = call
        judge = self.chain.call

        def judged(method, params):
            if any(module._below_window(entry, self.target) for _, entry in early.entries_of(params[1])):
                raise r.CoreRpcError(-25, "Rosette merit is outside its Gold window")
            return judge(method, params)
        self.chain.call = judged

    def test_the_gold_after_the_audit_carries_them_without_a_new_look(self):
        miner = self.new_miner()
        self.idle(miner)  # its one look after the report, at the start of its next ticket
        self.assertEqual(len(self.sent), 1, "handed over at once, before any block carries the audit")
        self.assertEqual(self.queue.waiting(10), [], "never relayed before Core verified it")
        self.assertIsNone(self.queue.for_block(self.core.head, 100000), "Core cannot take them yet")
        self.core.mine(audited=7)  # the audit's block: the owner computes its ticket and never looks again
        self.queue.sweep(self.core.head)  # the node's relay turn at the new head
        self.assertTrue(self.queue.waiting(10), "queued, so relayed to every node")
        self.assertTrue(self.next_gold(), "the next Gold of any node carries them")
        self.assertTrue(self.chain.counted)

    def test_a_fifth_card_that_waits_for_a_place_still_gives_the_rosettes_of_its_earlier_gold(self):
        """Trial essai144-f (24 Dec 2026), block 26: a fifth card had found the Gold, then its identity mined on four.
        It never asked its node anything again, and the ten rosettes of its Gold stayed on its disk."""
        import light_ticket_cycle as cycle
        from light_work_client import WorkIdentityFull
        self.service_holds_no_report()
        miner = self.new_miner()
        miner.autonomous = Mock()
        miner.take_gold_batch = miner.compute = Mock(side_effect=AssertionError("a waiting card takes no audit"))
        self.idle(miner)  # its one look, too early: the node has not received the report
        self.assertEqual((len(self.sent), self.queue._waiting([early.data.REQUEST])), (1, set()))
        self.node_receives_the_report()
        self.core.mine(audited=7)
        client = SimpleNamespace(genesis=early.data.CHAIN, wait_head_move=lambda seen, wait: False, status=lambda: {
            "ready": True, "head_hash": self.core.head, "ticket_plan": {"anchor": early.data.CHAIN}})
        waiting = cycle.LightTicketCycle(client, actor="a", actor_script=early.data.OWNER, sign=None,
                                         state=Path(self.root) / "fifth-card")
        looks = []

        def look_then_wait(*args):
            looks.append(1)
            deadline = monotonic() + 5
            while miner._rosettes_due and monotonic() < deadline:
                sleep(0.01)  # the offer runs beside the loop
        with patch.object(waiting, "stream_planned", side_effect=WorkIdentityFull()), \
                patch.object(cycle, "_wait_to_retry", look_then_wait):
            waiting._stream_gold_plans(early.data.CHAIN, 0, None, lambda: len(looks) >= 2, audit_handoff=miner,
                                       publish_report=None, observe_plan=None, submit_audit=None)
        self.assertEqual(len(self.sent), 2, "offered again at its audit, once")
        self.assertTrue(self.next_gold(), "the next Gold of any node carries them")
        miner.autonomous.assignments.assert_not_called()
        self.assertFalse(miner._may_take(), "still closed to audits")
        self.assertIsNotNone(miner.request_lookup(min_interval=60), "a place found: the first request is never too soon")

    def service_holds_no_report(self):
        with closing(sqlite3.connect(self.queue.database)) as db, db:
            db.execute("DELETE FROM compact_gold_reports")

    def node_receives_the_report(self):
        with closing(sqlite3.connect(self.queue.database)) as db, db:
            db.execute("INSERT INTO compact_gold_reports VALUES (?,?,?)",
                       (early.data.CHAIN, early.data.REQUEST, early.data.OWNER))

    def carried(self):
        script = self.next_gold()
        return len(early.entries_of(script)) if script else 0

    def test_a_target_that_fell_before_the_block_loses_no_rosette(self):
        """Bench zero-doublon78 (23 Dec 2026), tickets 546, 761 and 974: 26.605 computed at 29.7, its report taken by a
        block at 29.6. The miner claimed from 26.7 up, the chain pays from 26.6: nobody ever claimed it."""
        self.idle(self.new_miner())  # its only look: it never comes back
        self.target = int(28.3 * 65536)  # 25.312 is a rosette too
        self.core.mine(audited=7)
        self.queue.sweep(self.core.head)
        self.assertEqual(self.carried(), 2, "26.259 and 25.312, in the very next Gold block")

    def test_a_near_miss_too_small_stops_at_the_node_without_a_refusal(self):
        miner = self.new_miner()
        self.idle(miner)
        self.assertEqual(len(early.entries_of(self.sent[-1])), 8, "all that a target of 27.5 would pay")
        self.core.mine(audited=7)
        self.queue.sweep(self.core.head)
        self.sent.clear()
        self.idle(miner)
        self.assertEqual(len(self.sent), 1, "offered again at its audit, in one piece")
        self.assertEqual(self.carried(), 1, "26.259 only, at 28.77")

    def test_only_too_small_near_misses_are_an_answer_not_a_refusal(self):
        self.target = 31 * 65536
        miner = self.new_miner()
        self.idle(miner)
        self.core.mine(audited=7)
        self.sent.clear()
        self.idle(miner)
        self.assertEqual((len(self.sent), self.carried()), (1, 0))
        self.assertEqual(self.queue._waiting([early.data.REQUEST]), set())

    def test_the_settlement_offers_the_same_proof_once_more_and_nothing_is_paid_twice(self):
        miner = self.new_miner()
        self.idle(miner)
        self.core.mine(audited=7)
        self.queue.sweep(self.core.head)
        self.next_gold()
        paid = set(self.chain.counted)
        for _ in range(4):
            self.idle(miner)
        self.assertIsNone(self.next_gold(), "never carried twice")
        self.assertEqual(self.chain.counted, paid)
        self.assertEqual((self.builds.call_count, len(paid)), (8, 1), "each proof is built once")

    def test_arrival_after_queue_drain_starts_a_new_handover(self):
        from threading import Event
        from types import SimpleNamespace
        miner, done = self.new_miner(), []
        idle, exit_allowed = Event(), Event()
        run = miner._hand_over

        def draining():
            run()
            if not idle.is_set():
                idle.set()
                exit_allowed.wait(3)

        def offer(path, state, report, head, detailed, *, handover=False):
            done.append(report.request)

        def send(request):
            path = Path(self.root) / "elsewhere" / (request + ".json")
            state = dict(ticket="aa" * 32, report_root="cc" * 32)
            miner._handover_rosettes(path, state, SimpleNamespace(request=request), self.core.head)
            return miner._handover

        miner._hand_over, miner._offer_rosettes = draining, offer
        first = send("aa" * 32)
        try:
            self.assertTrue(idle.wait(2))
            second = send("bb" * 32)
        finally:
            exit_allowed.set()
            first.join(3)
        second.join(3)
        self.assertFalse(first.is_alive() or second.is_alive())
        self.assertEqual(done, ["aa" * 32, "bb" * 32])
        self.assertFalse(miner._handovers)

    def test_two_reports_at_once_and_a_transport_failure_are_all_handed_over(self):
        """Astra (20 Dec, 16:16): a thread per report quit when another held the lock; a failure left its mark set."""
        from types import SimpleNamespace
        miner, done, failed = self.new_miner(), [], []
        early.worker.sleep = lambda seconds: None
        self.addCleanup(lambda: setattr(early.worker, "sleep", __import__("time").sleep))

        def offer(path, state, report, head, detailed, *, handover=False):
            self.assertTrue(handover)
            if report.request == "bb" * 32 and not failed:
                failed.append(1)
                raise early.worker.WorkConnectionError("ack lost")
            done.append(report.request)
        miner._offer_rosettes = offer
        state = dict(ticket="aa" * 32, report_root="cc" * 32)
        for request in ("aa" * 32, "bb" * 32):
            path = Path(self.root) / "elsewhere" / f"{request}.json"
            path.parent.mkdir(exist_ok=True)
            miner._handover_rosettes(path, state, SimpleNamespace(request=request), self.core.head)
        miner._handover.join()
        self.assertEqual(sorted(done), ["aa" * 32, "bb" * 32])


    def test_a_builder_stopped_with_the_engine_is_built_again_and_handed_over(self):
        """Bench zero-doublon56 (21 Dec 2026): the trial that kills the engine killed the proof builder of the handover
        (CalledProcessError); left to the offer at the audit, the rosettes waited 81 s for the card, three Golds."""
        from subprocess import CalledProcessError
        from types import SimpleNamespace
        miner, done, tries = self.new_miner(), [], []
        early.worker.sleep = lambda seconds: None
        self.addCleanup(lambda: setattr(early.worker, "sleep", __import__("time").sleep))

        def offer(path, state, report, head, detailed, *, handover=False):
            self.assertTrue(handover)
            tries.append(1)
            if len(tries) == 1:
                raise CalledProcessError(-9, ["pgn-proof-builder"])
            done.append(report.request)
        miner._offer_rosettes = offer
        state = dict(ticket="aa" * 32, report_root="cc" * 32)
        path = Path(self.root) / "elsewhere" / ("dd" * 32 + ".json")
        path.parent.mkdir(exist_ok=True)
        miner._handover_rosettes(path, state, SimpleNamespace(request="dd" * 32), self.core.head)
        miner._handover.join()
        self.assertEqual((len(tries), done), (2, ["dd" * 32]), "built again at once, never left to the next look")

    def test_a_builder_that_always_fails_is_left_to_the_audit_after_three_tries(self):
        from subprocess import CalledProcessError
        from types import SimpleNamespace
        miner, tries = self.new_miner(), []
        early.worker.sleep = lambda seconds: None
        self.addCleanup(lambda: setattr(early.worker, "sleep", __import__("time").sleep))

        def offer(path, state, report, head, detailed, *, handover=False):
            tries.append(1)
            raise CalledProcessError(1, ["pgn-proof-builder"])
        miner._offer_rosettes = offer
        state = dict(ticket="aa" * 32, report_root="cc" * 32)
        path = Path(self.root) / "elsewhere" / ("ee" * 32 + ".json")
        path.parent.mkdir(exist_ok=True)
        miner._handover_rosettes(path, state, SimpleNamespace(request="ee" * 32), self.core.head)
        miner._handover.join()
        self.assertEqual(len(tries), 3, "bounded: three tries, then the next look hands it over again")
        self.assertNotIn(("ee" * 32, "cc" * 32), miner._rosettes_handed)


for _name in [name for name in dir(early.EarlyRosettes) if name.startswith("test")]:
    setattr(OwnerNeverComesBack, _name, None)  # those run in test_rosette_early; only the cases above run here


OWNER = "0014" + "ab" * 20


class AuditedCore(r.FakeCore):
    """Core refuses every claim of a request whose audit no block carries yet. It lists the audit of a Gold under its
    request, and the one of a ticket without a Gold under a key of its own (native_early_gold_accepted_history.h)."""

    def __init__(self):
        super().__init__()
        self.audited, self.states, self.tickets = set(), 0, {}

    def call(self, method, params):
        if method == "getblockheader":
            return dict(hash=params[0])
        if method == "getpgnauditstate":
            self.states += 1
            assert len(params[3]) <= 100, "Core's batch bound"
            rows = [dict(request_id=r, audited=r in self.audited) for r in params[3]
                    if r not in self.tickets and r not in self.tickets.values()]
            return rows + [dict(request_id=key, audited=request in self.audited, report_kind="ticket", ticket_request=request)
                           for request, key in self.tickets.items() if key in params[3]]
        found = [c for e, c in self.claims.items() if e in r.pushed_payload(bytes.fromhex(params[1]), r.ROSETTE_TAG)]
        if any(c.request not in self.audited for c in found):
            self.calls.append(params)
            raise r.CoreRpcError(-25, "Rosette claim does not match settled audit history")
        return super().call(method, params)


class Gateway(r.FakeGateway):
    def _call(self, method, params):
        return self.rpc.call(method, params)


class Node(r.Case):
    def setUp(self):
        super().setUp()
        self.core = AuditedCore()
        self.now = 1_000_000
        self.queue = module.CompactGoldRosettes(Gateway(self.core), self.database, clock=lambda: self.now)
        self.hold(1, 2, 3)

    def claims(self, *numbers, **options):
        # A claim as Core encodes it: no branch, one segment field, one scientific field (rosette_entries reads them).
        return super().claims(*numbers, proof=b"\x00\x01\xaa\x01\xbb", **options)

    def hold(self, *numbers):
        with closing(sqlite3.connect(self.database)) as db, db:
            db.execute("CREATE TABLE IF NOT EXISTS compact_gold_reports (genesis TEXT, request_id TEXT, actor_script TEXT)")
            for n in numbers:
                db.execute("INSERT INTO compact_gold_reports VALUES (?,?,?)", (r.GENESIS, r.request_hex(n), OWNER))

    def early(self):
        with closing(sqlite3.connect(self.database)) as db:
            return db.execute("SELECT COUNT(*) FROM compact_gold_rosette_early").fetchone()[0]

    def new_head(self, head):
        self.queue.gateway.tip = head
        self.queue.sweep(head)

    def test_the_answer_counts_the_claims_of_the_batch_alone(self):
        """C waited here for the audit of the same ticket: judged with A and B, it is no part of their batch."""
        a, b, c = self.claims(1, 2, 3)
        for claim in (b, c):
            claim.request = a.request
            claim.entry = a.entry[:32] + (claim.n + 10).to_bytes(4, "little") + claim.entry[36:]
            claim.key = r.claim_wire_key(claim.entry)
            self.core.claims[claim.entry] = claim
        self.assertEqual(self.stage(c)["early"], 1)
        self.core.audited.add(a.request)
        self.core.refused.add(b.gap)
        answer = self.stage(a, b)
        self.assertEqual((answer["verified"], answer["early"]), (1, 0), "B is not held: its owner must know it")
        self.assertEqual(sorted(self.queued()), sorted([a.gap, c.gap]))

    def test_a_claim_refused_now_is_not_kept_because_a_second_offer_set_it_aside_again(self):
        a, b = self.claims(1, 2)
        b.request, b.entry = a.request, a.entry[:32] + (9).to_bytes(4, "little") + a.entry[36:]
        b.key = r.claim_wire_key(b.entry)
        self.core.claims[b.entry] = b
        self.hold(1)
        self.core.audited.add(a.request)
        self.core.refused.add(b.gap)
        keep = self.queue._keep

        def then_the_second_offer(*args):
            keep(*args)
            self.queue._too_early(r.HEAD, r.script_of(a, b))
        self.queue._keep = then_the_second_offer
        answer = self.stage(a, b)
        self.assertEqual((answer["verified"], answer["early"]), (1, 0))

    def test_kept_before_the_audit_queued_after_it(self):
        a, = self.claims(1)
        answer = self.stage(a)
        self.assertEqual((answer["verified"], answer["early"]), (0, 1))
        self.assertEqual((self.queued(), self.early()), ([], 1), "never relayed before Core verified it")
        self.new_head("e1" * 32)
        self.assertEqual(self.queued(), [], "still no block carries its audit")
        self.core.audited.add(a.request)
        self.new_head("e2" * 32)
        self.assertEqual((self.queued(), self.early()), ([a.gap], 0))

    def test_a_ticket_without_a_gold_is_queued_after_its_audit_too(self):
        """Bench zero-doublon67, 22 Dec 2026: 7 tickets, 47 near misses. Core never listed them under their request, so
        their claims stayed here until their lifetime ended and nobody was paid."""
        a, = self.claims(1)
        subject = _tagged_hash("PGN/GOLD/TICKET-AUDIT/1", _id(a.request) + _script(OWNER))
        self.core.tickets[a.request] = _tagged_hash("PGN/GOLD/CERTIFIED-BATCH-REPORT/1", _id(r.GENESIS) + _id(subject))
        self.stage(a)
        self.new_head("e1" * 32)
        self.assertEqual((self.queued(), self.early()), ([], 1), "no block carries its audit")
        self.core.audited.add(a.request)
        self.new_head("e2" * 32)
        self.assertEqual((self.queued(), self.early()), ([a.gap], 0))

    def test_a_stranger_report_is_refused_and_nothing_is_kept(self):
        z, = self.claims(9)
        with self.assertRaises(r.InvalidScope):
            self.stage(z)
        self.assertEqual(self.early(), 0)

    def test_an_audited_report_is_judged_at_once_and_one_bad_claim_lets_the_others_through(self):
        a, b = self.claims(2, 3)
        self.core.audited.update({a.request, b.request})
        self.core.refused.add(b.gap)
        answer = self.stage(a, b)
        self.assertEqual((answer["verified"], answer["early"]), (1, 0))
        self.assertEqual((self.queued(), self.early()), ([a.gap], 0), "the refused claim does not wait for ever")

    def test_a_hundred_waiting_reports_are_asked_of_core_once(self):
        """Astra, 20 Dec 2026: the pages of every report were asked again for each report, 202 calls for 101."""
        requests = [f"{n:064x}" for n in range(101)]
        with closing(sqlite3.connect(self.database)) as db, db:
            columns = [row[1] for row in db.execute("PRAGMA table_info(compact_gold_rosette_early)")]
            for n, request in enumerate(requests):
                values = dict(genesis=r.GENESIS, request=request, entry=f"{n:04x}", received=self.now)
                db.execute(f"INSERT INTO compact_gold_rosette_early ({','.join(columns)}) VALUES ({','.join('?' * len(columns))})",
                           [values[c] for c in columns])
        asked, call = [], self.core.call
        self.core.call = lambda method, params: asked.append(method) or call(method, params)
        self.new_head("e4" * 32)
        self.assertEqual(asked.count("getpgnauditstate"), 3)

    def test_a_near_miss_waits_for_its_block_however_late(self):
        """Until 23 Dec 2026 the node dropped it after two hours: lost, when its miner was gone."""
        a, = self.claims(1)
        self.stage(a)
        self.now += 40 * 86400
        self.new_head("e1" * 32)
        self.assertEqual(self.early(), 1, "no block carries its ticket yet")
        self.core.audited.add(a.request)
        self.new_head("e2" * 32)
        self.assertEqual((self.queued(), self.early()), ([a.gap], 0))

    def test_a_ticket_archived_by_a_node_cut_off_is_still_paid(self):
        """Its report left the node at the end of its hour; the block that carries its audit is seen afterwards."""
        a, = self.claims(1)
        subject = _tagged_hash("PGN/GOLD/TICKET-AUDIT/1", _id(a.request) + _script(OWNER))
        self.core.tickets[a.request] = _tagged_hash("PGN/GOLD/CERTIFIED-BATCH-REPORT/1", _id(r.GENESIS) + _id(subject))
        self.stage(a)
        with closing(sqlite3.connect(self.database)) as db, db:
            db.execute("DELETE FROM compact_gold_reports")
            db.execute("CREATE TABLE expired_gold_reports (genesis TEXT, request_id TEXT, evidence TEXT)")
            db.execute("INSERT INTO expired_gold_reports VALUES (?,?,json_object('owner',?))",
                       (r.GENESIS, a.request, OWNER))
        self.core.audited.add(a.request)
        self.new_head("e2" * 32)
        self.assertEqual((self.queued(), self.early()), ([a.gap], 0))

    def test_only_a_full_table_forgets_and_only_the_very_old(self):
        a, b = self.claims(1, 2)
        old = module.MAX_EARLY
        module.MAX_EARLY = 1
        try:
            self.stage(a)
            for wait in (0, module._EARLY_FORGOTTEN):
                self.now += wait
                with self.assertRaises(r.InvalidScope):
                    self.stage(b)
            self.now += 1
            self.stage(b)
        finally:
            module.MAX_EARLY = old
        self.core.audited.update({a.request, b.request})
        self.new_head("e3" * 32)
        self.assertEqual(self.queued(), [b.gap])

    def test_one_look_per_head_and_no_claim_check_before_the_audit(self):
        a, = self.claims(1)
        self.stage(a)
        calls, states = len(self.core.calls), self.core.states
        for _ in range(5):
            self.new_head("e4" * 32)
        self.assertEqual(len(self.core.calls) - calls, 0, "Core is not asked to judge a claim before its audit")
        self.assertEqual(self.core.states - states, 1, "one audit-state read for this head")
        self.new_head("e5" * 32)
        self.assertEqual(self.core.states - states, 2)

    def test_the_33rd_report_is_never_starved(self):
        """Astra (20 Dec, 16:16): with 32 reports waiting, the 33rd, audited, was never looked at before its expiry."""
        numbers = list(range(1, 41))
        self.hold(*numbers[3:])
        made = self.claims(*numbers)
        for c in made:
            self.stage(c)
        self.core.audited.add(made[-1].request)
        self.new_head("a0" * 32)
        self.assertEqual(self.queued(), [made[-1].gap], "judged at the first head after its audit")

    def test_a_failed_write_keeps_the_copy(self):
        """Astra (20 Dec, 16:16): the early rows were deleted before the verified claims were written."""
        a, = self.claims(1)
        self.stage(a)
        self.core.audited.add(a.request)
        real = self.queue._keep

        def broken(*args, **options):
            raise module.CoreObservationError("disk full")
        self.queue._keep = broken
        with self.assertRaises(module.CoreObservationError):  # the relay turn catches it and tries again
            self.new_head("e6" * 32)
        self.assertEqual((self.queued(), self.early()), ([], 1), "kept for the next turn")
        self.queue._keep = real
        self.new_head("e6" * 32)
        self.assertEqual((self.queued(), self.early()), ([a.gap], 0))

    def test_a_head_that_moves_while_judging_writes_nothing(self):
        a, = self.claims(1)
        self.stage(a)
        self.core.audited.add(a.request)
        self.queue.gateway.tip = "f1" * 32  # Core moved on
        self.queue.sweep("e7" * 32)
        self.assertEqual((self.queued(), self.early()), ([], 1))

    def test_one_claim_per_near_miss(self):
        """Astra (point b): two batches with two encodings of one near miss made rosette_batch refuse the set."""
        a, = self.claims(1)
        twin = r.Claim(1, proof=b"\x00\x01\xcc\x01\xdd")
        self.core.claims[twin.entry] = twin
        self.stage(a)
        self.stage(twin)
        self.assertEqual(self.early(), 1)


if __name__ == "__main__":
    unittest.main()
