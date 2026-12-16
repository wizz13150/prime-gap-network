"""M20. Replay the historical opening at and beyond a later A2 activation.

The relay fixture supplies Core RPC replies, signatures, the count proof and
native job output. No node, network, background worker or persistent state.
"""
from dataclasses import replace
import unittest
from unittest.mock import patch

import test_relay_open_audits as f
from gold_audit_proof import ReportBatch
from gold_chain_rules import WEEKLY_AUDIT_RULES
from horizon_gold_proof import push
from open_gold_audits import OpenGoldAuditOpening, answer, open_audit, reports_in_block
from relay_open_audits import AnswerKind, InvalidScope, OpeningKind, report_wire


class LegacyReplay(unittest.TestCase):
    def setUp(self):
        self.core = f.FakeCore()
        self.core.mine(beacon=False)
        self.height = self.core.height
        self.core.mine(beacon=True)
        self.rules = replace(WEEKLY_AUDIT_RULES, autonomous_audits_from=self.core.height + 1)
        self.enterContext(patch("gold_chain_rules.RULE_TABLE", ((f.CHAIN, self.rules),)))
        self.report = f.report()

    def placement(self, *, member=False):
        other = f.report(f.REQUEST2, 9)
        winner = other if member else self.report
        batch = ReportBatch([self.report, other], owned=True)
        block, parent = self.core.branch[self.height], self.core.branch[self.height - 1]
        signature = f.sign(winner.owner, winner.challenge(parent))
        claim = winner.claim(signature, *batch.path_for(winner.request))
        root = b"\x6a" + push(b"PGN-GOLD-AUDIT-REPORTS-1") + push(bytes.fromhex(batch.root))
        outputs = [dict(value=0, scriptPubKey={"hex": script}) for script in (claim, root.hex())]
        self.block = dict(height=self.height, hash=block, previousblockhash=parent, tx=[dict(vout=outputs)])
        if member:
            position, path = batch.path_for(self.report.request)
            return block, position, tuple(path)
        return None

    def service(self, actor):
        service, *_ = f.node(self.core, actor, handoff=True, challenger=f.FakeChallenger())
        self.addCleanup(service.stop)
        service.autonomous = None  # only the openings signed before the activation are judged here
        return service

    def work(self, service):
        def historical():
            return service.miner_work(service.me, [])

        def from_inclusion():
            return reports_in_block(self.rules, self.block, f.CHAIN, None, f.verify, None, historical)

        page = service.jobs_from_block(self.block, None, None, from_inclusion)
        self.assertEqual(page["open"], [])
        self.assertEqual(page["settled"], [])
        return page["answer"]

    def activate(self):
        self.assertFalse(self.rules.autonomous_audits_active(self.core.height))
        self.core.mine()
        self.assertTrue(self.rules.autonomous_audits_active(self.core.height))
        self.assertFalse(self.rules.autonomous_audits_active(self.block["height"]))

    def test_public_report_and_solo_draw_cannot_replace_missing_opening(self):
        self.placement()
        service = self.service(f.AUDITOR)
        self.core.bootstrap = self.core.solo = True
        self.assertTrue(service.draw(self.report.range_number, f.AUDITOR)["drawn"])
        self.assertEqual(self.work(service), [])
        self.activate()
        with self.assertRaisesRegex(InvalidScope, "another miner"):
            service.miner_work(f.AUDITOR, [report_wire(self.report)])

        # Even with correct sampled counts, a signature from the available
        # miner cannot stand in for the absent owner's acknowledgement.
        def sign_without_owner(actor, message):
            return f.sign(f.AUDITOR if actor == f.OWNER else actor, message)

        forged = open_audit(self.report, f.BEACON, f.CHALLENGER, sign_without_owner, f.FakeCountProof())
        kind = OpeningKind(service)
        self.assertIs(kind.verify(kind.encode(f.CHAIN, forged)), False)
        pair = answer(forged, f.AUDITOR, f.COUNTS.__getitem__, f.sign)
        self.assertIsNone(AnswerKind(service).verify(AnswerKind.encode(f.CHAIN, forged, f.AUDITOR, pair)))
        wire = [{k: a[k] for k in ("slot", "counts", "signature")} for a in pair]
        with self.assertRaisesRegex(InvalidScope, "No opening"):
            service.miner_answers(f.AUDITOR, forged.subject, wire)
        service.step()
        self.assertEqual(self.work(service), [])
        self.assertEqual(kind.pieces(), [])
        self.assertIsNone(service.collect())
        self.assertFalse(any(method == "pgnpreviewearlyaudit" for method, _ in self.core.calls))

    def replay(self, actor, *, member):
        place = self.placement(member=member)
        service = self.service(actor)
        opening = replace(open_audit(self.report, f.BEACON, f.CHALLENGER, f.sign, f.FakeCountProof()),
                          place=place)
        kind = OpeningKind(service)
        data = kind.encode(f.CHAIN, opening)
        self.assertIs(kind.verify(data), True)
        kind.deliver(data)
        before = self.work(service)
        self.activate()
        self.assertEqual(self.work(service), before)
        if actor == f.OWNER:
            self.assertEqual(before, [])
            self.core.bootstrap = self.core.solo = True
            self.core.mine()
        job, = self.work(service)
        held = OpenGoldAuditOpening.from_wire(job["opening"])
        self.assertEqual(held, opening)
        answers = f.worker(actor)(held.audit, job["work"])
        self.assertEqual([a["slot"] for a in answers], [0, 1])
        self.assertEqual(tuple(c for a in answers for c in a["counts"]), opening.sampled_counts())
        wire = [{k: a[k] for k in ("slot", "counts", "signature")} for a in answers]
        if actor == f.OWNER:
            # A change of head between assignment and submission must be
            # checked even when both answers were genuinely signed in solo.
            self.core.bootstrap = self.core.solo = False
            self.core.mine()
            with self.assertRaisesRegex(InvalidScope, "solo bootstrap"):
                service.miner_answers(actor, opening.subject, wire)
            relayed = AnswerKind.encode(f.CHAIN, opening, actor, answers)
            self.assertIs(AnswerKind(service).verify(relayed), False)
            self.assertIsNone(service.collect())
            self.core.bootstrap = self.core.solo = True
            self.core.mine()
            self.assertIs(AnswerKind(service).verify(relayed), True)
        self.assertTrue(service.miner_answers(actor, opening.subject, wire)["accepted"])
        service.step()
        if actor != f.OWNER:
            self.assertIsNone(service.collect())
            self.core.bootstrap = self.core.solo = True
            self.core.mine()
            service.step()
        self.assertEqual(service.collect(expected_head=self.core.head), "ab" * 200)
        previews = [args for method, args in self.core.calls if method == "pgnpreviewearlyaudit" and len(args) == 7]
        self.assertEqual(previews, [[opening.beacon, opening.claim, opening.challenger, opening.nonce,
                                     opening.pledge, opening.opening,
                                     [dict(actor=actor, signature=a["signature"]) for a in answers]]])
        self.assertEqual(self.work(service), [])
        self.core.mine(audited=self.report.range_number)
        self.assertIsNone(service.collect())
        # FakeCore indexes its replies by range. Inspect the input separately
        # so the same answers cannot hide a missing ticket membership proof.
        draws = [args for method, args in self.core.calls if method == "getpgngoldauditdraw"]
        self.assertTrue(any(args[2:3] == [actor] for args in draws))
        expected = (dict(block=self.block["hash"], request_id=self.report.request,
                         report_id=self.report.identity[::-1].hex(), owner=self.report.owner)
                    if member else None)
        for args in draws:
            self.assertEqual(args[0], self.report.range_number)
            self.assertEqual(args[3:], [expected] if member else [])

    def test_opened_before_activation_owner_alone_only_after_core_permission(self):
        self.placement()
        service = self.service(f.OWNER)
        opening = open_audit(self.report, f.BEACON, f.CHALLENGER, f.sign, f.FakeCountProof())
        kind = OpeningKind(service)
        data = kind.encode(f.CHAIN, opening)
        self.assertIs(kind.verify(data), True)
        kind.deliver(data)
        call = self.core.call
        active = False

        def rpc(method, args=None):
            if method == "pgnpreviewearlyaudit" and len(args) == 7:
                self.assertTrue(active)
                self.assertEqual({a["actor"] for a in args[6]}, {f.OWNER})
                self.core.drawn.add(f.OWNER)
            result = call(method, args)
            if method == "getpgngoldauditdraw":
                result.update(universal=active, drawn=active)
            return result

        self.core.call = rpc
        self.rules = replace(self.rules, universal_auditors_from=self.core.height + 2)
        self.enterContext(patch("gold_chain_rules.RULE_TABLE", ((f.CHAIN, self.rules),)))
        active = True
        self.assertEqual(self.work(service), [])  # local rule not yet active
        self.activate()
        active = False
        self.assertEqual(self.work(service), [])  # missing Core permission
        self.core.mine()
        active = True
        job, = self.work(service)
        pair = f.worker(f.OWNER)(opening.audit, job["work"])
        wire = [{k: a[k] for k in ("slot", "counts", "signature")} for a in pair]
        self.assertTrue(service.miner_answers(f.OWNER, opening.subject, wire)["accepted"])
        service.step()
        self.assertEqual(service.collect(), "ab" * 200)

    def test_owner_with_historical_opening(self):
        self.replay(f.OWNER, member=False)

    def test_other_miner_with_historical_opening(self):
        self.replay(f.AUDITOR, member=False)

    def test_nonwinning_ticket_with_historical_opening(self):
        self.replay(f.OWNER, member=True)


if __name__ == "__main__":
    unittest.main()
