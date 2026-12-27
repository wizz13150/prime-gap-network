"""Audit pillar. Keep the sealed report, retry a lost settlement and isolate unreadable draws."""
from contextlib import ExitStack
import json
from pathlib import Path
import tempfile
from types import SimpleNamespace
import unittest
from unittest import mock

import test_relay_open_audits as f
import compact_audit_worker as worker
from horizon_core_rpc import CoreRpcError, CoreRpcUnavailable
from light_ticket_cycle import LightTicketCycle
import relay_open_audits as relay
from report_commitment import canonical_bytes, seal_report


class Recovery(unittest.TestCase):
    def setUp(self):
        stack = ExitStack()
        self.addCleanup(stack.close)
        for mod in (f.open_gold_audits, f.gold_audit_proof, relay, worker):
            stack.enter_context(mock.patch.object(mod, "rules_for", f.self_rules))
        self.root = Path(stack.enter_context(tempfile.TemporaryDirectory()))
        self.core = f.FakeCore()
        self.report = f.report()
        self.service, self.opening, self.answer, self.receipt = f.node(
            self.core, f.OWNER, f.HeightGateway, challenger=f.FakeChallenger(), handoff=True)
        self.addCleanup(self.service.stop)
        self.open = f.open_audit(self.report, f.BEACON, f.CHALLENGER, f.sign, f.FakeCountProof(), nonce="01" * 32)
        self.data = self.opening.encode(f.CHAIN, self.open)
        self.relay_receipt = self.receipt.encode(f.CHAIN, f.REQUEST, 7, "ab" * 200)
        self.client = SimpleNamespace(genesis=f.CHAIN)
        self.notes = []

    def miner(self):
        cycle = LightTicketCycle(self.client, actor="miner", actor_script=f.OWNER,
                                 sign=lambda msg: f.sign(f.OWNER, msg), state=self.root)
        return worker.CompactAuditHandoff(cycle, f.run_jobs, f.verify, self.notes.append)

    def saved(self):
        fixtures = Path(__file__).parent / "fixtures/network"
        work = json.loads((fixtures / "issued-work.json").read_bytes())
        work.update(genesis=f.CHAIN, request_id=f.REQUEST, work_id=f.REQUEST)
        computed = json.loads((fixtures / "computed-report.json").read_bytes())
        sealed = seal_report(computed, work, nonce="11" * 32)
        state = dict(genesis=f.CHAIN, owner=f.OWNER, request=f.REQUEST, range=7, round=0,
                     count_root=self.report.count_root, scientific_root=self.report.scientific_root,
                     ticket=work["ticket"], assigned_ticket=self.report.assigned_ticket,
                     report_root=sealed["report_root"], staged_parent=f.HEAD,
                     early_proof=dict(blind="01" * 32, count_root=self.report.count_root))
        self.path = worker.compact_report_path(self.root, f.REQUEST)
        self.path.parent.mkdir(parents=True, exist_ok=True)
        self.path.write_bytes(canonical_bytes(state) + b"\n")
        self.detail = self.root / "tickets" / work["ticket"] / "network-report.json"
        self.detail.parent.mkdir(parents=True, exist_ok=True)
        self.detail.write_bytes(canonical_bytes(sealed) + b"\n")
        return state

    def test_recent_payment_keeps_files_and_consults_the_current_draw(self):
        state = self.saved()
        before = self.path.read_bytes(), self.detail.read_bytes()
        miner = self.miner()
        replies = [dict(confirmed_report=dict(height=108)), dict(inclusion=dict(settlement=dict(height=108)))]
        for paid in replies:
            self.client.observe_compact_report = lambda head, *a, **k: dict(head_hash=head, head_height=112, **paid)
            self.assertEqual(list(miner._inspect(f.HEAD, rebind=False)), [])
            sent = []
            miner._open_audit_exchange = lambda head, op, body: sent.append(body["reports"]) or {}
            miner.open_audit_round(f.HEAD)
            # A local settlement observation is not permission to hide
            # this record from the current draw. The full M5 scan lets
            # every other report through on this round as well.
            self.assertEqual(sent, [[relay.report_wire(self.report)]])
            self.assertNotIn(f.REQUEST, miner._open_marks)
            kept = json.loads(self.path.read_bytes())
            self.assertEqual(kept.pop("retained_payment"), dict(settlement_block=None, first_seen_height=112))
            self.assertGreater(kept.pop("pending_since_ms"), 0)
            self.assertEqual(kept, state)
            self.assertEqual(self.detail.read_bytes(), before[1])
            miner.open_audit_round("ef" * 32)
            self.assertEqual(sent[-1][0]["request"], f.REQUEST)
            self.path.write_bytes(canonical_bytes(dict(state, count_root="ab"*32)))
            miner.open_audit_round(f.HEAD)
            self.assertEqual(sent[-1][0]["count_root"], "ab"*32)
            self.path.write_bytes(before[0])
            self.client.observe_compact_report = lambda *a, **k: dict(head_hash=f.HEAD, head_height=112)
            list(miner._inspect(f.HEAD, rebind=False))
            miner.open_audit_round(f.HEAD)
            self.assertEqual(sent[-1][0]["request"], f.REQUEST)

    def test_hashless_canonical_payment_reaches_retirement_after_a_fresh_window(self):
        state = self.saved()
        head_height = 112
        self.client.observe_compact_report = lambda head, *a, **k: dict(
            head_hash=head, head_height=head_height, confirmed_report=dict(height=108))
        miner = self.miner()
        self.assertEqual(list(miner._inspect(f.HEAD, rebind=False)), [])
        kept = self.path.read_bytes()

        head_height += worker.OPEN_SETTLED_KEEP_DEPTH - 1
        self.assertEqual(list(miner._inspect("e1" * 32, rebind=False)), [])
        self.assertEqual(self.path.read_bytes(), kept)
        head_height += 1
        miner = self.miner()
        self.assertEqual(list(miner._inspect("e2" * 32, rebind=False)), [])
        self.assertEqual(self.path.read_bytes(), kept)

        head_height += worker.OPEN_SETTLED_KEEP_DEPTH - 1
        self.assertEqual(list(miner._inspect("e3" * 32, rebind=False)), [])
        self.assertTrue(self.path.is_file())
        head_height += 1
        self.assertEqual(list(miner._inspect("e4" * 32, rebind=False)), [])
        self.assertFalse(self.path.exists())
        self.assertEqual(json.loads(self.path.with_suffix(".json.settled").read_bytes()), state)

    def test_explicit_new_payment_resets_older_unidentified_depth(self):
        self.saved()
        first_seen = 112
        confirmed = dict(block="d0" * 32, height=108)
        observation = dict(head_height=first_seen, confirmed_report=confirmed)
        self.client.observe_compact_report = lambda head, *a, **k: dict(observation, head_hash=head)
        miner = self.miner()
        write = self.enterContext(mock.patch.object(worker, "atomic_bytes", wraps=worker.atomic_bytes))
        self.assertEqual(list(miner._inspect(f.HEAD, rebind=False)), [])

        paid_at = first_seen + 2
        observation = dict(head_height=paid_at, inclusion=dict(settlement=dict(block="d1" * 32, height=paid_at)))
        self.assertEqual(list(miner._inspect("e1" * 32, rebind=False)), [])

        # A relay that only sees the carrier cannot reapply the earlier depth to this payment.
        observation = dict(head_height=first_seen + worker.OPEN_SETTLED_KEEP_DEPTH, confirmed_report=confirmed)
        self.assertEqual(list(miner._inspect("e2" * 32, rebind=False)), [])
        self.assertTrue(self.path.is_file())
        write.assert_called_once()
        self.assertEqual(write.call_args.args[0], self.path)

    def test_retained_inclusion_is_not_a_current_receipt(self):
        self.saved()
        miner = self.miner()
        self.client.observe_compact_report = lambda *a, **k: dict(
            head_hash=f.HEAD, head_height=108 + worker.OPEN_SETTLED_KEEP_DEPTH)
        old = dict(head=f.HEAD, inclusion=dict(block=f.HEAD, seed=dict(block=f.BEACON),
                                               settlement=dict(block="d1" * 32, height=108)))
        with mock.patch.object(miner, "_retained_inclusion", return_value=old) as cached:
            list(miner._inspect(f.HEAD, rebind=True))
            cached.assert_called()
        self.assertTrue(self.path.is_file(), "A stale local settlement cannot retire the report")
        with mock.patch.object(miner, "_open_audit_exchange", return_value={}) as ask:
            miner.open_audit_round(f.HEAD)
            self.assertEqual(ask.call_args.args[2]["reports"][0]["request"], f.REQUEST)

    def test_missing_height_and_other_tip_cannot_filter_a_report(self):
        self.saved()
        miner = self.miner()
        for row in (dict(head_hash=f.HEAD), dict(head_height=112, head_hash="ef"*32)):
            self.client.observe_compact_report = lambda *a, **k: dict(confirmed_report={}, **row)
            list(miner._inspect(f.HEAD, rebind=False))
            with mock.patch.object(miner, "_open_audit_exchange", return_value={}) as ask:
                miner.open_audit_round(f.HEAD)
                self.assertEqual(ask.call_args.args[2]["reports"][0]["request"], f.REQUEST)

    def test_solo_job_comes_from_the_first_exchange_of_the_next_round(self):
        self.saved()
        self.core.solo = self.core.bootstrap = True
        miner = self.miner()
        calls = []
        def exchange(head, op, body):
            calls.append((head, op, len(body.get("reports", []))))
            if op == "open":
                return self.service.miner_open(f.OWNER, body["opening"])
            return self.service.miner_work(f.OWNER, body["reports"])
        miner._open_audit_exchange = exchange
        with mock.patch.object(worker.EarlyGoldCountProof, "create", return_value=f.FakeCountProof()):
            self.assertEqual(miner.open_audit_round(f.HEAD), ())
            self.assertEqual(calls, [(f.HEAD, "work", 1), (f.HEAD, "open", 0)])
            self.assertIn(f.REQUEST, self.service.openings)
            jobs = miner.open_audit_round(f.HEAD)
        self.assertEqual(calls, [(f.HEAD, "work", 1), (f.HEAD, "open", 0), (f.HEAD, "work", 1)])
        self.assertEqual([j.opening.subject for j in jobs], [f.REQUEST])
        self.assertFalse(self.service.answers)
        self.assertFalse(self.service.receipt_pieces)

    def test_followup_requires_new_ack_and_never_grants_solo_by_itself(self):
        self.saved()
        for ack, expected in (({}, False), (dict(opened=True, request=f.REQUEST2), False),
                              (dict(opened=False, request=f.REQUEST), False),
                              (dict(opened=True, request=f.REQUEST), True)):
            self.notes.clear()
            miner = self.miner()
            rows = [dict(challenger=f.CHALLENGER, open=[dict(request=f.REQUEST, beacon=f.BEACON)]),
                    ack, dict(answer=[dict(opening=self.open.to_wire(), work={})])]
            with mock.patch.object(worker.EarlyGoldCountProof, "create", return_value=f.FakeCountProof()), \
                    mock.patch.object(miner, "_open_audit_exchange", side_effect=rows) as ask:
                self.assertEqual(miner.open_audit_round(f.HEAD), ())
                self.assertEqual(ask.call_count, 2)
                self.assertEqual(self.notes.count("Gold audit opened at its beacon"), int(expected))
                self.assertEqual(miner._open_marks.get(f.REQUEST), "opened" if expected else None)
                # The next draw must explicitly authorize solo work.
                self.assertEqual(miner.open_audit_round(f.HEAD), ())
                self.assertEqual(ask.call_count, 3)
        self.assertTrue(self.path.is_file())

    def test_science_and_proof_survive_cleanup_and_restart(self):
        state = self.saved()
        before = self.detail.read_bytes()
        settled_at = 2
        head_height = settled_at + worker.OPEN_SETTLED_KEEP_DEPTH - 1
        block = "d1" * 32
        miner = self.miner()
        self.client.observe_compact_report = lambda head, *a, **k: dict(
            head_hash=head, head_height=head_height,
            inclusion=dict(settlement=dict(block=block, height=settled_at)))
        self.assertEqual(list(miner._inspect(f.HEAD, rebind=False)), [])
        kept = self.path.read_bytes()
        self.assertEqual(json.loads(kept)["retained_payment"],
                         dict(settlement_block=block, first_seen_height=head_height))

        miner = self.miner()
        head_height -= 1
        self.assertEqual(list(miner._inspect("d2" * 32, rebind=False)), [])
        self.assertEqual(self.path.read_bytes(), kept)
        head_height = settled_at + worker.OPEN_SETTLED_KEEP_DEPTH
        self.assertEqual(list(miner._inspect("d3" * 32, rebind=False)), [])
        self.assertFalse(self.path.exists())
        self.assertTrue(self.detail.is_file(), "Number Lens lost its sealed report")
        self.assertEqual(self.detail.read_bytes(), before)
        self.assertEqual(json.loads(self.path.with_name(self.path.name + ".settled").read_bytes()), state)
        self.core.mine(beacon="cc" * 32)
        restarted = self.miner()
        def exchange(head, action, body):
            if action == "work":
                return self.service.miner_work(f.OWNER, body["reports"])
            return self.service.miner_open(f.OWNER, body["opening"])
        restarted._open_audit_exchange = exchange
        with mock.patch.object(worker.EarlyGoldCountProof, "create", return_value=f.FakeCountProof()) as proof:
            restarted.open_audit_round(self.core.head)
            self.assertEqual(proof.call_args.kwargs["retained"], state["early_proof"])
        self.assertEqual(self.service.openings[f.REQUEST][0].beacon, self.core.beacon)
        self.assertFalse(self.path.exists(), "re-opening never republishes a ticket")

    def test_write_failure_does_not_retire(self):
        self.saved()
        miner = self.miner()
        miner._open_audit_exchange = lambda *a: dict(settled=[f.REQUEST])
        with mock.patch.object(worker, "atomic_bytes", side_effect=OSError("busy")):
            miner.open_audit_round(f.HEAD)
        self.assertNotEqual(miner._open_marks.get(f.REQUEST), "settled")
        self.assertIn(f.REQUEST, miner._open_audit_reports())
        miner.open_audit_round(f.HEAD)
        self.assertFalse(self.path.exists())

    def test_concurrent_republication_is_still_eligible(self):
        state = self.saved()
        miner = self.miner()
        def changed(*args):
            self.path.write_bytes(canonical_bytes(dict(state, staged_parent="77" * 32)))
            return dict(settled=[f.REQUEST])
        miner._open_audit_exchange = changed
        miner.open_audit_round(f.HEAD)
        self.assertIn(f.REQUEST, miner._open_audit_reports())

    def test_missing_height_never_proves_depth(self):
        self.core.mine(audited=7)
        with mock.patch.object(self.service, "_height", return_value=None):
            work = self.service.miner_work(f.OWNER, [relay.report_wire(self.report)])
        self.assertEqual(work["settled"], [])

    def settled_then_orphaned(self):
        self.opening.deliver(self.data)
        self.core.mine(audited=7)
        self.service.step()
        for _ in range(relay.SETTLE_DEPTH):
            self.core.mine()
        self.service.step()
        self.assertIn(f.REQUEST, self.service.settled)
        self.assertEqual(self.opening.verify(self.data), f.STALE)
        self.core.audited.clear()
        self.core.mine()

    def test_opening_reaccepted_only_after_reorg(self):
        self.settled_then_orphaned()
        self.assertIs(self.opening.verify(self.data), True)
        self.opening.deliver(self.data)
        self.assertEqual(len(self.service.miner_work(f.OWNER, [])["answer"]), 0)
        self.core.solo = self.core.bootstrap = True
        self.core.mine()
        self.assertEqual(len(self.service.miner_work(f.OWNER, [])["answer"]), 1)

    def test_receipt_reaccepted_only_after_reorg(self):
        self.settled_then_orphaned()
        self.assertIs(self.receipt.verify(self.relay_receipt), True)
        self.receipt.deliver(self.relay_receipt)
        self.assertEqual(self.service.collect(), "ab" * 200)
        self.core.mine(audited=7)
        self.assertIsNone(self.service.collect())

    def test_other_branch_member_waits_without_strike(self):
        with mock.patch.object(self.service, "draw_of", side_effect=CoreRpcError(
                -25, "The report's block is not on this branch")):
            self.assertIsNone(self.opening.verify(self.data))

    def test_transient_draw_does_not_hide_the_next_ticket(self):
        call = self.core.call
        failed = []
        def read(method, args):
            if method == "getpgngoldauditdraw" and args[0] == 7 and not failed:
                failed.append(1)
                raise CoreRpcUnavailable(503)
            return call(method, args)
        self.core.call = read
        batch = [relay.report_wire(r) for r in (self.report, f.report(f.REQUEST2, 9))]
        def requests():
            try:
                work = self.service.miner_work(f.OWNER, batch)
            except CoreRpcUnavailable:
                self.fail("one unavailable draw aborted all tickets")
            return [r["request"] for r in work["open"]]
        self.assertEqual(requests(), [f.REQUEST2])
        self.assertEqual(requests(), [f.REQUEST, f.REQUEST2])

    def test_unavailable_preview_holds_receipt_without_blocking_next(self):
        self.receipt.deliver(self.relay_receipt)
        self.receipt.deliver(self.receipt.encode(f.CHAIN, f.REQUEST2, 9, "cd" * 200))
        call = self.core.call
        def read(method, args):
            if method == "pgnpreviewearlyaudit" and args[-1] == "ab" * 200:
                raise TimeoutError("busy")
            return call(method, args)
        with mock.patch.object(self.core, "call", read):
            try:
                self.assertEqual(self.service.collect(), "cd" * 200)
            except TimeoutError:
                self.fail("one unavailable preview aborted collection")
        self.assertIn("ab" * 200, self.service.collect())

    def test_head_moves_while_collecting_receipts(self):
        self.receipt.deliver(self.relay_receipt)
        self.receipt.deliver(self.receipt.encode(f.CHAIN, f.REQUEST2, 9, "cd" * 200))
        call = self.core.call
        def reorg(method, args):
            result = call(method, args)
            if method == "pgnpreviewearlyaudit" and args[-1] == "ab" * 200:
                self.core.mine(audited=7)
            return result
        with mock.patch.object(self.core, "call", reorg):
            self.assertIsNone(self.service.collect())
        self.assertEqual(self.service.collect(), "cd" * 200)
        self.core.audited.clear()
        self.core.mine()
        self.assertIn("ab" * 200, self.service.collect())

    def test_receipt_delivered_or_replaced_during_preview_waits(self):
        self.receipt.deliver(self.relay_receipt)
        call = self.core.call
        def replace(method, args):
            result = call(method, args)
            if method == "pgnpreviewearlyaudit":
                self.service._drop_receipt(f.REQUEST)
                self.receipt.deliver(self.receipt.encode(f.CHAIN, f.REQUEST, 7, "ef" * 200))
                self.receipt.deliver(self.receipt.encode(f.CHAIN, f.REQUEST2, 9, "cd" * 200))
            return result
        with mock.patch.object(self.core, "call", replace):
            self.assertIsNone(self.service.collect())
        replay = self.service.collect()
        self.assertIn("cd" * 200, replay)
        self.assertIn("ef" * 200, replay)
        self.assertNotIn("ab" * 200, replay)

    def test_owner_absent_after_opening_two_to_four_miners(self):
        # The owner sends no answer. A peer can still compute both slots when
        # Core explicitly permits solo, including a network with two miners.
        for n in (2, 3, 4):
            self.core.bootstrap = self.core.solo = True
            self.core.mine()
            peers = []
            for actor in (f.AUDITOR, f.OTHER, f.OUTSIDER)[:n - 1]:
                service, opening, _, _ = f.node(self.core, actor, f.HeightGateway, handoff=True)
                self.addCleanup(service.stop)
                self.assertIs(opening.verify(self.data), True)
                opening.deliver(self.data)
                peers.append(service)
            peer = peers[0]
            responses = f.worker(f.AUDITOR)(self.open.audit, peer.miner_work(f.AUDITOR, [])["answer"][0]["work"])
            self.assertEqual([a["slot"] for a in responses], [0, 1])
            peer.miner_answers(f.AUDITOR, f.REQUEST,
                               [{k: a[k] for k in ("slot", "counts", "signature")} for a in responses])
            peer.step()
            self.assertEqual(peer.collect(), "ab" * 200)
            for other in peers[1:]:
                kind = relay.ReceiptKind(other)
                data = relay.ReceiptKind(peer).pieces()[0]
                self.assertIs(kind.verify(data), True)
                kind.deliver(data)
                self.assertEqual(other.collect(), "ab" * 200)

    def test_partial_draw_is_retried_at_this_head(self):
        with mock.patch.object(self.core, "call", return_value={"audited": True}):
            self.assertIsNone(self.service.draw(7))
        self.assertIs(self.service.draw(7)["audited"], False)

    def test_late_answer_cannot_fill_slot_after_beacon_moved(self):
        self.opening.deliver(self.data)
        old_answers = f.open_gold_audits.answer(self.open, f.AUDITOR, lambda i: f.COUNTS[i], f.sign)
        late = self.answer.encode(f.CHAIN, self.open, f.AUDITOR, old_answers)
        self.assertIs(self.answer.verify(late), True)
        self.core.mine(beacon="bd" * 32)
        fresh = f.open_audit(self.report, self.core.beacon, f.CHALLENGER, f.sign, f.FakeCountProof(), nonce="02" * 32)
        current = self.opening.encode(f.CHAIN, fresh)
        self.assertIs(self.opening.verify(current), True)
        self.opening.deliver(current)
        self.answer.deliver(late)
        self.assertEqual(self.answer.pieces(), [])

    def test_second_job_survives_temporary_open_refusal(self):
        self.saved()
        miner = self.miner()
        reply = dict(challenger=f.CHALLENGER, open=[dict(request=f.REQUEST, beacon=f.BEACON)],
                     answer=[dict(opening=self.open.to_wire(), work={"solo": True})])
        miner._open_audit_exchange = lambda *a: reply
        with mock.patch.object(miner, "_open_own_gold", side_effect=worker.WorkServiceUnavailable("busy")):
            jobs = miner.open_audit_round(f.HEAD)
        self.assertEqual(len(jobs), 1)
