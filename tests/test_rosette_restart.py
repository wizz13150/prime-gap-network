"""Settled rosettes use the normal idle path across miner restarts (offline)."""
from dataclasses import replace
from hashlib import sha256
from unittest.mock import patch

from incident_gold_reorg import AuditFork, data, worker
from incident_gold_rosettes import RosetteFlow
from test_compact_gold_rosettes import Claim, script_of


def one_pass(miner, audit=None):
    """Run the usual prefetch loop until an audit is ready or the first idle sleep."""
    sleeps = []
    miner._sleep_until_requested = lambda *args: sleeps.append(True)
    miner.try_one = lambda *args: audit
    return miner.prepare_audits(lambda: bool(sleeps), 1)


class IdleRecovery(RosetteFlow):
    def test_ack_lost_after_commit_then_restart(self):
        self.down = False
        before = self.detail.read_bytes()

        def lose_ack(head, script):
            self.stage(head, script)
            raise worker.WorkConnectionError("ack lost")

        self.client.stage_rosette_claims = lose_ack
        self.assertEqual(one_pass(self.delivery), ())
        self.assertEqual(self.block(), self.raw)
        self.assertTrue(self.prepared.is_file())
        self.client.stage_rosette_claims = self.stage
        first = self.new_worker()
        job = object()
        self.assertEqual(one_pass(first, job), (job,))

        def unavailable(*args):
            raise worker.WorkServiceUnavailable("unreachable")

        first._open_audit_exchange = unavailable
        one_pass(first)
        first._offer_due_rosettes(lambda: True)
        self.assertEqual(self.sent, [self.raw])
        one_pass(self.new_worker())
        one_pass(self.new_worker())
        self.assertEqual(self.sent, [self.raw, self.raw])
        self.assertEqual(self.block(), self.raw)
        self.assertFalse(self.prepared.exists())
        self.assertEqual(self.detail.read_bytes(), before)
        self.rpc.confirmed.add(self.claim.gap)
        self.assertIsNone(self.block())

    def test_a_refused_proof_is_never_given_up(self):
        """Real chain, 23 Dec 2026: the proofs of ranges 375, 417, 1126 and 1158 stayed on the disk, given up for good
        after six refusals. Core takes them today."""
        limit = worker.ROSETTE_ATTEMPTS
        for _ in range(limit + 1):
            one_pass(self.new_worker())
        self.assertEqual(self.sent, [self.raw] * (limit + 1))

        def reject(head, script):
            self.sent.append(script)
            raise ValueError("unusable local proof")

        self.client.stage_rosette_claims = reject
        self.sent.clear()
        # What a miner of before wrote when it gave up: no longer read.
        self.prepared.with_name(self.prepared.name + ".attempts").write_bytes(worker.canonical_bytes(limit))
        now = [1000.0]
        with patch.object(worker, "monotonic", lambda: now[0]):
            miner = self.new_worker()
            for _ in range(limit + 4):
                one_pass(miner)
            self.assertEqual(self.sent, [self.raw] * limit, "then it waits")
            self.assertEqual(self.prepared.read_bytes(), self.raw.encode("ascii"))
            self.assertIsNone(self.block())
            self.down, self.client.stage_rosette_claims = False, self.stage
            now[0] += worker.ROSETTES_AGAIN_SECONDS + 1
            for _ in range(3):
                one_pass(miner)
        self.assertEqual(self.block(), self.raw, "offered again after an hour, without a restart")
        self.assertFalse(self.prepared.exists())

    def test_persistent_failure_leaves_the_other_proof_a_turn(self):
        other = Claim(43)
        self.rpc.claims[other.entry] = other
        path = worker.compact_report_path(self.root, other.request)
        state = worker.read_state(self.path.with_suffix(".json.settled"))
        state.update(request=other.request)
        path.with_suffix(".json.settled").write_bytes(worker.canonical_bytes(state))
        proof = path.with_suffix(".json.rosettes")
        proof.write_bytes(script_of(other).encode("ascii"))
        for _ in range(4):
            one_pass(self.new_worker())
        self.assertCountEqual(self.sent[:2], [self.raw, script_of(other)])
        self.assertEqual(self.sent, self.sent[:2] * 2)

        def selective(head, script):
            self.down = script == self.raw
            return self.stage(head, script)

        self.client.stage_rosette_claims = selective
        for _ in range(2):
            one_pass(self.new_worker())
        self.assertEqual(self.block(), script_of(other))
        self.assertTrue(self.prepared.exists())
        self.assertFalse(proof.exists())

    def test_unrelated_or_unreadable_archives_never_send_a_proof(self):
        archive = self.path.with_suffix(".json.settled")
        state = worker.read_state(archive)
        for broken in (b"{", worker.canonical_bytes(dict(state, genesis="ab" * 32)),
                       worker.canonical_bytes(dict(state, owner="ff")),
                       worker.canonical_bytes(dict(state, request="01" * 32))):
            archive.write_bytes(broken)
            self.new_worker()._offer_due_rosettes(lambda: False)
        self.assertEqual(self.sent, [])
        self.assertEqual(self.prepared.read_bytes(), self.raw.encode("ascii"))

    def test_foreign_second_claim_is_rejected_before_delivery(self):
        evidence = dict(verified=True, network_accepted=False, details_root=self.report.scientific_root,
                        segment_index=0, record_index=1, siblings=[], segment_bytes="aa", scientific_bytes="bb")
        other = replace(self.report, request="ff" * 32)
        first = worker.rosette_claim(self.report, evidence)
        second = worker.rosette_claim(other, evidence)
        self.assertLess(first[0], second[0])
        raw = worker.rosette_batch([first, second])
        self.prepared.write_bytes(raw.encode("ascii"))
        one_pass(self.new_worker())
        self.assertFalse(self.sent)
        self.assertEqual(self.prepared.read_bytes(), raw.encode("ascii"))
        local = worker.rosette_claim(self.report, dict(evidence, record_index=2))
        fixed = worker.rosette_batch([first, local])
        self.prepared.write_bytes(fixed.encode("ascii"))
        one_pass(self.new_worker())
        self.assertEqual(self.sent, [fixed])

    def test_two_generations_recover_their_own_calculation(self):
        state = worker.read_state(self.path.with_suffix(".json.settled"))
        newer = dict(state, early_proof=dict(state["early_proof"], blind="44" * 32))
        content = worker.canonical_bytes(newer) + b"\n"
        self.path.write_bytes(content)
        self.settle = True
        self.delivery.open_audit_round(self.core.head)
        self.settle = False
        suffix = "-" + sha256(content).hexdigest()[:16]
        self.assertTrue(self.path.with_suffix(".json.rosettes" + suffix).is_file())
        self.assertEqual(self.prepared.read_bytes(), self.raw.encode("ascii"))
        resumed = self.new_worker()
        seen = []

        def record(path, snapshot, report, head, detail):
            seen.append((path.suffix, snapshot))

        resumed._offer_rosettes = record
        for _ in range(2):
            one_pass(resumed)
        self.assertEqual(seen, [(".settled", state), (".settled" + suffix, newer)])


