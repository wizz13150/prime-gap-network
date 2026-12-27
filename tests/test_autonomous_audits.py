"""M9. Two peers, no node, disk state, wallet or network."""
from dataclasses import replace
from pathlib import Path
import sys
import unittest
from types import SimpleNamespace
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parent))
import test_autonomous_witness_proto as vectors
from test_framework import key
from autonomous_audits import AuditJob, RECEIPT_TAG, reservation
from autonomous_opening_proto import compute_centile
from compact_audit_worker import answer_placed_report
from gold_chain_rules import (AUTONOMOUS_AUDIT_RULES, CLAIM_ANCHOR_FROM_1B003FB5, CLAIM_ANCHOR_RULES, COLOUR_RULES, RULE_TABLE,
                              WEEKLY_AUDIT_RULES, open_audit_seed)
from horizon_gold_proof import compact, push
from light_ticket_cycle import prepare_inclusion_report, signed_ticket_hour
from open_gold_audits import BATCH_TAG, OpenReceipts, qualify_autonomous, reports_in_block
from relay_open_audits import OpenAuditService, SETTLE_DEPTH, report_wire
from planned_gold_settlement import gold_template_attempts, report_template, with_autonomous_deposits
from self_reservations import SelfReservation, lane_request


CHAIN, OWNER = vectors.CHAIN, vectors.OWNER[0]
HEIGHT, PARENT, BLOCK = 99, vectors.beacon(66), vectors.beacon(67)
RULES = replace(WEEKLY_AUDIT_RULES, autonomous_audits_from=HEIGHT)
ISSUED = 1_798_500_000
A, B = vectors.A[0], vectors.B[0]
INTERVAL = 100 * 128
verify = vectors.verify_text


def no_owner(*args):
    raise AssertionError("Owner offline before the beacon")


def sign(actor, message):
    if actor not in (A, B):
        no_owner()
    return vectors.sign_text(actor, message)


def interval(number):
    lo = vectors.START + INTERVAL * number
    return lo, lo + INTERVAL


def submit(number, winner):
    lease = SelfReservation(CHAIN, OWNER, number, lane_request(CHAIN, PARENT, number),
                            ISSUED + 3600, "aa" * 16, "-")
    lease = replace(lease, signature=vectors.sign_text(OWNER, lease.challenge()))
    samples = (compute_centile(*interval(number), i) for i in range(100))
    return prepare_inclusion_report(RULES, HEIGHT, no_owner, curve=key, lease=lease,
                                    scientific_root=vectors.beacon(81 + number), completed_centiles=samples,
                                    sign=vectors.sign_text, parent=PARENT if winner else None)


def admitted(report, lease):
    return report.request == lane_request(CHAIN, PARENT, lease.range) and lease.issued == ISSUED


def coinbase(claim, root, scripts):
    commitment = b"\x6a" + push(b"PGN-GOLD-AUDIT-REPORTS-1") + push(bytes.fromhex(root))
    outputs = [dict(value=0, scriptPubKey={"hex": script.hex()})
               for script in (bytes.fromhex(claim), commitment, *scripts)]
    return dict(height=HEIGHT, hash=BLOCK, previousblockhash=PARENT, tx=[dict(vout=outputs)])


def recover(block, admits=admitted):
    return reports_in_block(RULES, block, CHAIN, key, verify, admits, no_owner)


def draw_for(placed, n=68):
    r = placed.deposit.report
    lo, hi = interval(r.range_number)
    beacon = vectors.beacon(n)
    identity = r.identity[::-1].hex()
    return dict(autonomous=True, claim_block=placed.block, owner=r.owner, report_id=identity, request_id=r.request,
                start=str(lo), end=str(hi), audited=False, beacon=beacon, solo=False, bootstrap=False,
                seed=open_audit_seed(r.chain, beacon, r.request, identity),
                ranked=list(vectors.SCRIPTS), window=RULES.draw.window(0))


