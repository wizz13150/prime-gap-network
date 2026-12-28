"""A refusal by the node must not hold the other rosettes back (LB, 16 Dec 2026).

The chain takes only the rosettes of a ticket whose Gold won a block, and judges them with the Gold target of the
block after that Gold. The miner offers the rosettes of every settled ticket, filtered with the ticket's own target.
Real miner step, real node queue. The chain's verdict and the transport are fixtures.
"""
import unittest
from dataclasses import replace
from unittest.mock import patch

from incident_gold_reorg import data, worker
from incident_gold_rosettes import RosetteFlow, r
from light_gateway import InvalidScope
from test_rosette_restart import one_pass


class Refusals(RosetteFlow):
    def setUp(self):
        super().setUp()
        self.down = False
        self.archive = self.path.with_suffix(".json.settled")

    def stage(self, head, script):
        try:
            return super().stage(head, script)
        except InvalidScope:  # loopback_http answers 400, light_work_client raises this
            raise worker.WorkConnectionError("Work service returned HTTP 400").at(
                ("127.0.0.1", 1, ""), "/v1/rosette-claims", 400) from None

    def claims(self, *numbers):
        """Several rosettes of this one ticket, kept by the miner as it builds them."""
        made = []
        for number in numbers:
            claim = r.Claim(number, segment=number)
            # Real wire: segment, record, no sibling, then the two proof fields.
            claim.entry = bytes.fromhex(data.REQUEST)[::-1] + claim.entry[32:37] + bytes([0, 1, 0xaa, 1, number])
            claim.key, claim.request = r.claim_wire_key(claim.entry), data.REQUEST
            self.rpc.claims[claim.entry] = claim
            made.append(claim)
        self.prepared.write_bytes(r.script_of(*made).encode("ascii"))
        return made

    def won_a_block(self):
        state = worker.read_state(self.archive)
        self.archive.write_bytes(worker.canonical_bytes(
            dict(state, gold_membership_root="a1" * 32, rosette_root="a2" * 32)) + b"\n")

    def advance_payment_depth(self):
        self.mine_until(self.core.height + worker.OPEN_SETTLED_KEEP_DEPTH)
        self.queue.gateway.tip = self.core.head

    def observe_payment(self, *, deep=False):
        self.won_a_block()
        self.archive.replace(self.path)
        self.core.mine(audited=7)
        paid = dict(block=self.core.head, height=self.core.height)
        if deep:
            self.advance_payment_depth()
        else:
            self.queue.gateway.tip = self.core.head
        self.client.observe_compact_report = lambda head, *args, **kwargs: dict(
            head_hash=head, head_height=self.core.height, inclusion=dict(settlement=paid))
        miner = self.new_worker()
        self.assertEqual(list(miner._inspect(self.core.head, rebind=False)), [])
        self.assertEqual(self.archive.is_file(), deep)
        self.assertEqual(self.path.is_file(), not deep)
        return miner

    def passes(self, count, miner=None):
        if miner is None:
            miner = self.new_worker()
        for _ in range(count):
            one_pass(miner)
        return miner

    def test_a_ticket_without_a_gold_is_offered_once_before_activation(self):
        # 16 Dec 2026, block 608: 133 tickets have their rosettes in the chain, each one won a block. The others,
        # two tickets out of three, were offered again and again before those of the next Gold.
        refused, eligible_later = self.claims(1, 2)
        self.rpc.refused.add(refused.gap)
        whole = r.script_of(refused, eligible_later)
        future = replace(worker.rules_for(self.client.genesis), ticket_rosettes_from=self.core.height + 2)
        self.client.status = lambda: dict(ready=True, head_hash=self.core.head, head_height=self.core.height)
        with patch.object(worker, "rules_for", return_value=future):
            miner = self.passes(10)
        self.assertEqual(self.sent, [whole])
        self.assertFalse(miner._rosettes_due)
        self.assertFalse(self.prepared.exists())
        self.assertTrue(self.archive.is_file(), "the settled report itself is never touched")

    def test_one_claim_outside_the_target_never_takes_the_others(self):
        # Blocks 522 and 523: target 27.5 for the tickets, 28 for the chain one block later. Nothing was carried.
        kept, below, also = self.claims(1, 2, 3)
        self.rpc.refused.add(below.gap)
        before = self.prepared.read_bytes()
        messages, now = [], [1_798_000_000.0]
        with patch.object(worker, "monotonic", lambda: now[0]), patch.object(worker, "time", lambda: now[0]):
            miner = self.observe_payment(deep=True)
            miner.status = messages.append
            self.passes(3, miner)
            self.assertEqual(self.block(), r.script_of(kept, also))
            self.assertEqual(self.prepared.read_bytes(), before)
            self.assertEqual(self.sent.count(before.decode("ascii")), 1)
            self.assertIn("Gold accepted · node declined rosette claims at its current head", messages)

            # Two refusals at deep heads still do not identify their cause.
            self.advance_payment_depth()
            now[0] += worker.ROSETTES_AGAIN_SECONDS + 1
            self.passes(3, miner)
            self.assertEqual(self.prepared.read_bytes(), before)
            self.assertEqual(self.sent.count(before.decode("ascii")), 2)

            self.rpc.refused.clear()
            now[0] += worker.ROSETTES_AGAIN_SECONDS + 1
            self.passes(3, miner)
        self.assertEqual(self.block(), r.script_of(kept, below, also))
        self.assertFalse(self.prepared.exists())

    def test_wholly_declined_proofs_retry_hourly_even_after_deep_payment(self):
        claims = self.claims(1, 2)
        for claim in claims:
            self.rpc.refused.add(claim.gap)
        whole = self.prepared.read_text("ascii")
        now = [1_798_000_000.0]
        with patch.object(worker, "monotonic", lambda: now[0]), patch.object(worker, "time", lambda: now[0]):
            miner = self.passes(5, self.observe_payment(deep=True))
            self.assertEqual(self.sent.count(whole), 1)
            now[0] += worker.ROSETTES_AGAIN_SECONDS - 1
            self.passes(3, miner)
            self.assertEqual(self.sent.count(whole), 1)
            self.advance_payment_depth()
            now[0] += 2
            self.passes(3, miner)
            self.assertEqual(self.sent.count(whole), 2)
            self.assertEqual(self.prepared.read_text("ascii"), whole)
            self.assertIsNone(self.block())
            self.rpc.refused.clear()
            now[0] += worker.ROSETTES_AGAIN_SECONDS + 1
            self.passes(3, miner)
            self.assertEqual(self.sent.count(whole), 3)
        self.assertEqual(self.block(), r.script_of(*claims))
        self.assertFalse(self.prepared.exists())

    def test_active_refusal_keeps_its_hourly_turn_after_archive(self):
        claim, = self.claims(1)
        self.rpc.refused.add(claim.gap)
        now = [1_798_000_000.0]
        with patch.object(worker, "monotonic", lambda: now[0]), patch.object(worker, "time", lambda: now[0]):
            miner = self.observe_payment()
            self.prepared.replace(miner._rosette_path(self.path))
            miner._early_rosettes(*next(miner._active()))
            self.passes(3, miner)
            self.assertEqual(self.sent, [r.script_of(claim)])
            self.assertTrue(self.path.is_file())

            self.advance_payment_depth()
            self.assertEqual(list(miner._inspect(self.core.head, rebind=False)), [])
            self.assertTrue(self.archive.is_file())
            self.passes(3, miner)
            self.assertEqual(self.sent, [r.script_of(claim)])
            self.assertTrue(self.prepared.is_file())

            self.rpc.refused.clear()
            now[0] += worker.ROSETTES_AGAIN_SECONDS
            self.passes(3, miner)
        self.assertEqual(self.sent, [r.script_of(claim)] * 2)
        self.assertFalse(self.prepared.exists())

    def test_a_restart_keeps_the_hour_of_a_refused_proof_and_offers_the_others(self):
        self.won_a_block()
        claim, = self.claims(1)
        refused_script = r.script_of(claim)
        self.rpc.refused.add(claim.gap)
        other = r.Claim(250)
        self.rpc.claims[other.entry] = other
        other_path = worker.compact_report_path(self.root, other.request)
        state = dict(worker.read_state(self.archive), request=other.request)
        other_path.with_suffix(".json.settled").write_bytes(worker.canonical_bytes(state))
        other_script = r.script_of(other)
        other_path.with_suffix(".json.rosettes").write_bytes(other_script.encode("ascii"))

        now = [1_798_000_000.0]
        with patch.object(worker, "monotonic", lambda: now[0]), patch.object(worker, "time", lambda: now[0]):
            self.passes(1)
            self.assertEqual(self.sent, [refused_script])
            retry_after = self.prepared.stat().st_mtime
            self.assertEqual(retry_after - now[0], worker.ROSETTES_AGAIN_SECONDS)
            self.passes(3)
            self.assertEqual(self.sent, [refused_script, other_script], "the refused proof waits alone")
            self.assertEqual(self.prepared.read_bytes(), refused_script.encode("ascii"))

            self.rpc.refused.clear()
            now[0] = retry_after - 2
            self.passes(3)
            self.assertEqual(self.sent, [refused_script, other_script])
            now[0] = retry_after
            self.passes(3)
            self.assertEqual(self.sent, [refused_script, other_script, refused_script])
        self.assertFalse(self.prepared.exists())

    def test_a_late_archive_refused_before_activation_is_not_marked_done(self):
        refused, = self.claims(1)
        self.rpc.refused.add(refused.gap)
        late = self.archive.with_name(self.archive.name.replace(".settled", ".superseded-" + "a" * 64))
        self.archive.rename(late)
        prepared = self.new_worker()._rosette_path(late)
        prepared.write_bytes(r.script_of(refused).encode("ascii"))
        future = replace(worker.rules_for(self.client.genesis), ticket_rosettes_from=self.core.height + 2)
        self.client.status = lambda: dict(ready=True, head_hash=self.core.head, head_height=self.core.height)
        with patch.object(worker, "rules_for", return_value=future):
            self.passes(6)
        self.assertIn(r.script_of(refused), self.sent)
        self.assertTrue(prepared.is_file())
        self.assertFalse(list(late.parent.glob("*rosettes-delivered-*")))
        self.assertEqual(self.sent, [r.script_of(refused)], "a new worker keeps the hour of a refused proof")

    def test_a_late_archive_marked_by_an_older_beta_is_built_and_offered_again(self):
        # Beta 144 to 152 wrote "kept" and dropped the proof as soon as the node took a part of it.
        rules = replace(worker.rules_for(self.client.genesis), ticket_rosettes_from=1, ticket_unique_from=1, report_audits_from=1)
        self.client.status = lambda: dict(ready=True, head_hash=self.core.head, head_height=self.core.height)
        late = self.archive.with_name(self.archive.name.replace(".settled", ".superseded-" + "a" * 64))
        self.archive.rename(late)
        self.prepared.unlink()
        miner = self.new_worker()
        with patch.object(worker, "rules_for", return_value=rules):
            self.passes(4, miner)
            self.assertEqual(self.sent, [], "nothing says that this archive has a proof left")
            miner._rosette_mark(late, worker.read_state(late), "kept").write_bytes(b"")
            miner = self.new_worker()
            next(miner._ticket_scan, None)
        self.assertEqual([due[0] for due in miner._rosettes_due.values()], [late])
        self.assertTrue(miner._rosette_path(late).is_file())

    def test_a_refusal_never_dates_the_proof_of_the_report_that_took_its_name(self):
        claim, = self.claims(1)
        now, held = [1_798_000_000.0], []
        with patch.object(worker, "monotonic", lambda: now[0]), patch.object(worker, "time", lambda: now[0]):
            miner = self.observe_payment()
            state = worker.read_state(self.path)
            self.prepared.replace(miner._rosette_path(self.path))
            miner._early_rosettes(*next(miner._active()))

            def replaced_meanwhile(head, script):
                self.advance_payment_depth()
                self.assertEqual(list(miner._inspect(self.core.head, rebind=False)), [])
                self.path.write_bytes(worker.canonical_bytes(dict(state, report_root="d4" * 32)) + b"\n")
                miner._rosette_path(self.path).write_bytes(r.script_of(claim).encode("ascii"))
                # An older turn of the queue may still give the active name to the same report.
                (_, sealed, report, _), = miner._rosettes_due.values()
                miner._rosettes_due["older"] = [self.path, sealed, report, 0]
                miner._rosettes_due.move_to_end("older", last=False)
                return False
            self.client.stage_rosette_claims = replaced_meanwhile
            miner.status = lambda text: held.append(miner._files.locked()) if text == worker.ROSETTE_REFUSAL else None
            self.passes(1, miner)
            self.assertTrue(miner._refused_until(miner._rosette_path(self.archive)))
            self.assertFalse(miner._refused_until(miner._rosette_path(self.path)))
            self.assertEqual(held, [False], "a slow reader of the status never holds the reports")

    def test_a_refusal_that_comes_back_after_the_archive_keeps_its_hour(self):
        claim, = self.claims(1)
        now = [1_798_000_000.0]
        with patch.object(worker, "monotonic", lambda: now[0]), patch.object(worker, "time", lambda: now[0]):
            miner = self.observe_payment()
            self.prepared.replace(miner._rosette_path(self.path))
            miner._early_rosettes(*next(miner._active()))

            def settled_meanwhile(head, script):
                self.sent.append(script)
                self.advance_payment_depth()
                self.assertEqual(list(miner._inspect(self.core.head, rebind=False)), [])
                self.client.stage_rosette_claims = lambda head, script: self.sent.append(script) or False
                return False
            self.client.stage_rosette_claims = settled_meanwhile
            self.passes(1, miner)
            self.assertTrue(self.archive.is_file())
            now[0] += 60
            self.passes(4)
            self.assertEqual(len(self.sent), 1, "archived during its offer, the same hour")
            now[0] += worker.ROSETTES_AGAIN_SECONDS
            self.passes(4)
            self.assertEqual(len(self.sent), 2)

    def test_a_refused_proof_is_offered_again_at_its_own_hour_not_at_the_next_scan(self):
        self.won_a_block()
        refused, = self.claims(1)
        self.rpc.refused.add(refused.gap)
        now = [1_798_000_000.0]
        with patch.object(worker, "monotonic", lambda: now[0]), patch.object(worker, "time", lambda: now[0]):
            miner = self.new_worker()
            hidden = self.prepared.with_name("aside")
            self.prepared.replace(hidden)
            self.passes(2, miner)  # this scan ends with nothing: the next one comes an hour later
            hidden.replace(self.prepared)
            now[0] += 60
            miner._rosette_scan = miner._pending_rosettes()
            self.passes(2, miner)
            self.assertEqual(len(self.sent), 1)
            now[0] += worker.ROSETTES_AGAIN_SECONDS - 60
            self.passes(3, miner)
            self.assertEqual(len(self.sent), 1)
            now[0] += 60
            self.passes(3, miner)
            self.assertEqual(len(self.sent), 2)

    def test_every_refused_proof_keeps_its_hour_after_a_restart_however_many(self):
        miner = self.new_worker()
        sealed, state, proofs = self.archive.read_bytes(), worker.read_state(self.archive), []
        for number in range(200):
            kept = self.archive.with_name(f"{number:064x}.json.superseded-{'a' * 64}")
            kept.write_bytes(sealed)
            proofs.append(miner._rosette_path(kept))
            proofs[-1].write_bytes(b"")
            miner._rest_refused(kept, state, None)
        again = self.new_worker()
        self.assertTrue(all(again._refused_until(proof) for proof in proofs))
        self.assertFalse(again._refused_until(self.prepared))

    def test_a_proof_refused_while_its_report_is_active_keeps_its_hour_in_the_archive_after_a_restart(self):
        claim, = self.claims(1)
        self.rpc.refused.add(claim.gap)
        now = [1_798_000_000.0]
        with patch.object(worker, "monotonic", lambda: now[0]), patch.object(worker, "time", lambda: now[0]):
            miner = self.observe_payment()
            self.prepared.replace(miner._rosette_path(self.path))
            miner._early_rosettes(*next(miner._active()))
            self.passes(2, miner)
            self.assertEqual(len(self.sent), 1)
            self.advance_payment_depth()
            self.assertEqual(list(miner._inspect(self.core.head, rebind=False)), [])
            now[0] += 60
            self.passes(4)
            self.assertEqual(len(self.sent), 1, "a new worker, the same hour")
            now[0] += worker.ROSETTES_AGAIN_SECONDS
            self.passes(4)
            self.assertEqual(len(self.sent), 2)

    def test_a_node_that_kept_a_part_of_a_batch_leaves_the_proof_to_be_offered(self):
        self.won_a_block()
        kept, lost = self.claims(1, 2)
        before = self.prepared.read_bytes()
        self.client.stage_rosette_claims = lambda head, script: self.sent.append(script) or script == r.script_of(kept)
        self.passes(3)
        self.assertEqual(self.sent, [r.script_of(kept, lost), r.script_of(kept), r.script_of(lost)])
        self.assertEqual(self.prepared.read_bytes(), before)
        self.assertFalse(list(self.path.parent.glob("*rosettes-delivered-*")))

    def test_the_client_says_when_the_node_kept_only_a_part(self):
        script = r.script_of(*self.claims(1, 2))
        client = worker.LightWorkClient.__new__(worker.LightWorkClient)
        for verified, early, whole in ((2, 0, True), (1, 1, True), (1, 0, False), (0, 1, False)):
            client._exchange = lambda *_: dict(ready=True, head_hash="ab" * 32, verified=verified, early=early,
                                               combined_rosettes_retained=True)
            self.assertIs(client.stage_rosette_claims("ab" * 32, script), whole, (verified, early))

    def test_an_outage_between_two_halves_loses_nothing(self):
        self.won_a_block()
        kept, below, also = self.claims(1, 2, 3)
        self.rpc.refused.add(below.gap)
        before = self.prepared.read_bytes()
        answer = self.client.stage_rosette_claims

        def cut(head, script):
            if len(self.sent) == 2:
                raise worker.WorkServiceUnavailable("unreachable")
            return answer(head, script)

        self.client.stage_rosette_claims = cut
        one_pass(self.new_worker())
        self.assertEqual(self.prepared.read_bytes(), before)
        self.client.stage_rosette_claims = answer
        self.passes(1)
        self.assertEqual(self.block(), r.script_of(kept, also))

    def test_an_outage_is_still_not_an_attempt(self):
        self.down = True
        messages = []
        miner = self.new_worker()
        miner.status = messages.append
        self.passes(worker.ROSETTE_ATTEMPTS + 2, miner)
        self.assertEqual(self.sent, [self.raw] * (worker.ROSETTE_ATTEMPTS + 2))
        self.assertEqual(self.prepared.read_bytes(), self.raw.encode("ascii"))
        self.assertIn("Gold accepted · rosette publication will retry", messages)
        self.down = False
        self.passes(1, miner)
        self.assertEqual(self.block(), self.raw)


if __name__ == "__main__":
    unittest.main()
