"""A miner has nothing to claim: its report and the proofs of its near misses are one message.

Alex, 24 December 2026: « Un paiement est fait sur une adresse. Il n'y a rien à réclamer. » Bench banc144-4hc, the same
day: the PC of N09 went off 79 s after its ticket (plage 96). Its report was audited without it, and its ten rosettes
waited 40 minutes for it to come back, because their proofs only left at its next look.

Real miner cycle, transport checks and SQLite. Only Core, the native proofs and the signatures are fixtures.
"""
from contextlib import closing
import sqlite3
from pathlib import Path
from subprocess import TimeoutExpired
from tempfile import TemporaryDirectory
from types import SimpleNamespace
import unittest
from unittest.mock import Mock, patch

import test_m20_deposit as deposits
import test_gold_production_cycle as production
import test_rosette_early as early
import compact_audit_worker as worker
from compact_gold_rosettes import CompactGoldRosettes, rosette_entries
import compact_gold_rosettes as store
from horizon_core_rpc import CoreRpcError
from light_gateway import CoreObservationError
from light_work_client import WorkConnectionError, WorkServiceUnavailable
from loopback_http import body_limit
from relay_reports import EarlyRosetteKind
from report_commitment import digest
from ticket_intent import _id, _tagged_hash

NUMBER = 1478
START = 150_000_000_000_000_000_000 + NUMBER * 250_000_000_000_000
NEAR = (START + 1001, 1200), (START + 9001, 1240)  # merits 25.8 and 26.7, under the Gold target of 27.5