def job_for(placed, n=68):
    return AuditJob.from_draw(RULES, placed, HEIGHT + 1, draw_for(placed, n))


def answer_pair(placed, n=68, compute=compute_centile):
    return tuple(answer_placed_report(RULES, placed, HEIGHT + 1, draw_for(placed, n), key,
                                      actor, slot, compute, sign) for slot, actor in enumerate((A, B)))


class AutonomousAuditTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        # The owners dispose of their samples and disconnect here.
        sent = submit(0, False), submit(1, True)
        params = report_template(["proof"], RULES, HEIGHT, CHAIN, PARENT, sent, key, verify, admitted)
        cls.claim, cls.root = params[4:6]
        cls.scripts = tuple(bytes.fromhex(item) for item in params[14])
        cls.block = coinbase(cls.claim, cls.root, cls.scripts)
        cls.placed = recover(cls.block)
        cls.winner = next(p for p in cls.placed if not p.path)
        cls.ticket = next(p for p in cls.placed if p.path)

    def test_owner_gone_before_beacon_two_slots_gold_and_batch(self):
        params = with_autonomous_deposits(["proof", None, None, None, self.claim, self.root],
                                           RULES, HEIGHT, self.scripts)
        _, params = gold_template_attempts(params)[0]
        peer_block = coinbase(params[4], params[5], tuple(bytes.fromhex(s) for s in params[14]))
        peer = recover(peer_block)
        self.assertEqual(len(peer), 2)
        self.assertIsNone(self.winner.member)
        self.assertEqual(self.ticket.member["block"], BLOCK)
        queue = OpenReceipts()
        receipts = []
        for original, copy in zip(self.placed, peer, strict=True):
            job = job_for(copy)
            calls = []

            def science(start, end, index):
                calls.append((start, end, index))
                return compute_centile(start, end, index)

            answers = answer_pair(original, compute=science)
            self.assertEqual(calls, [(job.start, job.end, index) for index in sum(job.draw.partitions, ())])
            self.assertEqual(len(set(calls)), 8)
            wire = job.assemble(key, reversed(answers), verify)
            self.assertTrue(wire.startswith(RECEIPT_TAG))
            self.assertTrue(job_for(original).verify(key, wire, verify))
            self.assertEqual(wire, job_for(original).assemble(key, answers, verify))
            r = job.draw.report
            self.assertEqual(signed_ticket_hour(CHAIN, r.assigned_ticket), ISSUED + 3600)
            self.assertEqual(reservation(r, verify).issued, ISSUED)

            # Offline contract of preview. Verify real proofs on the other
            # copy. No inference about C++ admission from this Python check.
            def preview(method, args):
                self.assertEqual(method, "pgnpreviewearlyaudit")
                self.assertEqual(args[:7], [None] * 7)
                ok = job_for(original).verify(key, bytes.fromhex(args[7]), verify)
                return dict(answers_verified=ok, autonomous_opening_verified=ok, request_id=r.request,
                            report_id=r.identity[::-1].hex(), challenge_anchor=job.draw.beacon, receipt_hex=args[7])

            with self.assertRaises(ValueError):
                qualify_autonomous(job, key, answers, verify, lambda *_: {})
            encoded = qualify_autonomous(job, key, answers, verify, preview)
            queue.add(r.request, encoded, job.placed.subject)
            receipts.append(wire)
        expected = BATCH_TAG + compact(2) + b"".join(compact(len(w)) + w for w in receipts)
        self.assertEqual(bytes.fromhex(queue.collect()), expected)
        for placed in self.placed:
            queue.settled(placed.subject)
            with self.assertRaises(ValueError):
                AuditJob.from_draw(RULES, placed, HEIGHT + 1, dict(draw_for(placed), audited=True))
        self.assertIsNone(queue.collect())

    @patch("gold_chain_rules.RULE_TABLE", ((CHAIN, RULES),))
    def test_receipt_service_drops_old_beacon_and_retires_confirmed_reports(self):
        # Local observations only. Core proof validation is tested separately
        # in gold_self_reservation_test.cpp. No HTTP, node or timer thread.
        state = dict(ready=True, head_hash=vectors.beacon(68), head_height=HEIGHT + 1)
        fact = dict(n=68, audited=False)
        by_range = {p.deposit.report.range_number: p for p in self.placed}

        def read(method, args):
            if method == "getpgngoldauditdraw":
                placed = by_range[args[0]]
                self.assertEqual(args[1], state["head_hash"])
                self.assertEqual(args[3] if len(args) > 3 else None, placed.member)
                return dict(draw_for(placed, fact["n"]), audited=fact["audited"])
            if method == "getblockhash":
                self.assertEqual(args, [HEIGHT + 2])
                return vectors.beacon(70)
            self.assertEqual(method, "pgnpreviewearlyaudit")
            wire = bytes.fromhex(args[7])
            for placed in self.placed:
                job = job_for(placed, fact["n"])
                try:
                    job.verify(key, wire, verify)
                except ValueError:
                    continue
                r = job.draw.report
                return dict(answers_verified=True, autonomous_opening_verified=True,
                            request_id=r.request, report_id=r.identity[::-1].hex(),
                            challenge_anchor=job.draw.beacon, receipt_hex=args[7])
            self.fail("No valid report")

        gateway = SimpleNamespace(genesis=CHAIN, _head=lambda: state.copy(), rpc=SimpleNamespace(call=read),
                                  work_signer=SimpleNamespace(sign=no_owner, verify=verify))
        service = OpenAuditService(gateway)
        self.addCleanup(service.stop)
        initial = service.jobs_from_block(self.block, key, admitted, no_owner)
        self.assertEqual(len(initial), 2)
        for job in initial:
            self.assertTrue(service.qualify_placed(job, key, answer_pair(job.placed)))
        first = service.collect()
        self.assertTrue(first)
        state["head_hash"] = vectors.beacon(69)
        fact["n"] = 69
        self.assertIsNone(service.collect())
        self.assertIsNone(service.qualify_placed(initial[0], key, ()))
        for job in service.jobs_from_block(self.block, key, admitted, no_owner):
            self.assertTrue(service.qualify_placed(job, key, answer_pair(job.placed, 69)))
        self.assertNotEqual(first, service.collect())
        self.assertTrue(service.collect())
        fact["audited"] = True
        state.update(head_hash=vectors.beacon(70), head_height=HEIGHT + 2)
        self.assertIsNone(service.collect())
        service._drop_settled()
        self.assertFalse(service.settled)
        state.update(head_hash=vectors.beacon(71), head_height=HEIGHT + 2 + SETTLE_DEPTH)
        service._drop_settled()
        self.assertEqual(set(service.settled), {self.winner.subject, self.ticket.subject})
        self.assertFalse(service.receipt_pieces)

    def test_a_receipt_audited_before_its_block_is_carried(self):
        """17 Dec 2026, tickets 2 and 24: audited before their block, their receipt names the tip the auditors read,
        which Core accepts (PriorAnchorAllowed). The node dropped it as another branch's and never carried it."""
        from autonomous_audits import Placed
        rules = replace(RULES, prior_anchor_from=HEIGHT, prior_anchor_reach=6)
        state = dict(ready=True, head_hash=vectors.beacon(68), head_height=HEIGHT + 1)
        heights = {vectors.beacon(60): HEIGHT - 1, BLOCK: HEIGHT, vectors.beacon(68): HEIGHT + 1}
        by_range = {p.deposit.report.range_number: p for p in self.placed}
        jobs = {}

        def read(method, args):
            if method == "getpgngoldauditdraw":
                return draw_for(by_range[args[0]], 68)
            if method == "getblockheader":
                return dict(height=heights[args[0]])
            if method == "getblockhash":
                return next(block for block, height in heights.items() if height == args[0])
            self.assertEqual(method, "pgnpreviewearlyaudit")
            for job in jobs.values():
                try:
                    job.verify(key, bytes.fromhex(args[7]), verify)
                except ValueError:
                    continue
                r = job.draw.report
                return dict(answers_verified=True, autonomous_opening_verified=True, request_id=r.request,
                            report_id=r.identity[::-1].hex(), challenge_anchor=job.draw.beacon, receipt_hex=args[7])
            self.fail("No valid receipt")

        gateway = SimpleNamespace(genesis=CHAIN, _head=lambda: state.copy(), rpc=SimpleNamespace(call=read),
                                  work_signer=SimpleNamespace(sign=no_owner, verify=verify))
        with patch("gold_chain_rules.RULE_TABLE", ((CHAIN, rules),)):
            service = OpenAuditService(gateway)
            self.addCleanup(service.stop)
            placed = self.ticket
            unplaced = Placed(placed.deposit, None, None, 0, ())
            draw = dict(draw_for(placed, 60), prior=True)
            draw.pop("claim_block")
            job = AuditJob.from_draw(rules, unplaced, HEIGHT - 1, draw).placed_in(placed)
            jobs[placed.subject] = job
            answers = tuple(answer_placed_report(rules, unplaced, HEIGHT - 1, draw, key, actor, slot,
                                                 compute_centile, sign) for slot, actor in enumerate((A, B)))
            self.assertTrue(service.qualify_placed(job, key, answers))
            self.assertTrue(service.collect(), "the receipt goes in the next block")
            self.assertEqual(service._drop_settled(), set())
            self.assertIn(placed.subject, service.receipt_pieces)
            heights[vectors.beacon(61)] = heights.pop(vectors.beacon(60))  # a reorganisation: its anchor left the branch
            state["head_hash"] = vectors.beacon(70)
            self.assertIsNone(service.collect())
            self.assertEqual(service._drop_settled(), {placed.subject})
            self.assertNotIn(placed.subject, service.receipt_pieces)

    def test_only_historical_reports_still_request_owner_opening(self):
        r = self.winner.deposit.report
        draw = draw_for(self.winner)
        hub = SimpleNamespace(genesis=CHAIN, rpc=SimpleNamespace(call=lambda *_: draw),
                              _head=lambda: dict(ready=True, head_hash=draw["beacon"], head_height=HEIGHT + 1),
                              work_signer=SimpleNamespace(script=OWNER, sign=no_owner, verify=verify))
        service = OpenAuditService(hub, challenger=SimpleNamespace(script=vectors.CHALLENGER[0]))
        self.addCleanup(service.stop)
        service.own[r.request] = (r, None)
        service._open_own()
        self.assertFalse(service.openings)
        self.assertEqual(service.miner_work(OWNER, [report_wire(r)])["open"], [])
        historical = dict(draw)
        del historical["autonomous"]
        hub.rpc.call = lambda *_: historical
        hub._head = lambda: dict(ready=True, head_hash=vectors.beacon(90), head_height=HEIGHT + 2)
        self.assertEqual(service.miner_work(OWNER, [report_wire(r)])["open"],
                         [dict(request=r.request, beacon=draw["beacon"])])
        with self.assertRaises(ValueError):
            AuditJob.from_draw(RULES, self.winner, HEIGHT + 1, historical)

    def test_missing_modified_reordered_deposit_and_lease(self):
        a, b = self.scripts
        for scripts in ((), (a,), (b,), (a, a), (b, a), (a, b[:-1]),
                        (a, b[:-1] + bytes([b[-1] ^ 1])), (a, b[:-3200] + bytes(3200)),
                        (a, b[:-3201] + bytes([b[-3201] ^ 1]) + b[-3200:])):
            with self.assertRaises(ValueError):
                recover(coinbase(self.claim, self.root, scripts))
        nonzero = coinbase(self.claim, self.root, self.scripts)
        nonzero["tx"][0]["vout"][-1]["value"] = 1
        with self.assertRaises(ValueError):
            recover(nonzero)
        with self.assertRaises(ValueError):
            recover(self.block, lambda *_: False)
        r = self.ticket.deposit.report
        with self.assertRaises(ValueError):
            reservation(replace(r, assigned_ticket=(ISSUED + 7200).to_bytes(8, "little").hex()
                                + r.assigned_ticket[16:]), verify)

    def test_canonical_beacon_reorganisation(self):
        for placed in self.placed:
            old, new = job_for(placed), job_for(placed, 69)
            pair = answer_pair(placed)
            wire = old.assemble(key, pair, verify)
            with self.assertRaises(ValueError):
                new.verify(key, wire, verify)
            with self.assertRaises(ValueError):
                new.assemble(key, pair, verify)
            replacement = new.assemble(key, answer_pair(placed, 69), verify)
            self.assertTrue(new.verify(key, replacement, verify))
            self.assertTrue(old.verify(key, wire, verify))
            self.assertEqual(old.placed.claim, new.placed.claim)
            with self.assertRaises(ValueError):
                AuditJob.from_draw(RULES, placed, HEIGHT, draw_for(placed))
            with self.assertRaises(ValueError):
                AuditJob.from_draw(RULES, placed, HEIGHT + 1, dict(draw_for(placed), claim_block=PARENT))

    def test_missing_computation_wrong_slot_or_signature(self):
        job = job_for(self.ticket)
        pair = answer_pair(self.ticket)
        wrong = answer_pair(self.ticket, compute=lambda *_: (0, bytes(32)))
        a, b = pair
        for items in ((), (a,), (a, a), (a, wrong[1]), wrong, (replace(a, slot=1), b),
                      (replace(a, actor=OWNER), b), (a, replace(b, signature=a.signature))):
            with self.assertRaises(ValueError):
                job.assemble(key, items, verify)
        wire = job.assemble(key, pair, verify)
        for raw in (wire[1:], wire + b"\x00", wire[:-1], wire[:-1] + bytes([wire[-1] ^ 1])):
            with self.assertRaises(ValueError):
                job.verify(key, raw, verify)

    def test_prior_audit_before_the_report_block(self):
        """Alex, 16 Dec 2026: the audits of a finished report are available before its block. The answers
        made on the tip the auditor read become the receipt once a block holds the report."""
        from autonomous_audits import Placed
        rules = replace(RULES, prior_anchor_from=HEIGHT, prior_anchor_reach=6)
        for placed in self.placed:
            unplaced = Placed(placed.deposit, None, None, 0, ())
            draw = dict(draw_for(placed, 60), prior=True)
            draw.pop("claim_block")
            job = AuditJob.from_draw(rules, unplaced, HEIGHT - 1, draw)
            self.assertTrue(job.prior)
            answers = tuple(answer_placed_report(rules, unplaced, HEIGHT - 1, draw, key, actor, slot,
                                                 compute_centile, sign) for slot, actor in enumerate((A, B)))
            final = job.placed_in(placed)
            self.assertEqual((final.draw, final.placed), (job.draw, placed))
            wire = final.assemble(key, answers, verify)
            self.assertTrue(wire.startswith(RECEIPT_TAG) and final.verify(key, wire, verify))
            other = next(p for p in self.placed if p is not placed)
            with self.assertRaises(ValueError):
                job.placed_in(other)
            with self.assertRaises(ValueError):
                AuditJob.from_draw(RULES, unplaced, HEIGHT - 1, draw)  # a chain without the rule
            with self.assertRaises(ValueError):
                AuditJob.from_draw(rules, unplaced, HEIGHT - 1, dict(draw, window=99))

    def test_claim_anchor_from_block_9(self):
        # Alex, 16 Dec 2026: the audits of 1b003fb5 open on the report's own block from block 9, never on the next.
        k = CLAIM_ANCHOR_FROM_1B003FB5
        self.assertEqual(k, 9)
        self.assertEqual(replace(CLAIM_ANCHOR_RULES, claim_anchor_from=0, prior_anchor_from=0, prior_anchor_reach=0),
                         AUTONOMOUS_AUDIT_RULES)
        self.assertTrue(CLAIM_ANCHOR_RULES.prior_anchor_allowed(12, 11) and CLAIM_ANCHOR_RULES.prior_anchor_allowed(18, 12))
        self.assertFalse(CLAIM_ANCHOR_RULES.prior_anchor_allowed(11, 10) or CLAIM_ANCHOR_RULES.prior_anchor_allowed(19, 12)
                         or CLAIM_ANCHOR_RULES.prior_anchor_allowed(12, 12))
        self.assertEqual([CLAIM_ANCHOR_RULES.audit_anchor_height(h) for h in (1, k - 1, k, k + 1)], [2, k, k, k + 1])
        self.assertFalse(any(rule.claim_anchor_active(1 << 30) for _, rule in RULE_TABLE
                             if rule not in (CLAIM_ANCHOR_RULES, COLOUR_RULES)))
        self.assertEqual(dict(RULE_TABLE)["1b003fb550073a25d2f0ad9d7d4c372097be09f91073b7486c51d917d7b2c4f3"],
                         CLAIM_ANCHOR_RULES)

    def test_colour_rule_from_block_1(self):
        # Alex, 17 Dec 2026 (chain restarted from Beta 116): a finished ticket's audits are available at once, to any
        # miner, from block 1; the audit may anchor on the tip read before the report's block.
        self.assertEqual(dict(RULE_TABLE)["551f12d3bf09cd5a48522b80be1846b2df42713422ef93602ceaf86aaa7437bd"], COLOUR_RULES)
        self.assertEqual(replace(COLOUR_RULES, claim_anchor_from=0, prior_anchor_from=0, prior_anchor_reach=0, ticket_rosettes_from=0,
                                 hourly_tenths_from=0, ticket_move_from=0, ticket_move_back=0,
                                 ticket_closed_first=0, ticket_closed_from=0, timed_prior_anchor_from=0),
                         AUTONOMOUS_AUDIT_RULES)
        self.assertEqual([COLOUR_RULES.audit_anchor_height(h) for h in (1, 2, 9)], [1, 2, 9])
        self.assertTrue(COLOUR_RULES.prior_anchor_allowed(2, 1) and COLOUR_RULES.prior_anchor_allowed(7, 1))
        self.assertFalse(COLOUR_RULES.prior_anchor_allowed(8, 1) or COLOUR_RULES.prior_anchor_allowed(2, 2))

    def test_historical_opening_selected_at_claim_and_weekly_schedule_preserved(self):
        self.assertFalse(any(rule.autonomous_audits_active(HEIGHT) for _, rule in RULE_TABLE
                             if rule not in (AUTONOMOUS_AUDIT_RULES, CLAIM_ANCHOR_RULES, COLOUR_RULES)))
        self.assertEqual(replace(RULES, autonomous_audits_from=0), WEEKLY_AUDIT_RULES)
        self.assertEqual(RULES.audit_pay_seconds, 7 * 86400)
        prior = dict(height=HEIGHT - 1)
        old = reports_in_block(RULES, prior, CHAIN, key, no_owner, no_owner,
                               lambda: vectors.current_opening([(0, bytes(32))] * 100, 34))
        self.assertTrue(old.verify(verify))
        self.assertIs(prepare_inclusion_report(RULES, HEIGHT - 1, lambda: old, curve=None,
                                               lease=None, scientific_root=None, completed_centiles=None,
                                               sign=no_owner), old)
        with self.assertRaises(ValueError):
            recover(coinbase(self.claim, self.root, ()))
        self.assertEqual(recover(dict(height=HEIGHT, tx=[dict(vout=[])])), ())


if __name__ == "__main__":
    unittest.main()
