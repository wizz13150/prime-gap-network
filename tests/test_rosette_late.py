"""PGN-N15-2/3 LB. Synthetic ledger and transport. No node, network or wallet."""
from hashlib import sha256
import json
from math import log
import unittest
from unittest.mock import patch

from incident_gold_reorg import AuditFork, worker, data, relay
from incident_gold_rosettes import RosetteFlow, r
from test_rosette_restart import one_pass
import horizon_range_awards as awards


class LateReport(AuditFork):
    def exercise(self, kind, *, new_copy=False, lost_ack=False, sibling=False):
        state = self.saved()
        path = self.path
        if kind == "expired":
            digest = sha256(bytes.fromhex(state["assigned_ticket"])).hexdigest()
            path = path.rename(path.with_name(path.name + ".expired-" + digest))
        elif kind == "superseded":
            path = path.rename(path.with_name(path.name + ".superseded-" + "7a"*32))
        archive = path.read_bytes()
        if sibling:
            twin = self.path.with_name(self.path.name + ".superseded-" + "7a"*32)
            twin.write_bytes(archive)
        if new_copy:
            revised = dict(state, count_root="ed"*32, early_proof=dict(blind="fe"*32, count_root="ed"*32))
            fresh = worker.canonical_bytes(revised) + b"\n"
            self.path.write_bytes(fresh)
        original = self.detail.read_bytes()
        settled, sent = [], []

        def send(head, script):
            sent.append(script)
            if lost_ack and len(sent) == 1:
                raise worker.WorkConnectionError("ack lost")
            return True
        self.client.stage_rosette_claims = send

        def exchange(head, op, payload):
            self.assertEqual(op, "work")
            response = self.service.miner_work(data.OWNER, payload['reports'])
            settled.extend(response.get('settled', ()))
            return response

        def restart():
            miner = self.miner()
            miner.rosette_builder = self.root / "offline-helper"
            miner.cycle._ready_head = lambda: self.core.head
            miner._open_audit_exchange = exchange
            return miner

        def native(builder, work, computed, lower):
            gap = int(next(row['gap'] for row in computed["best"] if row['lower_prime'] == lower))
            def integer(n):
                b = n.to_bytes((n.bit_length() + 7) // 8, "big")
                return bytes([len(b)]) + b
            evidence = b"PGN certified gap V1\0" + integer(int(lower)) + integer(gap)
            return dict(verified=True, network_accepted=False, details_root=state["scientific_root"],
                        segment_index=0, record_index=int(lower) % (1 << 64),
                        siblings=[], segment_bytes="aa", scientific_bytes=evidence.hex())

        with patch.object(worker, "build", side_effect=native):
            self.core.mine(audited=7)
            miner = restart()
            miner.open_audit_round(self.core.head)
            for _ in range(relay.SETTLE_DEPTH):
                self.core.mine()
            for _ in range(3):
                restart().open_audit_round(self.core.head)
            self.assertIn(data.REQUEST, settled, self.notes)
            self.assertFalse(sent, "publication before idle")
            job = object()
            self.assertEqual(one_pass(restart(), job), (job,))
            self.assertFalse(sent, "audit first")
            for _ in range(5):
                one_pass(restart())
        self.assertEqual(self.detail.read_bytes(), original)
        if kind != "active":
            self.assertEqual(path.read_bytes(), archive)
        if new_copy:
            self.assertEqual(self.path.read_bytes(), fresh)
        if sibling:
            self.assertEqual(twin.read_bytes(), archive)
        self.assertEqual(len(sent), 1 + lost_ack, (kind, len(settled), self.notes))
        self.assertEqual(len(set(sent)), 1)
        payload = r.pushed_payload(bytes.fromhex(sent[0]), r.ROSETTE_TAG)
        records = list(awards.rosette_claims(payload))
        target = int(json.loads(original)["body"]["target_numerator"])
        # Every near miss a target may still pay, 24.5 and up: the node keeps those of the block that takes the report.
        self.assertEqual(len(records), 8)
        for request, lower, gap in records:
            self.assertEqual(request, data.REQUEST)
            self.assertIn(awards.rosette(lower, gap, 55 * 32768), (awards.SILVER, awards.BRONZE, awards.RED))
        paid = [gap for _, lower, gap in records if gap * 65536 / log(lower) >= target - 3 * 65536]
        self.assertEqual(len(paid), 1)

    def test_active(self):
        self.exercise("active")

    def test_late_expired(self):
        self.exercise("expired")

    def test_late_superseded(self):
        self.exercise("superseded")

    def test_expired_ack_lost_while_new_blind_is_active(self):
        self.exercise("expired", new_copy=True, lost_ack=True)

    def test_two_archives_of_one_generation_send_once(self):
        self.exercise("expired", sibling=True)


class Reorg(RosetteFlow):
    def test_reorg_only_the_rosette_block(self):
        self.down = False
        one_pass(self.new_worker())
        self.assertEqual(self.block(), self.raw)
        self.assertFalse(self.prepared.exists())
        self.core.mine()
        self.rpc.confirmed.add(self.claim.gap)
        self.assertIsNone(self.block())
        anchor = self.core.head
        self.rpc.confirmed.clear()
        self.change_tip("e5"*32)
        self.queue = r.CompactGoldRosettes(self.queue.gateway, self.db)
        self.queue.gateway.tip = self.core.head
        self.queue.gateway._call = lambda method, args: dict(hash=anchor, confirmations=-1)
        self.settle = True
        for _ in range(3):
            one_pass(self.new_worker())
        self.assertEqual(self.queue._checked(self.core.head, self.raw)[0][-1], False)
        self.assertEqual(self.block(), self.raw)


class Reserve(r.Case):
    def setUp(self):
        super().setUp()
        self.headers = {}
        self.lookups = []
        self.queue.gateway._call = self.header

    def header(self, method, args):
        self.assertEqual(method, "getblockheader")
        self.lookups.append(args[0])
        reply = self.headers[args[0]]
        if isinstance(reply, Exception):
            raise reply
        return reply

    def move(self, n):
        self.queue.gateway.tip = r.request_hex(n)
        self.queue = r.CompactGoldRosettes(self.queue.gateway, self.database)

    def block(self, budget=10000):
        return self.queue.for_block(self.queue.gateway.tip, budget)

    def test_already_confirmed_at_stage_reappears_once_after_reorg(self):
        c, = self.claims(1)
        self.core.confirmed.add(c.gap)
        self.stage(c)
        self.stage(c)
        self.assertEqual(self.queued(), [])
        self.assertIsNone(self.block())
        self.move(30)
        self.core.confirmed.clear()
        self.headers[r.HEAD] = dict(hash=r.HEAD, confirmations=-1)
        self.assertIsNone(self.block(0))
        self.assertEqual(self.lookups, [])
        self.assertEqual(self.block(), r.script_of(c))
        self.assertEqual(self.queued(), [c.gap])
        self.assertEqual(self.lookups, [r.HEAD])
        self.core.confirmed.add(c.gap)
        self.assertIsNone(self.block())
        self.assertEqual(self.queued(), [])

    def test_reorg_must_pass_fresh_verification_and_respect_budget(self):
        a, b = self.claims(2, 3)
        self.stage(a, b)
        self.core.confirmed.update((a.gap, b.gap))
        self.assertIsNone(self.block())
        self.move(32)
        self.core.confirmed.clear()
        self.core.refused.add(a.gap)
        self.headers[r.HEAD] = dict(hash=r.HEAD, confirmations=-1)
        self.assertIsNone(self.block(len(a.entry)))
        self.assertEqual(self.block(), r.script_of(b))
        self.core.refused.clear()
        self.assertEqual(self.block(), r.script_of(a, b))

    def test_still_canonical_then_released_only_after_settlement_depth(self):
        a, = self.claims(1)
        self.core.confirmed.add(a.gap)
        self.stage(a)
        calls = len(self.core.calls)
        for n, depth in enumerate((16, 17), 40):
            self.headers[r.HEAD] = dict(hash=r.HEAD, confirmations=depth)
            self.move(n)
            self.assertIsNone(self.block())
            self.assertIsNone(self.block())
        self.move(42)
        self.assertIsNone(self.block())
        self.assertEqual(self.lookups, [r.HEAD, r.HEAD])
        self.assertEqual(len(self.core.calls), calls)

    def test_busy_or_wrong_header_keeps_other_claims_available(self):
        a, b = self.claims(1, 2)
        self.core.confirmed.add(a.gap)
        self.stage(a, b)
        self.core.confirmed.clear()
        for n, response in enumerate((r.CoreObservationError("busy"), dict(hash="11"*32, confirmations=-1)), 40):
            self.move(n)
            self.headers[r.HEAD] = response
            self.assertEqual(self.block(), r.script_of(b))
        self.move(42)
        self.headers[r.HEAD] = dict(hash=r.HEAD, confirmations=-1)
        self.assertEqual(self.block(), r.script_of(a, b))

    def test_two_header_limit_and_fairness_after_restart(self):
        made = self.claims(1, 2, 3, 4)
        for n, c in enumerate(made, 50):
            self.move(n)
            self.core.confirmed.add(c.gap)
            tip = self.queue.gateway.tip
            self.queue.stage(dict(head_hash=tip, claims=r.script_of(c)))
            self.headers[tip] = dict(hash=tip, confirmations=1 if n < 52 else -1)
        self.core.confirmed.clear()
        self.move(60)
        self.assertIsNone(self.block())
        self.assertEqual(len(self.lookups), 2)
        self.move(61)
        self.assertEqual(self.block(), r.script_of(*made[2:]))
        self.assertEqual(len(set(self.lookups)), 4)

    def test_confirmation_does_not_remove_fresher_wire_for_same_gap(self):
        a, = self.claims(1)
        b, = self.claims(2)
        b.gap = a.gap
        self.stage(a)
        self.core.confirmed.add(a.gap)
        real = self.queue._checked
        def race(head, script):
            verified = real(head, script)
            self.core.confirmed.clear()
            other = r.CompactGoldRosettes(self.queue.gateway, self.database)
            other.stage(dict(head_hash=head, claims=r.script_of(b)))
            return verified
        with patch.object(self.queue, "_checked", side_effect=race):
            self.assertIsNone(self.block())
        self.assertEqual(self.block(), r.script_of(b))

    def test_unverified_orphan_cannot_hide_active_record_of_same_key(self):
        stale, = self.claims(1)
        fresh = r.Claim(1, combined=True)
        fresh.gap = r.gap_hex(2)
        self.assertEqual(stale.key, fresh.key)
        self.core.claims[fresh.entry] = fresh
        self.core.confirmed.add(stale.gap)
        self.stage(stale)
        self.stage(fresh)
        self.core.confirmed.clear()
        self.core.refused.add(stale.gap)
        self.headers[r.HEAD] = dict(hash=r.HEAD, confirmations=-1)
        for n in (71, 72):
            self.move(n)
            self.assertEqual(self.block(), r.script_of(fresh))
        self.core.confirmed.add(fresh.gap)
        self.assertIsNone(self.block())
        self.core.refused.clear()
        self.assertEqual(self.block(), r.script_of(stale))

if __name__ == '__main__':
    unittest.main()
