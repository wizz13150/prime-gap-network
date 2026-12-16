"""Bridge H440 and M20. M19's CPU-only doubles supply GPU traces and the Core RPC."""
from dataclasses import replace
from pathlib import Path
from tempfile import TemporaryDirectory
from types import SimpleNamespace
import unittest
from unittest.mock import patch

import test_m20_deposit as stage
from test_m20_deposit import exp, key, production, rules, samples
from test_autonomous_audits import coinbase
from autonomous_audits import AuditJob, read_inclusion
from autonomous_rounds import AutonomousWorker
from compact_audit_worker import CompactAuditHandoff
from light_ticket_cycle import LightTicketCycle
from relay_open_audits import OpenAuditService


def interval(number):
    lo = 150_000_000_000_000_000_000 + number * 250_000_000_000_000
    return lo, lo + 250_000_000_000_000


class AutonomousProduction(unittest.TestCase):
    def exercise(self, actor):
        original_rules = rules.RULE_TABLE
        setup = stage.ProductionDeposits()
        setup.setUp()
        self.addCleanup(setup.doCleanups)
        fx = setup.fx
        core, gateway = fx.core, fx.f.g
        with patch.object(rules, "RULE_TABLE", original_rules):
            fx.expire()
        active = replace(setup.rules, universal_auditors_from=443)
        self.enterContext(patch.object(rules, "RULE_TABLE", ((exp.CHAIN, active),)))
        request = fx.produce(1478)
        self.assertEqual(fx.inclusion(request)["height"], 441)
        args = setup.templates[-1]
        claim = gateway.tip
        block = coinbase(args[4], args[5], tuple(bytes.fromhex(s) for s in args[14]))
        block.update(hash=claim, height=441, previousblockhash=exp.PARENT)
        placed, = read_inclusion(key, active, 441, exp.CHAIN, claim, exp.PARENT, args[4], args[5],
                                 [(0, bytes.fromhex(s)) for s in args[14]], exp.verify,
                                 lambda report, lease: lease.issued == fx.f.now)
        report = placed.deposit.report
        self.assertEqual(report.request, request)
        self.assertEqual(report.owner, exp.ALICE)

        # The previous worker stops here. Only the canonical block and public RPCs
        # are available to the new service. The old database is used for final observation only.
        fx.service.stop()
        gateway.tip = production.digest({"parent": claim, "beacon": 442})
        core.blocks.append(gateway.tip)
        fx.f.now += 2 * exp.HOUR

        def draw():
            result = core.call("getpgngoldauditdraw", [1478, gateway.tip])
            return dict(result, claim_block=claim, autonomous=True, universal=True,
                        window=active.draw.window(core.height - 442))

        def call(method, params):
            if method == "getblock":
                if params != [claim, 2]:  # the later blocks of this branch carry no report
                    self.assertIn(params[0], core.blocks)
                    return dict(height=core.blocks.index(params[0]) - core.blocks.index(claim) + block["height"],
                                hash=params[0], previousblockhash=claim, tx=[dict(vout=[])])
                return block
            if method == "getpgngoldauditdraw":
                self.assertEqual(params, [1478, gateway.tip])
                return draw()
            if method == "pgnpreviewearlyaudit":
                job = AuditJob.from_draw(active, placed, core.height, draw())
                wire = params[7]
                self.assertTrue(job.verify(key, bytes.fromhex(wire), exp.verify))
                core.receipts[wire] = report, job.draw.beacon
                return dict(answers_verified=True, autonomous_opening_verified=True, request_id=request,
                            report_id=report.identity[::-1].hex(), receipt_hex=wire,
                            challenge_anchor=job.draw.beacon)
            return core.call(method, params)

        gateway.rpc = SimpleNamespace(call=call)
        gateway.open_audits = service = OpenAuditService(
            gateway, handoff=True, autonomous_curve=key,
            autonomous_admits=lambda parent, height, r, lease:
            parent == exp.PARENT and height == 441 and r.request == exp.lane_request(exp.CHAIN, exp.ANCHOR, lease.range))
        self.addCleanup(service.stop)
        client = SimpleNamespace(status=core.head, genesis=exp.CHAIN, exchange_open_audit=fx.exchange)
        cycle = LightTicketCycle(client, actor=actor, actor_script=actor, sign=lambda msg: exp.sign(actor, msg),
                                 state=Path(self.enterContext(TemporaryDirectory())))
        executed, events = [], []

        def gpu(start, end, index):
            self.assertEqual((start, end), interval(1478))
            executed.append(index)
            return list(samples(dict(request_id=request), dict(counts=production.COUNTS)))[index]

        worker = CompactAuditHandoff(cycle, None, fx.verify, events.append,
                                     autonomous=AutonomousWorker(key, gpu, interval))
        service.step()
        self.assertEqual(service.stats["errors"], 0)
        cancelled = iter((False, True))
        tasks = worker.prepare_audits(lambda: next(cancelled, True), 3)
        self.assertEqual(len(tasks), 2, events)
        for task in tasks:
            self.assertTrue(worker.compute(task), events)
        self.assertEqual(len(set(executed)), 8)
        receipt = service.collect(expected_head=gateway.tip)
        self.assertIsNotNone(receipt)
        gateway.tip = production.digest({"parent": gateway.tip, "receipt": receipt})
        core.blocks.append(gateway.tip)
        core.settle(receipt)
        self.assertEqual(fx.inclusion(request)["settlement"], dict(block=gateway.tip, height=443))
        self.assertIsNone(service.collect())
        self.assertEqual(len(fx.f.archive()), 2)

    def test_expired_history_then_gold_owner_offline_peer_alone(self):
        self.exercise(exp.BOB)

    def test_expired_history_then_gold_only_owner_online(self):
        self.exercise(exp.ALICE)


if __name__ == "__main__":
    unittest.main()
