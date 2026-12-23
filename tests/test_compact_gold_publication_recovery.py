"""Recover a signed Gold submission from its immutable report snapshot."""
import json
import multiprocessing
import sys
import tempfile
import unittest
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
from threading import Barrier
from types import SimpleNamespace
from unittest.mock import Mock, patch

ROOT = Path(__file__).resolve().parents[1]
for path in ("src/engine/gold", "src/engine/runtime_host",
             "src/engine/cpu_auditor/shared_service", "src/protocol"):
    sys.path.insert(0, str(ROOT / path))

from compact_audit_worker import CompactAuditHandoff
from light_ticket_cycle import LightTicketCycle
from light_work_client import LightWorkClient, WorkConnectionError, WorkHeadChanged
from report_commitment import canonical_bytes, digest, seal_report


def ticket_cycle(root, client):
    """Build the cycle through its real constructor, so that it has every attribute today's class needs."""
    return LightTicketCycle(client, actor="owner", actor_script="owner", sign=None, state=root)


def write_planned_report(outbox, work, computed, barrier, results):
    worker = ticket_cycle(outbox, SimpleNamespace(genesis=work["genesis"]))
    body = computed["body"]
    job = dict(start=body["start"], end=body["end"],
               threshold_policy={"sha256": body["policy_sha256"]})

    def compute(_):
        barrier.wait()
        return computed

    with patch("light_ticket_cycle.prepare_native_ticket", return_value=job):
        try:
            results.put(("root", worker.compute_planned(work, compute)[1]))
        except ValueError as error:
            results.put(("error", str(error)))