class BeforeFirstOffer(AuditFork):
    def test_previous_poll_already_prepared_the_only_surviving_proof(self):
        self.saved()
        evidence = dict(verified=True, network_accepted=False, details_root=self.report.scientific_root,
                        segment_index=0, record_index=1, siblings=[], segment_bytes="aa", scientific_bytes="bb")
        raw = worker.rosette_batch([worker.rosette_claim(self.report, evidence)])
        previous = self.path.with_suffix(".rosettes")
        previous.write_bytes(raw.encode("ascii"))
        self.detail.unlink()  # pre-aa7d142 closed between unlink and acknowledgement
        sent = []
        self.client.stage_rosette_claims = lambda head, script: sent.append(script) or True

        def restart(settled):
            miner = self.miner()
            miner.rosette_builder = self.root / "offline-helper"
            miner.cycle._ready_head = lambda: self.core.head
            miner._open_audit_exchange = lambda *args: dict(settled=settled)
            return miner

        restart([data.REQUEST]).open_audit_round(self.core.head)
        transferred = self.path.with_suffix(".json.rosettes")
        self.assertEqual(transferred.read_bytes(), raw.encode("ascii"))
        self.assertFalse(previous.exists())
        self.assertFalse(sent)
        one_pass(restart([]))
        one_pass(restart([]))
        self.assertEqual(sent, [raw])
        self.assertFalse(transferred.exists())

    def test_close_at_settlement_rebuild_from_the_sealed_generation(self):
        state = self.saved()
        # A deposited report has no legacy draw opening. Its rosettes are
        # still due when the settlement poll retires it before the next round.
        del state["early_proof"]
        state["deposit"] = "01"
        self.path.write_bytes(worker.canonical_bytes(state))
        self.client.observe_compact_report = lambda *a, **k: dict(confirmed_report=dict(height=108))
        sent = []
        self.client.stage_rosette_claims = lambda head, script: sent.append((head, script)) or True

        def restart():
            miner = self.miner()
            miner.rosette_builder = self.root / "offline-helper"
            miner.cycle._ready_head = lambda: self.core.head
            miner._open_audit_exchange = lambda *args: {}
            return miner

        def native(builder, work, computed, lower):
            return dict(verified=True, network_accepted=False, details_root=state["scientific_root"],
                        segment_index=0, record_index=int(lower) % (1 << 64),
                        siblings=[], segment_bytes="aa", scientific_bytes="bb")

        saved = self.detail.with_name("network-report-" + state["report_root"] + ".json")
        self.detail.rename(saved)
        before = saved.read_bytes()
        with patch.object(worker, "build", side_effect=native) as build:
            restart().retire_confirmed_after_publication()
            self.assertFalse(self.path.exists())
            self.assertTrue(self.path.with_suffix(".json.settled").is_file())
            self.assertFalse(sent)
            build.assert_not_called()
            one_pass(restart())
            self.assertTrue(build.called)
            one_pass(restart())
        self.assertEqual(len(sent), 1)
        self.assertEqual(sent[0][0], self.core.head)
        self.assertIn(bytes.fromhex(data.REQUEST)[::-1], bytes.fromhex(sent[0][1]))
        self.assertEqual(saved.read_bytes(), before)
