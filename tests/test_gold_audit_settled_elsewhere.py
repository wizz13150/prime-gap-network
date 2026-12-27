"""A retained Gold report whose ticket was settled for its next holder must not loop.

7 December: a ticket whose hour had passed went back to the pool under the same request and
another miner finished it. The chain confirmed that request for the other miner, and the first
miner's audit worker asked the gateway about its own copy every 2 s at each head, forever
("Gold audit confirmation differs. Retained report waiting for retry.", 921 times in 4.5 h).
"""
import json
import sys
import tempfile
import unittest
from pathlib import Path
from threading import Lock
from types import SimpleNamespace
from unittest import mock

ROOT = Path(__file__).resolve().parents[1]
for path in ("src/engine/gold", "src/engine/runtime_host",
             "src/engine/cpu_auditor/shared_service", "src/protocol"):
    sys.path.insert(0, str(ROOT / path))

import compact_audit_worker as worker_module
from compact_audit_worker import (OPEN_SETTLED_KEEP_DEPTH, SUPERSEDED_ARCHIVE_DEPTH, CompactAuditHandoff,
                                  compact_report_path)
from compact_gold_batches import CompactGoldBatches
from gold_audit_proof import GoldReport
from light_work_client import (LightWorkClient, WorkConfirmedForAnotherMiner, WorkConfirmedOtherReport,
                               WorkConfirmedReportMismatch, WorkConnectionError, WorkServiceUnavailable)
from report_commitment import canonical_bytes

GENESIS = "7f" * 32
OWNER = "0014" + "7a" * 20
NEXT_HOLDER = "0014" + "46" * 20
HEAD, NEXT_HEAD, HEAD_HEIGHT = "a1" * 32, "a2" * 32, 168
SETTLED, PENDING = "51" * 32, "52" * 32
ANCHOR = "4b" * 32
LOOP = "Gold audit confirmation differs. Retained report waiting for retry."
SET_ASIDE = "Gold ticket settled for its next holder. Local report set aside."
OTHER = "Gold ticket settled with another report of this miner. Local copy set aside."


def state_of(request, round_index):
    opening = dict(anchor=ANCHOR, challenger="0014" + "4c" * 20, nonce="0e" * 32, report="0f" * 32)
    return dict(genesis=GENESIS, request=request, ticket="6" + request[1:], owner=OWNER, anchor="aa" * 32,
                range=400 + round_index, round=round_index, count_root="c" + request[1:],
                scientific_root="d" + request[1:], report_root="e" + request[1:], staged_parent=ANCHOR,
                early_pledge=dict(anchor=ANCHOR, challenger=opening["challenger"], seal="5e" * 32, pledge="AA=="),
                early_opening=opening)


def report_of(state):
    return GoldReport(state["genesis"], state["request"], state["range"], state["round"], state["owner"],
                      state["count_root"], state["scientific_root"])


def settled_for(holder, height, **changes):
    """A Core confirmation of an early Gold report, carried at `height`."""
    block = "b%d" % (height % 10) + "b" * 62
    return dict(dict(miner_script=holder, report_root="ee" * 32, details_root="ef" * 32, block=block,
                     height=height, commitment_block=block, commitment_height=height,
                     challenge_anchor="99" * 32), **changes)


class GatewayAnswers:
    """Stands in for the relay: one exact answer per request, and a record of every question."""

    def __init__(self):
        self.confirmed, self.asked, self.head_height = {}, [], HEAD_HEIGHT

    def __call__(self, method, route, schema, payload):
        self.asked.append((payload["head_hash"], payload["request_id"]))
        return dict(ready=True, head_hash=payload["head_hash"], head_height=self.head_height,
                    request_id=payload["request_id"], inclusion=None, staged_here=True,
                    confirmed_report=self.confirmed.get(payload["request_id"]))