class CompactGoldRecovery(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        outbox = Path(temporary.name)
        fixtures = ROOT / "tests/fixtures/network"
        work = json.loads((fixtures / "issued-work.json").read_bytes())
        computed = json.loads((fixtures / "computed-report.json").read_bytes())
        self.work = work
        self.computed = computed
        self.signed = seal_report(computed, work, nonce="11" * 32)
        self.replacement = seal_report(computed, work, nonce="22" * 32)
        self.folder = outbox / "tickets" / work["ticket"]
        self.folder.mkdir(parents=True)
        self.current = self.folder / "network-report.json"
        self.current.write_bytes(canonical_bytes(self.replacement))
        self.pending = outbox / "gold-pending-publication.json"
        self.intent = dict(genesis=work["genesis"], actor="owner", parent="aa" * 32,
                           request_id=work["request_id"], ticket=work["ticket"],
                           report_root=self.signed["report_root"], commitment="bb" * 32,
                           proof="cc", height=42)
        self.submit = Mock(return_value={"accepted": True})
        self.cycle = ticket_cycle(outbox, SimpleNamespace(genesis=work["genesis"], submit_planned_gold=self.submit))

    def test_resume_uses_signed_snapshot_and_preserves_other_report(self):
        self.pending.write_bytes(canonical_bytes(dict(self.intent, sealed_report=self.signed)))
        self.assertEqual(self.cycle._recover_genesis_publication(self.pending), {"accepted": True})
        self.submit.assert_called_once()
        self.assertFalse(self.pending.exists())
        self.assertEqual(self.current.read_bytes(), canonical_bytes(self.replacement))
        self.assertEqual(json.loads((self.folder / "gold-network-acceptance.json").read_bytes()),
                         {"accepted": True})

    def test_wrong_or_missing_snapshot_never_submits(self):
        for intent in (self.intent, dict(self.intent, sealed_report=self.replacement)):
            with self.subTest(intent_fields=tuple(intent)):
                raw = canonical_bytes(intent)
                self.pending.write_bytes(raw)
                with self.assertRaisesRegex(ValueError, "immutable commitment"):
                    self.cycle._recover_genesis_publication(self.pending)
                self.submit.assert_not_called()
                self.assertEqual(self.pending.read_bytes(), raw)
                self.assertEqual(self.current.read_bytes(), canonical_bytes(self.replacement))

    def test_stale_parent_preserves_only_copy_of_signed_report(self):
        raw = canonical_bytes(dict(self.intent, sealed_report=self.signed))
        self.pending.write_bytes(raw)
        self.submit.side_effect = WorkHeadChanged("The accepted tip changed")
        with self.assertRaisesRegex(ValueError, "signed report remains"):
            self.cycle._recover_genesis_publication(self.pending)
        self.submit.assert_called_once()
        self.assertEqual(self.pending.read_bytes(), raw)
        self.assertFalse((self.folder / "gold-network-acceptance.json").exists())

    def test_stale_parent_with_original_report_can_rebuild(self):
        self.current.write_bytes(canonical_bytes(self.signed))
        self.pending.write_bytes(canonical_bytes(dict(self.intent, sealed_report=self.signed)))
        self.submit.side_effect = WorkHeadChanged("The accepted tip changed")
        self.assertIsNone(self.cycle._recover_genesis_publication(self.pending))
        self.assertFalse(self.pending.exists())
        self.assertEqual(self.current.read_bytes(), canonical_bytes(self.signed))

    def test_a_gold_beaten_by_another_block_never_holds_the_next_reports(self):
        """Bench zero-doublon76 (22 Dec 2026): two Golds for block 16, taken by a third miner. The node refused the
        batch (400), then answered that the head had moved to the question asked before giving up: that second answer
        skipped the release. Two Light Miners sent the same Gold again every second and no other report of theirs."""
        self.current.write_bytes(canonical_bytes(self.signed))
        self.pending.write_bytes(canonical_bytes(dict(self.intent, sealed_report=self.signed, claim="dd",
                                                      audit_receipts=None)))
        refused = WorkConnectionError("Work service returned HTTP 400")
        refused.at(("127.0.0.1", 1, "00"), "/v1/planned-gold-submit", 400)
        self.submit.side_effect = refused
        client = self.cycle.client
        client.planned_gold_batch = Mock(side_effect=WorkHeadChanged("The requested Gold head changed"))
        self.cycle.verify = lambda *_: True
        report = Mock(request=self.work["request_id"], owner="owner")
        rules = Mock(report_audits_from=1)
        head = Mock(return_value=self.intent["parent"])
        with patch("autonomous_deposit.read_claim", return_value=(report, "s", None, None)), \
                patch("light_ticket_cycle.SelfReservation.from_lease", return_value=Mock(deadline=2**40)), \
                patch("light_ticket_cycle.rules_for", return_value=rules), \
                patch.object(self.cycle, "_ready_head", head):
            with self.assertRaises(WorkConnectionError):  # still the head: the Gold can win, it stays
                self.cycle._recover_genesis_publication(self.pending)
            self.assertTrue(self.pending.exists())
            head.return_value = "ee" * 32
            self.assertIsNone(self.cycle._recover_genesis_publication(self.pending))
        client.planned_gold_batch.assert_called()
        self.assertFalse(self.pending.exists())
        self.assertEqual(self.current.read_bytes(), canonical_bytes(self.signed))

    def test_concurrent_writers_return_the_same_committed_root(self):
        self.current.unlink()
        computed_body = self.computed["body"]
        job = dict(start=computed_body["start"], end=computed_body["end"],
                   threshold_policy={"sha256": computed_body["policy_sha256"]})
        ready = Barrier(2, timeout=5)

        def compute(_):
            ready.wait()
            return self.computed

        with patch("light_ticket_cycle.prepare_native_ticket", return_value=job), ThreadPoolExecutor(2) as pool:
            reports = [pool.submit(self.cycle.compute_planned, self.work, compute) for _ in range(2)]
            roots = [report.result(timeout=10)[1] for report in reports]
        self.assertEqual(roots, [json.loads(self.current.read_bytes())["report_root"]] * 2)

    def test_process_race_preserves_one_report_and_rejects_divergence(self):
        context = multiprocessing.get_context("spawn")
        for diverge in (False, True):
            with self.subTest(diverge=diverge):
                self.current.unlink()
                second = json.loads(canonical_bytes(self.computed))
                if diverge:
                    counts = second["body"]["counts"]
                    counts[0] = str(int(counts[0]) + 1)
                    second["sha256"] = digest(second["body"])
                results = context.Queue()
                barrier = context.Barrier(2, timeout=10)
                workers = [
                    context.Process(target=write_planned_report,
                                    args=(self.folder.parent.parent, self.work, report, barrier, results))
                    for report in (self.computed, second)
                ]
                try:
                    for worker in workers:
                        worker.start()
                    observed = [results.get(timeout=20) for _ in workers]
                finally:
                    for worker in workers:
                        if worker.pid is None:
                            continue
                        worker.join(timeout=2)
                        if worker.is_alive():
                            worker.terminate()
                            worker.join()
                    results.close()
                self.assertEqual([worker.exitcode for worker in workers], [0, 0])
                root = json.loads(self.current.read_bytes())["report_root"]
                if diverge:
                    self.assertCountEqual(observed, [
                        ("root", root),
                        ("error", "Concurrent computation differs from the retained planned report"),
                    ])
                else:
                    self.assertEqual(observed, [("root", root)] * 2)

    def test_rejected_reseal_advances_only_when_the_exact_owner_request_is_settled(self):
        self.cycle._ready_head = Mock(return_value="aa" * 32)
        self.cycle.sign = Mock(return_value="signed")
        owned = SimpleNamespace(challenge=Mock(), request=self.work["request_id"], owner="owner")
        self.cycle._owned_compact_report = Mock(return_value=(owned, self.folder / "audit.json", {}))
        options = dict(self.work, target_numerator=1000, target_denominator=1)
        rejection = WorkConnectionError("The local report changed")
        self.cycle.client.stage_compact_report = Mock(side_effect=rejection)
        self.cycle.client.settled_compact_report = Mock(return_value=None)

        def publish():
            return self.cycle.publish_compact("bb" * 32, 23, options,
                                              self.replacement["report_root"], builder=None)

        with self.assertRaises(WorkConnectionError) as error:
            publish()
        self.assertIs(error.exception, rejection)
        self.submit.assert_not_called()

        confirmed = {"report_root": self.signed["report_root"]}
        self.cycle.client.settled_compact_report.return_value = confirmed
        self.assertEqual(publish(), {"report_included": True, "confirmed_report": confirmed})
        self.cycle.client.settled_compact_report.assert_called_with("aa" * 32, self.work["request_id"], "owner")
        self.submit.assert_not_called()
        self.assertEqual(self.current.read_bytes(), canonical_bytes(self.replacement))

    def test_confirmation_rejects_a_foreign_owner_or_head(self):
        parent, request = "aa" * 32, self.work["request_id"]
        owner = "0014" + "12" * 20
        row = dict(miner_script=owner, report_root="11" * 32, details_root="22" * 32,
                   commitment_height=95, height=95, block="33" * 32,
                   commitment_block="33" * 32, challenge_anchor="44" * 32)
        client = LightWorkClient.__new__(LightWorkClient)
        reply = dict(ready=True, head_hash=parent, head_height=114, request_id=request,
                     confirmed_report=row)
        client._exchange = Mock(return_value=reply)
        self.assertEqual(client.settled_compact_report(parent, request, owner), row)
        for foreign in (dict(reply, request_id="ff" * 32), dict(reply, head_hash="bb" * 32),
                        dict(reply, confirmed_report=dict(row, miner_script="0014" + "ff" * 20))):
            with self.subTest(foreign=foreign), self.assertRaises(WorkConnectionError):
                client._exchange.return_value = foreign
                client.settled_compact_report(parent, request, owner)

    def test_superseded_local_audit_does_not_block_resources_and_rechecks_after_head_change(self):
        self.cycle.client.observe_compact_report = Mock(side_effect=WorkConnectionError("Superseded report"))
        self.cycle.client.settled_compact_report = Mock(return_value={"height": 95})
        handoff = CompactAuditHandoff(self.cycle, None, None, None)
        local = SimpleNamespace(request=self.work["request_id"], owner=self.cycle.script)
        handoff._active = lambda: [(self.current, {"staged_parent": "cc" * 32}, local)]
        self.assertEqual(list(handoff._inspect("aa" * 32, rebind=True)), [])
        self.assertEqual(list(handoff._inspect("aa" * 32, rebind=True)), [])
        self.cycle.client.settled_compact_report.assert_called_once()
        self.assertTrue(self.current.is_file())
        self.cycle.client.settled_compact_report.return_value = None
        with self.assertRaisesRegex(WorkConnectionError, "Superseded report"):
            list(handoff._inspect("bb" * 32, rebind=True))

    def test_worker_advances_cursor_through_a_previously_settled_request(self):
        parent, anchor = "aa" * 32, "bb" * 32
        first = dict(self.work, target_numerator=1000, target_denominator=1)
        next_request, next_ticket = "cc" * 32, "dd" * 32
        second = dict(first, request_id=next_request, work_id=next_request, ticket=next_ticket)
        computed = json.loads(canonical_bytes(self.computed))
        computed["body"]["ticket_id"] = next_ticket
        computed["sha256"] = digest(computed["body"])
        sealed = seal_report(computed, second)
        second_file = self.folder.parent / next_ticket / "network-report.json"
        second_file.parent.mkdir()
        second_file.write_bytes(canonical_bytes(sealed))
        self.cycle._ready_head = Mock(return_value=parent)
        self.cycle.actor = "miner"
        self.cycle.sign = Mock(return_value="signature")
        self.cycle.client.observe_planned_work = Mock(side_effect=[(parent, first), (parent, second)])
        self.cycle.compute_planned = Mock(side_effect=[
            (first, self.replacement["report_root"]), (second, sealed["report_root"]),
        ])
        # The owned compact report exists on disk, as _owned_compact_report leaves it: staging
        # records its parent there under the report state lock.
        owned_state = self.current.with_name("audit.json")
        owned_state.write_bytes(canonical_bytes({}) + b"\n")
        self.cycle._owned_compact_report = Mock(side_effect=[
            (SimpleNamespace(challenge=Mock(), request=work["request_id"], owner=self.cycle.script),
             owned_state, {})
            for work in (first, second)
        ])
        self.cycle.client.stage_compact_report = Mock(side_effect=[
            WorkConnectionError("Old reseal rejected"), {"report_staged": True},
        ])
        self.cycle.client.settled_compact_report = Mock(return_value={"height": 95})
        self.cycle.stream_planned(anchor, 23, None, lambda: False, round_limit=25,
                                 publish_report=lambda *args, **kwargs: self.cycle.publish_compact(
                                     *args, builder=None, **kwargs))
        cursor = self.cycle.outbox.root / "planned-work-cursor.json"
        self.assertEqual(json.loads(cursor.read_bytes())["round"], 25)
        self.assertEqual(self.cycle.compute_planned.call_args_list[-1].args[0]["request_id"], next_request)
        self.assertEqual(json.loads(owned_state.read_bytes())["staged_parent"], parent)
        self.submit.assert_not_called()


if __name__ == "__main__":
    unittest.main()
