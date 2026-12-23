"""The ranking counts Silver, Bronze and Rust from the next Gold, not 16 blocks later (Alex, 17 Dec 2026).

Testnet 551f12d3, block 19: 19 Golds, no rosette at all. The miner offered them only once the node called the Gold
settled for good, SETTLE_DEPTH blocks after its audit, a count kept in memory: each new version installed during the
night started it again. Core takes the rosettes of a Gold as soon as a block carries its audit.
Real miner, real node service, real node queue. The chain, the proofs and the transport are fixtures.
"""
from dataclasses import replace
from functools import partial
from pathlib import Path
import threading
import unittest
from unittest.mock import patch

from incident_gold_reorg import AuditFork, data, relay, worker
from horizon_gold_candidates import combined_scientific_root
import test_compact_gold_rosettes as r
from test_rosette_restart import one_pass


def native(builder, work, computed, lower, *, root=None):
    gap = int(next(row["gap"] for row in computed["best"] if row["lower_prime"] == lower))

    def integer(n):
        b = n.to_bytes((n.bit_length() + 7) // 8, "big")
        return bytes([len(b)]) + b
    return dict(verified=True, network_accepted=False, details_root=root or data.report().scientific_root, segment_index=0,
                record_index=int(lower) % (1 << 64), siblings=[], segment_bytes="aa",
                scientific_bytes=(b"PGN certified gap V1\0" + integer(int(lower)) + integer(gap)).hex())


class Chain:
    """Core's getpgnrosetteclaims: the rosettes of a request whose audit a block of this branch carries."""

    def __init__(self, core):
        self.core, self.counted = core, set()

    def call(self, method, params):
        head, script = params
        assert (method, head) == ("getpgnrosetteclaims", self.core.head)
        if 7 not in self.core.audited:
            raise r.CoreRpcError(-25, "Rosette claim does not match settled audit history")
        entries = entries_of(script)
        assert entries and all(key[0][::-1].hex() == data.REQUEST for key, _ in entries)
        return dict(head=head, claims=[dict(gap=r.gap_hex(key[2] % 256), request=data.REQUEST, entry=entry.hex(),
                                            confirmed=entry in self.counted) for key, entry in entries])


def entries_of(script):
    return worker.CompactAuditHandoff._rosette_entries(script)


class EarlyRosettes(AuditFork):
    def setUp(self):
        super().setUp()
        self.saved()
        self.core.target = "1885571", "65536"  # 28.77, the one the ticket was computed with
        self.chain = Chain(self.core)
        gate = r.FakeGateway(self.chain)
        gate.genesis = data.CHAIN
        gate._ready_head = lambda head, label: dict(head_hash=head)
        gate._call = lambda method, params: dict(hash=params[0], confirmations=1 + self.core.height - next(
            height for height, block in self.core.branch.items() if block == params[0]))
        self.queue = r.CompactGoldRosettes(gate, str(Path(self.root) / "rosettes.sqlite"))
        self.sent = []
        self.builds = self.enterContext(patch.object(worker, "build", side_effect=native))
        self.client.stage_rosette_claims = self.stage

    def stage(self, head, script):
        self.sent.append(script)
        try:
            return self.queue.stage(dict(head_hash=head, claims=script))
        except r.InvalidScope:
            raise worker.WorkConnectionError("Work service returned HTTP 400").at(
                ("127.0.0.1", 1, ""), "/v1/rosette-claims", 400) from None

    def new_miner(self):
        miner = self.miner()
        miner.rosette_builder = self.root / "offline-helper"
        miner.cycle._ready_head = lambda: self.core.head
        miner._open_audit_exchange = lambda head, op, body: self.service.miner_work(data.OWNER, body["reports"])
        return miner

    def idle(self, miner):
        miner.open_audit_round(self.core.head)
        if miner._handover is not None:
            miner._handover.join()  # the handover of a report not audited yet runs beside the audits
        one_pass(miner)

    def next_gold(self):
        """What this node puts into its next Gold block, counted by the chain once that block is accepted."""
        script = self.queue.for_block(self.core.head, 100000)
        self.core.mine()
        if script:
            self.chain.counted.update(entry for _, entry in entries_of(script))
        return script

    def test_the_gold_after_the_audit_carries_the_rosettes(self):
        before = self.path.read_bytes()
        miner = self.new_miner()
        self.idle(miner)
        # Handed over once before the audit (test_rosettes_avant_audit): this node holds no such report and refuses it.
        self.assertEqual(len(self.sent), 1)
        self.assertEqual(self.queue.waiting(10), [], "never queued before a block carries the audit")
        self.sent.clear()
        self.core.mine(audited=7)
        job = object()
        miner.open_audit_round(self.core.head)
        self.assertEqual(one_pass(miner, job), (job,))
        self.assertEqual(self.sent, [], "an audit to answer always comes first")
        self.idle(miner)
        self.assertEqual(len(self.sent), 1)
        self.assertTrue(self.next_gold(), "the rosettes are in the very next Gold block")
        self.assertTrue(self.chain.counted)
        self.assertEqual(self.path.read_bytes(), before, "the audited report stays active, untouched")

    def test_no_new_version_of_the_night_starts_the_wait_again(self):
        # Each install restarts the node and the miner. The depth was counted again from zero each time.
        self.core.mine(audited=7)
        for _ in range(3):
            self.service.gone.clear()
            self.idle(self.new_miner())
            self.next_gold()
        self.assertTrue(self.chain.counted)
        self.assertNotIn(data.REQUEST, self.service.settled)
        self.assertEqual(self.builds.call_count, len(self.chain.counted), "each proof is built once")

    def test_offered_once_per_run_then_once_at_the_settlement(self):
        self.core.mine(audited=7)
        miner = self.new_miner()
        for _ in range(4):
            self.idle(miner)
        self.assertEqual(len(self.sent), 1)
        self.next_gold()
        for _ in range(relay.SETTLE_DEPTH + 1):
            self.core.mine()
            self.idle(miner)
        self.assertFalse(self.path.exists())
        self.assertTrue(self.path.with_suffix(".json.settled").is_file(), "settled at the same depth as before")
        self.assertEqual(self.sent, self.sent[:1] * 2)
        self.assertEqual(self.builds.call_count, len(self.chain.counted))
        self.assertFalse(list(self.path.parent.glob("*.rosettes")), "no proof file left behind")
        self.assertFalse(miner._rosettes_due)
        self.assertIsNone(self.next_gold(), "never carried twice")

    def test_a_target_that_fell_before_the_block_loses_no_rosette(self):
        # Benches zero-doublon77 and 78 (23 Dec 2026), ticket 546: 26.605 computed at 29.7, its report taken by a block
        # at 29.6. The miner claimed from 26.7 up, the chain pays from 26.6: nobody ever claimed it.
        miner = self.new_miner()
        self.idle(miner)
        self.assertEqual([len(entries_of(script)) for script in self.sent], [1], "26.259, at 28.77")
        self.core.target = "283", "10"  # 28.3: 25.312 is a rosette too
        self.core.mine(audited=7)
        self.idle(miner)
        self.assertEqual(len(entries_of(self.sent[-1])), 2)
        self.assertEqual(len(entries_of(self.next_gold())), 2, "both are in the very next Gold block")
        for _ in range(relay.SETTLE_DEPTH + 1):
            self.core.mine()
            self.idle(miner)
        self.assertTrue(self.path.with_suffix(".json.settled").is_file())
        self.assertFalse(miner._opening_targets)
        self.assertIsNone(self.next_gold(), "never carried twice")

    def test_a_fallen_target_survives_a_failed_builder_and_a_restart(self):
        self.idle(self.new_miner())
        self.core.target = "283", "10"
        self.core.mine(audited=7)
        for miner in (self.new_miner(), self.new_miner()):
            works, self.builds.side_effect = self.builds.side_effect, OSError("the builder died")
            self.idle(miner)
            self.builds.side_effect = works
        self.idle(miner)
        self.assertEqual(len(entries_of(self.next_gold())), 2)

    def test_a_target_that_rose_builds_nothing_again(self):
        miner = self.new_miner()
        self.idle(miner)
        self.core.target = "29", "1"
        self.core.mine(audited=7)
        self.idle(miner)
        self.assertEqual((self.builds.call_count, len(entries_of(self.next_gold()))), (1, 1))

    def test_a_reorganisation_never_puts_them_in_a_block_that_core_would_refuse(self):
        self.core.mine(audited=7)
        miner = self.new_miner()
        self.idle(miner)
        self.core.audited.clear()
        self.change_tip("e7" * 32)
        self.assertIsNone(self.queue.for_block(self.core.head, 100000), "the Gold block goes without them")
        self.core.mine(audited=7)
        self.assertTrue(self.next_gold(), "back with the audit")

    def test_an_outage_or_a_refusal_never_touches_the_audit(self):
        before = self.path.read_bytes()
        self.core.mine(audited=7)
        miner = self.new_miner()
        real = self.client.stage_rosette_claims
        self.client.stage_rosette_claims = lambda *a: (_ for _ in ()).throw(worker.WorkServiceUnavailable("down"))
        for _ in range(worker.ROSETTE_ATTEMPTS + 2):
            self.idle(miner)
        self.assertEqual(self.path.read_bytes(), before)
        self.client.stage_rosette_claims = real
        self.idle(miner)
        self.assertTrue(self.next_gold(), "an outage is not an attempt")

    def test_a_ticket_without_a_gold_is_not_offered_early(self):
        # Core takes only the rosettes of a ticket whose Gold won a block.
        self.core.mine(audited=7)
        reply = self.service.miner_work(data.OWNER, [relay.report_wire(self.report)])
        self.assertEqual(reply["audited"], [data.REQUEST])
        place = dict(block=data.HEAD, position=1, path=["ab" * 32])
        real = self.service.draw

        def draw(number, actor=None, member=None):
            if member is None:
                return dict(real(number), request_id="cc" * 32)
            return dict(real(number), request_id=data.REQUEST)
        with patch.object(self.service, "draw", side_effect=draw), \
                patch.object(self.service, "_report_place", return_value=place):
            reply = self.service.miner_work(data.OWNER, [relay.report_wire(self.report)])
        self.assertEqual((reply["audited"], reply["open"]), ([], []))


class DepositedGolds(EarlyRosettes):
    """The reports as chain 551f12d3 really writes them: a deposit for the audits, no opening by their miner.

    Block 27 (WIZZ, Beta 124): the 61 reports held carried a deposit and no early_proof, so the miner showed none of
    them to its node, never read that its Golds were audited and never offered a rosette. Every test above runs again
    on such a report."""

    ROSETTES, MEMBERSHIP = "5b" * 32, "5a" * 32

    def setUp(self):
        signed, root = data.report, combined_scientific_root(self.ROSETTES, self.MEMBERSHIP)
        self.enterContext(patch.object(data, "report", lambda *a: replace(signed(*a), scientific_root=root)))
        super().setUp()
        self.native = self.builds.side_effect = partial(native, root=self.ROSETTES)

    def saved(self):
        state = super().saved()
        del state["early_proof"]
        state.update(deposit="01", gold_membership_root=self.MEMBERSHIP, rosette_root=self.ROSETTES)
        self.path.write_bytes(worker.canonical_bytes(state) + b"\n")
        return state

    def new_miner(self):
        miner = super().new_miner()
        self.asked = []

        def exchange(head, op, body):
            self.asked.append(op)
            return self.service.miner_work(data.OWNER, body["reports"])
        miner._open_audit_exchange = exchange
        return miner

    def test_its_miner_never_opens_it(self):
        miner = self.new_miner()
        for _ in range(3):
            self.core.mine()
            self.idle(miner)
        self.assertEqual(set(self.asked), {"work"})
        # Its rosettes are handed over before the audit (test_rosettes_avant_audit), never queued without it.
        self.assertEqual(self.queue.waiting(10), [])

    def test_a_deposit_without_a_gold_is_not_shown(self):
        state = worker.read_state(self.path)
        del state["gold_membership_root"], state["rosette_root"]
        self.path.write_bytes(worker.canonical_bytes(state) + b"\n")
        self.assertEqual(self.new_miner()._open_audit_reports(), {})

    def test_audits_waiting_at_every_look_do_not_hold_them_back(self):
        self.core.mine(audited=7)
        miner = self.new_miner()
        job, building, go = object(), threading.Event(), threading.Event()
        real_round = miner.open_audit_round
        miner.open_audit_round = lambda head: (real_round(head), (job,))[1]

        def slow(*args):
            building.set()
            self.assertTrue(go.wait(10))
            return self.native(*args)
        self.builds.side_effect = slow
        self.assertEqual(miner.prepare_audits(lambda: False, 3), (job,))
        self.assertTrue(building.wait(10), "offered although an audit was found")
        self.assertEqual(self.sent, [], "the audit did not wait for the proof")
        self.assertEqual(miner.prepare_audits(lambda: False, 3), (job,), "nor does the next look")
        go.set()
        for thread in threading.enumerate():
            if thread.name == "rosette-offers":
                thread.join(10)
        self.assertEqual(len(self.sent), 1)
        self.assertTrue(self.next_gold())
        self.assertTrue(self.chain.counted)


if __name__ == "__main__":
    unittest.main()