class ClientNamesTheNextHolder(unittest.TestCase):
    def setUp(self):
        self.client = LightWorkClient.__new__(LightWorkClient)
        self.client.genesis = GENESIS
        self.gateway = GatewayAnswers()
        self.client._exchange = self.gateway

    def test_well_formed_confirmation_for_another_miner(self):
        row = settled_for(NEXT_HOLDER, HEAD_HEIGHT - 1)
        self.gateway.confirmed[SETTLED] = row
        with self.assertRaises(WorkConfirmedForAnotherMiner) as caught:
            self.client.settled_compact_report(HEAD, SETTLED, OWNER)
        self.assertIsInstance(caught.exception, WorkConfirmedReportMismatch)  # existing callers unchanged
        self.assertEqual((caught.exception.confirmed, caught.exception.head_height), (row, HEAD_HEIGHT))
        report = report_of(state_of(SETTLED, 1))
        with self.assertRaises(WorkConfirmedForAnotherMiner):
            self.client.observe_compact_report(HEAD, report, early_anchor=ANCHOR)
        # The next holder's own view of the same confirmation is still a plain success.
        self.assertEqual(self.client.settled_compact_report(HEAD, SETTLED, NEXT_HOLDER), row)

    def test_malformed_confirmation_is_never_taken_for_another_miner(self):
        malformed = (settled_for(NEXT_HOLDER, 160, challenge_anchor=None, commitment_height=160),  # too early
                     settled_for(NEXT_HOLDER, HEAD_HEIGHT + 1),                                     # future block
                     settled_for(NEXT_HOLDER, 160, block="not a block"),
                     settled_for("not a script", 160))
        for row in malformed:
            with self.subTest(row=row):
                self.gateway.confirmed[SETTLED] = {key: value for key, value in row.items() if value is not None}
                with self.assertRaises(WorkConfirmedReportMismatch) as caught:
                    self.client.settled_compact_report(HEAD, SETTLED, OWNER)
                self.assertNotIsInstance(caught.exception, WorkConfirmedForAnotherMiner)