class NothingToClaim(unittest.TestCase):
    def setUp(self):
        self.d = d = deposits.ProductionDeposits()
        d.setUp()
        self.addCleanup(d.doCleanups)
        self.f, self.fx = d.f, d.fx
        self.queue = self.f.settlement.rosettes = CompactGoldRosettes(self.f.g, self.f.path, clock=lambda: self.f.now)
        self.handoff = self.fx.fixture.handoff
        self.handoff.rosette_builder = "native"
        self.enterContext(patch.object(worker, "build", side_effect=lambda *a, **k: early.native(*a, root="33" * 32)))
        seal = production.seal_report

        def with_near_misses(computed, work):
            computed["body"]["best"] += [dict(lower_prime=str(p), upper_prime=str(p + gap), gap=gap) for p, gap in NEAR]
            computed["sha256"] = digest(computed["body"])
            return seal(computed, work)
        self.enterContext(patch.object(production, "seal_report", side_effect=with_near_misses))
        # The miner is never heard again after its report: any claim of its own fails the trial.
        self.d.p.client.stage_rosette_claims = Mock(side_effect=AssertionError("a miner has nothing to claim"))
        self.audited, self.paid, self.asked = set(), set(), []
        native, rpc = self.f.g._call, self.f.g.rpc

        def call(method, args):
            if method == "getpgnauditstate" and len(args) == 5 and args[0] == 0:
                return [dict(request_id=r, audited=r in self.audited, jobs=[dict(issued=441)] * 2,
                             ticket_target_q16=1802240) for r in args[3]]  # 27.5, the target of its start
            if method == "getblockheader" and args[0] == self.f.g.tip:
                return dict(hash=args[0], merit_target_q16=1802240, confirmations=1, height=self.fx.core.height)
            return native(method, args)

        def answer(method, args):
            if method != "getpgnrosetteclaims":
                return rpc.call(method, args)
            self.asked.append(args)
            entries = rosette_entries(args[1])
            if any(key[0][::-1].hex() not in self.audited for key, _ in entries):
                raise CoreRpcError(-25, "Rosette claim does not match settled audit history")
            return dict(head=args[0], claims=[dict(gap=f"{key[2]:064x}", request=key[0][::-1].hex(), entry=wire.hex(),
                                                   confirmed=wire in self.paid) for key, wire in entries])
        self.f.g._call, self.f.g.rpc = call, SimpleNamespace(call=answer)

    def kept(self, request):
        with closing(sqlite3.connect(self.f.path)) as db:
            return [wire for wire, in db.execute(
                "SELECT entry FROM compact_gold_rosette_early WHERE request=? ORDER BY rowid", (request,))]

    def test_its_pc_goes_off_after_its_report_and_never_comes_back(self):
        request = self.fx.produce(NUMBER)
        # From here the miner no longer exists: nothing below uses it.
        self.assertEqual(len(self.kept(request)), len(NEAR), "the node held both proofs as it accepted the report")
        self.assertFalse(self.asked, "keeping them asks Core nothing: no new block can refuse them")
        self.assertEqual(self.queue.early_waiting(10), self.kept(request)[::-1], "told to every neighbour")
        self.queue.sweep(self.f.g.tip)
        self.assertIsNone(self.queue.for_block(self.f.g.tip, 100000), "nothing is paid before the audit")

        self.audited.add(request)  # its two audits are in a block, made by others
        self.queue._ripened = None  # that block is a new head
        self.queue.sweep(self.f.g.tip)
        script = self.queue.for_block(self.f.g.tip, 100000)
        self.assertIsNotNone(script, "the next Gold of any miner pays them")
        carried = [wire for _, wire in rosette_entries(script)]
        self.assertEqual(sorted(carried), sorted(set(carried)))
        self.assertEqual(len(carried), len(NEAR))
        self.paid.update(carried)
        self.queue._swept = None, None
        self.queue.sweep(self.f.g.tip)
        self.assertIsNone(self.queue.for_block(self.f.g.tip, 100000), "each one is paid once only")
        self.d.p.client.stage_rosette_claims.assert_not_called()

    def test_its_node_goes_off_with_it_and_another_computer_pays(self):
        """Robert's PC: the miner and its node stop together. The proofs must already be on another computer."""
        request = self.fx.produce(NUMBER)
        scope = (request, _id(_tagged_hash("PGN/TICKET-LANE-TICKET/1", _id(request))).hex(), 0, 0,
                 self.fx.core.reports[request].scientific_root)  # native proofs are fixtures: what a real one opens
        with TemporaryDirectory() as elsewhere, patch.object(store, "_preview_record", return_value=(scope, None)):
            path = Path(elsewhere) / "other-node.sqlite"
            other = CompactGoldRosettes(self.f.g, path, clock=lambda: self.f.now)
            here = EarlyRosetteKind(self.f.g)
            there = EarlyRosetteKind(SimpleNamespace(genesis=self.f.g.genesis,
                                                     gold_settlement=SimpleNamespace(rosettes=other)))
            pieces = here.pieces()
            self.assertEqual(len(pieces), len(NEAR), "told to the neighbours in the turn after the report")
            self.assertEqual([there.verify(piece) for piece in pieces], [None] * len(NEAR), "they wait for their report")
            with closing(sqlite3.connect(self.f.path)) as db, closing(sqlite3.connect(path)) as copy, copy:
                table, = db.execute("SELECT sql FROM sqlite_master WHERE name='compact_gold_reports'").fetchone()
                copy.execute(table)
                for row in db.execute("SELECT * FROM compact_gold_reports"):  # the report travels too (relay_reports)
                    copy.execute(f"INSERT INTO compact_gold_reports VALUES ({','.join('?' * len(row))})", row)
            for piece in pieces:
                self.assertIs(there.verify(piece), True)
                self.assertTrue(there.deliver(piece))
                self.assertFalse(there.deliver(piece), "the same proof told twice is kept once")
            # From here neither the miner nor its node exists: its store is gone with it.
            with closing(sqlite3.connect(self.f.path)) as db, db:
                db.execute("DELETE FROM compact_gold_rosette_early")
            self.audited.add(request)
            other.sweep(self.f.g.tip)
            carried = [wire for _, wire in rosette_entries(other.for_block(self.f.g.tip, 100000))]
            self.assertEqual((len(carried), len(set(carried))), (len(NEAR),) * 2, "each one, once")

    def they_may_follow(self):
        """Their own route, right behind the report: the real store takes them."""
        def route(head, script):
            try:
                return self.queue.stage(dict(head_hash=head, claims=script))
            except CoreObservationError as error:  # the gateway answers 503, and the miner tries again
                raise WorkServiceUnavailable(str(error), http_status=503) from error
        self.d.p.client.stage_rosette_claims = Mock(side_effect=route)

    def followed(self, request, why):
        self.handoff._handover.join(10)
        self.assertEqual(len(self.kept(request)), len(NEAR), why)

    def test_they_do_not_leave_a_second_time(self):
        request = self.fx.produce(NUMBER)
        path = worker.compact_report_path(self.d.p.root, request)
        state = worker.read_state(path)
        self.handoff._handover_rosettes(path, state, self.fx.core.reports[request], self.f.g.tip)
        self.assertFalse(self.handoff._handovers)
        self.assertIsNone(self.handoff._handover)

    def test_a_node_of_an_older_version_still_takes_the_report(self):
        self.they_may_follow()
        request_of, seen = self.fx.reader._exchange, []

        def older(method, route, schema, payload):
            if route == "/v1/planned-report":
                seen.append("rosettes" in payload)
                if "rosettes" in payload:
                    raise WorkConnectionError("Work service returned HTTP 400").at(("offline", 0, None), route, 400)
            return request_of(method, route, schema, payload)
        self.fx.reader._exchange = older
        self.fx.reader._exchange_at = lambda endpoint, *args: older(*args)
        request = self.fx.produce(NUMBER)
        self.assertEqual(seen[:2], [True, False], "one report left alone, and none was refused for good")
        self.assertIn(request, self.fx.core.reports)
        self.followed(request, "its near misses follow at once by their own route, which it knows")

    def test_an_older_door_hears_the_end_of_the_lease_after_the_report_only(self):
        """Fable audit, D2: the end left at the first refusal, found no report, and the next draw waited for it."""
        self.they_may_follow()
        request_of, order = self.fx.reader._exchange, []

        def older(method, route, schema, payload):
            if "rosettes" in payload:
                order.append("refused")
                raise WorkConnectionError("Work service returned HTTP 413").at(("offline", 0, None), route, 413)
            order.append("report")
            return request_of(method, route, schema, payload)
        reader = self.fx.reader
        reader._exchange = older
        reader._exchange_with_gateway = lambda *args: (older(*args), ("offline", 0, None))
        reader._door_tickets, reader._door_stores = object(), {}
        reader._door_end = lambda *a: order.append("end")
        self.fx.produce(NUMBER)
        self.assertEqual(order[:3], ["refused", "report", "end"])

    def test_a_connection_cut_under_the_proofs_lets_the_report_go_alone_next_time(self):
        """Fable audit, D3: a message too large for a slow link or an older node never got through."""
        reader = self.fx.reader
        cases = (WorkConnectionError("Work-service connection failed"), False), \
                (WorkServiceUnavailable("the door took more than its 12 seconds", http_status=503), False), \
                (WorkServiceUnavailable("the head moved", http_status=409), True)
        for number, (error, again) in enumerate(cases):
            sent = []

            def cut(anchor, head, report, signature, early_ack, deposit, rosettes=None):
                sent.append(bool(rosettes))
                if len(sent) == 1:
                    raise error
                return dict(report_staged=True)
            reader._stage_compact_report = cut
            report = SimpleNamespace(request=f"{number:064x}")
            with self.subTest(str(error)):
                with self.assertRaises(WorkConnectionError):
                    reader.stage_compact_report("aa", "bb", report, "sig", rosettes="cd")
                reader.stage_compact_report("aa", "bb", report, "sig", rosettes="cd")
                self.assertEqual(sent, [True, again])

    def test_a_slow_proof_tool_holds_the_report_two_seconds_once(self):
        """Fable audit, D1: forty seconds a proof, and the next ticket waits for this report."""
        clock, limits = [100.0], []

        def slow(*args, timeout):
            limits.append(timeout)
            clock[0] += min(1.5, timeout)
            if timeout < 1.5:
                raise TimeoutExpired("native", timeout)
            return early.native(*args, root="33" * 32)
        with patch.object(worker, "monotonic", side_effect=lambda: clock[0]), \
                patch.object(worker, "build", side_effect=slow):
            request = self.fx.produce(NUMBER)
            self.assertFalse(self.kept(request))
            path = worker.compact_report_path(self.d.p.root, request)
            self.assertEqual(self.handoff.report_rosettes(path, worker.read_state(path), self.fx.core.reports[request]), "")
        self.assertEqual(limits, [2.0, 0.5], "within two seconds together, and tried once")

    def test_slow_proofs_follow_their_report_without_another_look_of_the_miner(self):
        """Agent PGN, 24 Dec 2026: past two seconds they waited for the next look, of a PC that may be off by then."""
        def slow(*args, timeout=None):
            if timeout is not None:
                raise TimeoutExpired("native", timeout)
            return early.native(*args, root="33" * 32)
        self.they_may_follow()
        with patch.object(worker, "build", side_effect=slow):
            self.followed(self.fx.produce(NUMBER), "in the background, right after the report")

    def staged_again(self, request):
        """The same report once more: the answer to the first sending was lost, the chain has settled it since."""
        path = worker.compact_report_path(self.d.p.root, request)
        client = self.handoff.cycle.client
        with patch.object(client, "stage_compact_report", side_effect=WorkConnectionError("settled")), \
                patch.object(client, "settled_compact_report", return_value=dict(height=441), create=True):
            return self.handoff.cycle._stage_owned_compact_report(
                "aa", self.f.g.tip, self.fx.core.reports[request], path, worker.read_state(path), self.handoff)[0]

    def test_a_report_settled_while_its_answer_was_lost_still_sends_its_proofs(self):
        """Common Fable audit, 24 Dec 2026, piece C."""
        self.they_may_follow()
        request = self.fx.produce(NUMBER)
        self.handoff._rosettes_handed.clear()  # nothing said that the node kept them, and it did not
        with closing(sqlite3.connect(self.f.path)) as db, db:
            db.execute("DELETE FROM compact_gold_rosette_early")
        self.assertTrue(self.staged_again(request)["report_included"])
        self.followed(request, "its answer was lost, not its proofs")

    def test_proofs_that_cannot_be_queued_never_stop_an_accepted_report(self):
        request = self.fx.produce(NUMBER)
        with patch.object(self.handoff, "_handover_rosettes", side_effect=OSError("disk")) as queued:
            self.assertTrue(self.staged_again(request)["report_included"])
        queued.assert_called_once()

    def test_a_report_sent_again_carries_the_proofs_already_built(self):
        """Fable audit, D6: the node that took the report first may never come back."""
        request = self.fx.produce(NUMBER)
        path = worker.compact_report_path(self.d.p.root, request)
        with patch.object(worker, "build", side_effect=AssertionError("nothing is built again")):
            script = self.handoff._ready_rosettes(path, self.fx.core.reports[request])
        self.assertEqual(sorted(wire for _, wire in rosette_entries(script)), sorted(self.kept(request)))

    def test_no_near_miss_ever_refuses_its_report(self):
        self.they_may_follow()
        with patch.object(store, "MAX_EARLY", 0):
            self.assertFalse(self.kept(self.fx.produce(NUMBER)), "no room: the ordinary way remains")

    def test_a_proof_that_cannot_be_built_never_holds_the_report(self):
        worker.build.side_effect = RuntimeError("the native helper stopped")
        self.assertFalse(self.kept(self.fx.produce(NUMBER)))

    def test_a_refused_report_leaves_no_proof_behind(self):
        with patch.object(CompactGoldRosettes, "keep_with_report", side_effect=sqlite3.OperationalError("disk full")):
            with self.assertRaises(Exception):
                self.fx.produce(NUMBER)
        with closing(sqlite3.connect(self.f.path)) as db:
            self.assertEqual(db.execute("SELECT COUNT(*) FROM compact_gold_rosette_early").fetchone(), (0,))

    def test_the_route_takes_a_report_with_all_its_proofs(self):
        self.assertGreaterEqual(body_limit(self.f.g, "/v1/planned-report"), body_limit(self.f.g, "/v1/rosette-claims"))


if __name__ == "__main__":
    unittest.main()