class WorkerSetsTheCopyAside(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name)
        (self.root / "compact-audits").mkdir()
        self.states = {}
        for index, request in enumerate((SETTLED, PENDING)):
            self.states[request] = state_of(request, index + 1)
            compact_report_path(self.root, request).write_bytes(canonical_bytes(self.states[request]) + b"\n")
        client = LightWorkClient.__new__(LightWorkClient)
        client.genesis = GENESIS
        self.gateway = GatewayAnswers()
        client._exchange = self.gateway
        self.messages = []
        self.cycle = SimpleNamespace(client=client, outbox=SimpleNamespace(root=self.root), script=OWNER,
                                     _report_state_lock=Lock())
        self.restart()
        self.clock = [1000.0]
        patcher = mock.patch.object(worker_module, "monotonic", lambda: self.clock[0])
        patcher.start()
        self.addCleanup(patcher.stop)

    def restart(self):
        self.handoff = CompactAuditHandoff(self.cycle, None, None, self.messages.append)

    def beta_open_payment(self):
        state = dict(self.states[SETTLED], early_proof={"blind": "00" * 32,
                                                       "count_root": self.states[SETTLED]["count_root"]})
        path = compact_report_path(self.root, SETTLED)
        path.write_bytes(canonical_bytes(state) + b"\n")
        report = report_of(state)
        paid = settled_for(OWNER, HEAD_HEIGHT - 1, challenge_anchor=ANCHOR,
                           report_root=report.identity[::-1].hex(), details_root=report.scientific_root)
        self.enterContext(mock.patch.object(worker_module, "rules_for", return_value=SimpleNamespace(open_audits=True)))
        return path, state, paid

    def scan(self, head, seconds, step=0.5):
        """Look at the retained reports as often as the miner does, for `seconds` of its clock."""
        planned = []
        end = self.clock[0] + seconds
        while self.clock[0] < end:
            planned.append([row[2].request for row in self.handoff._inspect(head, rebind=False)])
            self.clock[0] += step
        return planned

    def questions(self, request, head=None):
        return sum(1 for asked_head, asked in self.gateway.asked if asked == request and head in (None, asked_head))

    def test_settled_elsewhere_stops_the_loop_and_keeps_the_pending_gold(self):
        self.gateway.confirmed[SETTLED] = settled_for(NEXT_HOLDER, HEAD_HEIGHT - 1)
        planned = self.scan(HEAD, 120)
        self.assertNotIn(LOOP, self.messages)
        self.assertEqual(self.messages, [SET_ASIDE])
        self.assertEqual(self.questions(SETTLED), 2)  # one look and one settlement check at this head
        # The pending Gold of the same miner is still offered for its audits at every pass.
        self.assertTrue(planned and all(row == [PENDING] for row in planned))
        # A shallow confirmation can still be reorganized: the copy stays, and a new block looks again once.
        self.assertTrue(compact_report_path(self.root, SETTLED).is_file())
        self.scan(NEXT_HEAD, 60)
        self.assertEqual(self.questions(SETTLED, NEXT_HEAD), 2)
        self.assertEqual(self.messages, [SET_ASIDE])

    def test_deep_confirmation_leaves_the_active_folder_without_losing_the_report(self):
        self.gateway.confirmed[SETTLED] = settled_for(NEXT_HOLDER, HEAD_HEIGHT - SUPERSEDED_ARCHIVE_DEPTH)
        planned = self.scan(HEAD, 10)
        active = compact_report_path(self.root, SETTLED)
        archived = list(active.parent.glob(active.name + ".superseded-*"))
        self.assertFalse(active.exists())
        self.assertEqual(len(archived), 1)
        self.assertEqual(json.loads(archived[0].read_bytes()), self.states[SETTLED])
        self.assertEqual([path.name for path in active.parent.glob("*.json")], [f"{PENDING}.json"])
        self.assertTrue(all(row == [PENDING] for row in planned))
        self.scan(NEXT_HEAD, 30)
        self.assertEqual(self.questions(SETTLED, NEXT_HEAD), 0)

    def test_disagreeing_confirmation_waits_longer_each_time(self):
        # Not a well-formed confirmation for anybody: the report is kept and retried, with a bounded wait.
        self.gateway.confirmed[SETTLED] = settled_for(OWNER, HEAD_HEIGHT - 1, challenge_anchor=None)
        del self.gateway.confirmed[SETTLED]["challenge_anchor"]
        planned = self.scan(HEAD, 600)
        looks = self.questions(SETTLED, HEAD) // 2
        self.assertLessEqual(looks, 9)  # 2, 4, 8 ... s instead of every 2 s (300 looks)
        self.assertEqual(self.messages.count(LOOP), looks)
        self.assertTrue(compact_report_path(self.root, SETTLED).is_file())
        self.assertTrue(all(row == [PENDING] for row in planned))
        before = len(self.gateway.asked)
        self.scan(NEXT_HEAD, 1)
        self.assertEqual(self.questions(SETTLED, NEXT_HEAD), 2)  # a new block is checked at once
        self.assertGreater(len(self.gateway.asked), before)

    def test_a_confirmation_that_settles_clears_the_wait(self):
        self.gateway.confirmed[SETTLED] = settled_for(OWNER, HEAD_HEIGHT - 1, challenge_anchor=None)
        del self.gateway.confirmed[SETTLED]["challenge_anchor"]
        self.scan(HEAD, 10)
        self.assertIn(SETTLED, self.handoff._confirmation_retries)
        del self.gateway.confirmed[SETTLED]
        self.scan(NEXT_HEAD, 1)
        self.assertNotIn(SETTLED, self.handoff._confirmation_retries)
        self.assertTrue(compact_report_path(self.root, SETTLED).is_file())

    def test_an_open_audit_gold_keeps_its_record_until_its_settlement_is_deep(self):
        # 10 December, bench 19: the audit of a Gold was settled on a branch that then lost a reorganisation. Its
        # miner had deleted its record and its full calculation at the settling block, so it could never open the
        # audit again on the branch that won. On a chain with open audits both stay until the settlement is deep.
        state = dict(self.states[SETTLED], early_proof={"blind": "00" * 32, "count_root": self.states[SETTLED]["count_root"]})
        path = compact_report_path(self.root, SETTLED)
        path.write_bytes(canonical_bytes(state) + b"\n")
        report = report_of(state)
        confirmed = settled_for(OWNER, HEAD_HEIGHT - 1, challenge_anchor=ANCHOR,
                                report_root=report.identity[::-1].hex(), details_root=report.scientific_root)
        open_rules = SimpleNamespace(open_audits=True)
        with mock.patch.object(worker_module, "rules_for", lambda genesis: open_rules):
            self.gateway.confirmed[SETTLED] = confirmed
            self.scan(HEAD, 1)
            self.assertTrue(path.is_file(), "settled at the head: kept")
            self.gateway.head_height += OPEN_SETTLED_KEEP_DEPTH - 1
            self.scan(NEXT_HEAD, 1)
            self.assertTrue(path.is_file(), "still shallow: kept")
            # A reorganisation: on the branch that wins, the audit is not settled. The count starts again.
            del self.gateway.confirmed[SETTLED]
            self.scan("a3" * 32, 1)
            self.gateway.confirmed[SETTLED] = confirmed
            self.gateway.head_height += 1
            self.scan("a4" * 32, 1)
            self.assertTrue(path.is_file(), "settled again on the new branch: counted from there")
            self.gateway.head_height += OPEN_SETTLED_KEEP_DEPTH
            self.scan("a5" * 32, 1)
            self.assertFalse(path.exists(), "deep enough: cleared as before")
        # Without open audits nothing changes: a settled record is cleared at once.
        path.write_bytes(canonical_bytes(state) + b"\n")
        self.scan("a6" * 32, 1)
        self.assertFalse(path.exists())

    def test_the_settling_block_height_counts_when_the_node_gives_it(self):
        state = dict(self.states[PENDING], early_proof={"blind": "00" * 32})
        with mock.patch.object(worker_module, "rules_for", lambda genesis: SimpleNamespace(open_audits=True)):
            def recent(head_height, settled_at):
                return self.handoff._settlement_retention(state, dict(head_height=head_height),
                    dict(settlement=dict(block="b1" * 32, height=settled_at)))[1]
            self.assertTrue(recent(100, 100 - OPEN_SETTLED_KEEP_DEPTH + 1))
            self.assertFalse(recent(100, 100 - OPEN_SETTLED_KEEP_DEPTH))
            self.assertTrue(self.handoff._settlement_retention(state, {}, None)[1], "no height: kept")
            self.assertFalse(self.handoff._settlement_retention(dict(state, early_proof=None),
                                                                dict(head_height=100), None)[1],
                             "a report without an open audit proof is cleared as before")

    def test_same_carrier_after_offline_reorg_cannot_resume_payment_depth(self):
        path, original, paid = self.beta_open_payment()
        self.assertNotIn("retained_payment", json.loads(path.read_bytes()))
        batches = CompactGoldBatches.__new__(CompactGoldBatches)
        batches.gateway = SimpleNamespace(genesis=GENESIS, _call=mock.Mock())

        def confirmation(head, height):
            audit = dict(request_id=SETTLED, audited=True, details_root=paid["details_root"],
                         report_kind="gold", settlement_block=head,
                         jobs=[dict(slot=slot, state="passed", passed_height=height) for slot in (0, 1)])
            batches.gateway._call.return_value = dict(state=dict(bestblockhash=head),
                                                      reports=[dict(paid, request_id=SETTLED)], audits=[audit])
            return batches._confirmed_report(head, SETTLED)

        self.gateway.confirmed[SETTLED] = confirmation(HEAD, HEAD_HEIGHT)

        self.assertEqual(self.scan(HEAD, 0.5), [[PENDING]])
        observed = json.loads(path.read_bytes())
        self.assertEqual(observed.pop("retained_payment"),
                         dict(settlement_block=None, first_seen_height=HEAD_HEIGHT))
        self.assertGreater(observed.pop("pending_since_ms"), 0)
        self.assertEqual(observed, original)

        # A reorg replaced the payment while the miner was offline, without moving the carrier.
        before = path.read_bytes()
        self.restart()
        self.gateway.head_height = HEAD_HEIGHT + OPEN_SETTLED_KEEP_DEPTH
        replacement = confirmation(NEXT_HEAD, self.gateway.head_height)
        self.assertEqual(replacement, self.gateway.confirmed[SETTLED])
        self.gateway.confirmed[SETTLED] = replacement
        self.assertEqual(self.scan(NEXT_HEAD, 0.5), [[PENDING]])
        self.assertEqual(path.read_bytes(), before, "The diagnostic marker need not be rewritten on restart")

        self.gateway.head_height += OPEN_SETTLED_KEEP_DEPTH - 1
        self.assertEqual(self.scan("a3" * 32, 0.5), [[PENDING]])
        self.assertTrue(path.is_file(), "The current worker has seen only eleven blocks since confirmation")
        self.gateway.head_height += 1
        self.assertEqual(self.scan("a4" * 32, 0.5), [[PENDING]])
        self.assertFalse(path.exists())
        self.assertEqual(json.loads(path.with_suffix(".json.settled").read_bytes()), original)

    def test_orphaned_payment_after_restart_reopens_audit_and_restarts_depth(self):
        path, original, paid = self.beta_open_payment()
        self.gateway.confirmed[SETTLED] = paid
        self.scan(HEAD, 0.5)
        waiting_since = json.loads(path.read_bytes())["pending_since_ms"]
        self.restart()

        del self.gateway.confirmed[SETTLED]
        self.gateway.head_height = HEAD_HEIGHT + OPEN_SETTLED_KEEP_DEPTH
        self.assertCountEqual(self.scan(NEXT_HEAD, 0.5)[0], [SETTLED, PENDING])
        self.assertEqual(json.loads(path.read_bytes()), dict(original, pending_since_ms=waiting_since))

        self.gateway.confirmed[SETTLED] = dict(paid, block="b2" * 32, commitment_block="b2" * 32)
        self.assertEqual(self.scan("a3" * 32, 0.5), [[PENDING]])
        self.assertEqual(json.loads(path.read_bytes())["retained_payment"],
                         dict(settlement_block=None, first_seen_height=self.gateway.head_height))

    def test_legacy_carrier_marker_is_never_used_for_payment_depth(self):
        path, original, paid = self.beta_open_payment()
        legacy = dict(original, pending_since_ms=1000,
                      retained_payment=dict(block=paid["block"], first_seen_height=HEAD_HEIGHT))
        path.write_bytes(canonical_bytes(legacy) + b"\n")
        self.restart()

        self.gateway.head_height = HEAD_HEIGHT + OPEN_SETTLED_KEEP_DEPTH
        self.gateway.confirmed[SETTLED] = paid
        self.assertEqual(self.scan(NEXT_HEAD, 0.5), [[PENDING]])
        self.assertTrue(path.is_file(), "The stored carrier does not identify the payment before the restart")
        self.assertEqual(json.loads(path.read_bytes())["retained_payment"],
                         dict(settlement_block=None, first_seen_height=self.gateway.head_height))

    def test_confirmed_competing_report_clears_the_local_payments_marker(self):
        path, original, paid = self.beta_open_payment()
        self.gateway.confirmed[SETTLED] = paid
        self.scan(HEAD, 0.5)
        waiting_since = json.loads(path.read_bytes())["pending_since_ms"]
        self.restart()

        self.gateway.confirmed[SETTLED] = settled_for(OWNER, HEAD_HEIGHT)
        self.assertEqual(self.scan(NEXT_HEAD, 0.5), [[PENDING]])
        self.assertEqual(json.loads(path.read_bytes()), dict(original, pending_since_ms=waiting_since))
        self.assertIn(OTHER, self.messages)

    def test_a_truncated_paid_report_is_kept_without_being_read_as_confirmed(self):
        path, _, paid = self.beta_open_payment()
        self.gateway.confirmed[SETTLED] = paid
        self.scan(HEAD, 0.5)
        field = b'"retained_payment":'
        prefix, found, _ = path.read_bytes().partition(field)
        self.assertEqual(found, field)
        truncated = prefix + field + b"{"
        path.write_bytes(truncated)
        self.restart()

        self.gateway.head_height = HEAD_HEIGHT + OPEN_SETTLED_KEEP_DEPTH
        self.assertEqual(self.scan(NEXT_HEAD, 0.5), [[PENDING]])
        self.assertEqual(self.questions(SETTLED, NEXT_HEAD), 0)
        self.assertEqual(path.read_bytes(), truncated)
        self.assertFalse(path.with_suffix(".json.settled").exists())

    def test_paid_report_near_size_limit_stays_readable_without_new_metadata(self):
        path, original, paid = self.beta_open_payment()
        empty_padded_report = canonical_bytes(dict(original, padding="")) + b"\n"
        padding = "x" * (16 * 1024 - len(empty_padded_report))
        legacy = canonical_bytes(dict(original, padding=padding)) + b"\n"
        path.write_bytes(legacy)
        self.gateway.confirmed[SETTLED] = paid

        self.assertEqual(self.scan(HEAD, 0.5), [[PENDING]])
        self.assertEqual(self.questions(SETTLED, HEAD), 1)
        self.assertEqual(path.read_bytes(), legacy)
        self.restart()
        del self.gateway.confirmed[SETTLED]
        self.assertCountEqual(self.scan(NEXT_HEAD, 0.5)[0], [SETTLED, PENDING])

    def test_gateway_outage_does_not_use_or_clear_the_saved_payment(self):
        path, _, paid = self.beta_open_payment()
        self.gateway.confirmed[SETTLED] = paid
        self.scan(HEAD, 0.5)
        before = path.read_bytes()
        self.restart()

        self.gateway.head_height = HEAD_HEIGHT + OPEN_SETTLED_KEEP_DEPTH
        with mock.patch.object(self.cycle.client, "_exchange", side_effect=WorkServiceUnavailable("offline")):
            with self.assertRaises(WorkServiceUnavailable):
                self.scan(NEXT_HEAD, 0.5)
        self.assertEqual(path.read_bytes(), before)
        self.assertFalse(path.with_suffix(".json.settled").exists())

        self.assertEqual(self.scan(NEXT_HEAD, 0.5), [[PENDING]])
        self.assertEqual(path.read_bytes(), before, "A fresh reply cannot identify the original payment block")
        self.gateway.head_height += OPEN_SETTLED_KEEP_DEPTH
        self.assertEqual(self.scan("a3" * 32, 0.5), [[PENDING]])
        self.assertFalse(path.exists())

    def test_another_report_of_the_same_miner_stops_the_loop(self):
        # 8 December (task VR): the chain kept another report of this same miner for the request.
        self.gateway.confirmed[SETTLED] = settled_for(OWNER, HEAD_HEIGHT - 1)
        planned = self.scan(HEAD, 120)
        self.assertNotIn(LOOP, self.messages)
        self.assertEqual(self.messages, [OTHER])
        self.assertEqual(self.questions(SETTLED, HEAD), 1)  # one look at this head, nothing more
        self.assertTrue(compact_report_path(self.root, SETTLED).is_file())  # shallow: kept for a reorg
        self.assertTrue(planned and all(row == [PENDING] for row in planned))
        self.gateway.head_height = HEAD_HEIGHT - 1 + SUPERSEDED_ARCHIVE_DEPTH
        self.scan(NEXT_HEAD, 10)
        active = compact_report_path(self.root, SETTLED)
        archived = list(active.parent.glob(active.name + ".superseded-*"))
        self.assertFalse(active.exists())
        self.assertEqual([json.loads(path.read_bytes()) for path in archived], [self.states[SETTLED]])
        self.scan("a3" * 32, 30)
        self.assertEqual(self.questions(SETTLED, "a3" * 32), 0)

    def test_long_disagreement_no_longer_restarts_at_each_block(self):
        self.gateway.confirmed[SETTLED] = settled_for(OWNER, HEAD_HEIGHT - 1, challenge_anchor=None)
        del self.gateway.confirmed[SETTLED]["challenge_anchor"]
        self.scan(HEAD, 1500)
        self.assertGreaterEqual(self.handoff._confirmation_retries[SETTLED][1], worker_module.CONFIRMATION_PATIENT_ATTEMPTS)
        before = self.questions(SETTLED)
        for index in range(20):  # 20 new blocks in 100 s: at most one more look
            self.scan("%02x" % (0xc0 + index) * 32, 5)
        self.assertLessEqual(self.questions(SETTLED) - before, 2)
        self.assertTrue(compact_report_path(self.root, SETTLED).is_file())

    def test_client_names_another_report_of_the_same_miner(self):
        report = report_of(self.states[SETTLED])
        self.gateway.confirmed[SETTLED] = settled_for(OWNER, HEAD_HEIGHT - 1)
        lwc = LightWorkClient.__new__(LightWorkClient)
        lwc.genesis, lwc._exchange = GENESIS, self.gateway
        with self.assertRaises(WorkConfirmedOtherReport) as caught:
            lwc.observe_compact_report(HEAD, report, early_anchor=ANCHOR)
        self.assertEqual(caught.exception.head_height, HEAD_HEIGHT)
        # A malformed confirmation of the same miner is never taken for a settled one.
        broken = settled_for(OWNER, HEAD_HEIGHT - 1)
        del broken["challenge_anchor"]
        self.gateway.confirmed[SETTLED] = broken
        with self.assertRaises(WorkConfirmedReportMismatch) as caught:
            lwc.observe_compact_report(HEAD, report, early_anchor=ANCHOR)
        self.assertNotIsInstance(caught.exception, WorkConfirmedOtherReport)

    def test_unrelated_gateway_error_still_surfaces(self):
        self.gateway.confirmed[SETTLED] = None
        with mock.patch.object(LightWorkClient, "observe_compact_report",
                               side_effect=WorkConnectionError("Gold report inclusion is outside the requested head")):
            with self.assertRaises(WorkConnectionError):
                list(self.handoff._inspect(HEAD, rebind=False))


if __name__ == "__main__":
    unittest.main()
