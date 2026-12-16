"""M20. Real miner, transport validation, SQLite and template assembly, offline."""
from dataclasses import replace
from hashlib import sha256
import sqlite3
import unittest
from unittest.mock import patch

import test_gold_production_cycle as production
import test_expired_self_reports as exp
import test_relay_reports as relay
from test_autonomous_audits import key
from autonomous_audits import read_inclusion
from autonomous_deposit import Deposit
from compact_audit_worker import compact_report_path, read_state
import gold_chain_rules as rules
from light_ticket_cycle import prepare_inclusion_report
from planned_gold_settlement import PlannedGoldSettlement


def samples(work, computed):
    for i, count in enumerate(computed["counts"]):
        yield int(count), sha256(bytes.fromhex(work["request_id"]) + bytes([i])).digest()


class DepositPeer(relay.Node):
    """Same relay and message pump as the report tests, without the legacy audit broker."""
    def __init__(self, gateway, clock):
        self.gateway = gateway
        gateway.planned_report = gateway.gold_settlement.stage_report
        self.core = relay.MeshCore()
        self.router = relay.ReplyRouter(self.core)
        self.relay = relay.NeighbourRelay(self.core, self.router, lambda: None)
        self.reports, = relay.register_report_kinds(self.relay, gateway)
        self.reports.clock = clock


class ProductionDeposits(unittest.TestCase):
    def setUp(self):
        self.fx = fx = production.ProductionCycle()
        fx.setUp()
        self.addCleanup(fx.doCleanups)
        self.rules = replace(rules.rules_for(exp.CHAIN), autonomous_audits_from=441)
        self.enterContext(patch.object(rules, "RULE_TABLE", ((exp.CHAIN, self.rules),)))
        self.f = f = fx.f
        self.p = p = fx.p
        self.restart()
        p.miner.autonomous_curve = key
        p.miner.completed_centiles = samples
        p.client.stage_compact_report.side_effect = self.stage
        self.templates = []
        self.original = f.g._call
        f.g._call = self.call

    def restart(self):
        f = self.f
        f.g.gold_settlement = f.settlement = PlannedGoldSettlement(
            f.g, f.path, autonomous_curve=key, autonomous_verify=exp.verify,
            autonomous_admits=lambda parent, height, report, lease:
            (parent, height) == (f.g.tip, self.fx.core.height + 1)
            and report.request == exp.lane_request(exp.CHAIN, exp.ANCHOR, lease.range))
        self.fx.fixture.batch = f.settlement.batches

    def stage(self, anchor, parent, report, signature, **options):
        result = self.fx.reader.stage_compact_report(anchor, parent, report, signature, **options)
        self.fx.core.reports[report.request] = report
        return result

    def call(self, method, args):
        if method == "getpgnscientifictemplate":
            self.templates.append(args)
            if args[10] is not None:
                raise exp.CoreObservationError("Deferred witness")
        return self.original(method, args)

    def ordinary(self, number):
        piece = exp.reservation(number)
        sent = prepare_inclusion_report(
            self.rules, 441, None, curve=key, lease=piece, scientific_root="55"*32,
            completed_centiles=samples(dict(request_id=piece.request), dict(counts=production.COUNTS)),
            sign=exp.sign, parent=exp.PARENT)
        report = Deposit.read(exp.CHAIN, sent.script, key, exp.verify).report
        return dict(self.f.payload(piece), count_root=report.count_root,
                    signature=sent.winner_signature, deposit=sent.script.hex())

    def test_batch_survives_restart_and_fallback(self):
        ordinary = self.ordinary(1466)
        self.f.settlement.stage_report(ordinary)
        self.restart()
        with patch.object(self.fx.service, "collect", return_value="ab"):
            request = self.fx.produce(1478)
        first, retry = self.templates
        self.assertEqual(first[14], retry[14])
        self.assertIsNone(retry[10])
        self.assertIn(ordinary["deposit"], retry[14])
        state = read_state(compact_report_path(self.p.root, request))
        self.assertIn(state["deposit"], retry[14])
        self.assertFalse({"salts", "early_proof", "traces"} & state.keys())
        placed = read_inclusion(key, self.rules, 441, exp.CHAIN, self.f.g.tip, exp.PARENT,
                                retry[4], retry[5], [(0, bytes.fromhex(s)) for s in retry[14]],
                                exp.verify, lambda report, lease: lease.issued == exp.ISSUE)
        self.assertEqual({p.deposit.report.range_number for p in placed}, {1466, 1478})

    def test_a_gold_sealed_before_the_activation_still_gets_its_block(self):
        """Private chain, 16 Dec 2026: a report staged just before the activation, in no block yet, was refused for
        ever after it. Its Gold was lost and held back every later one."""
        before = replace(self.rules, autonomous_audits_from=442)
        with patch.object(rules, "RULE_TABLE", ((exp.CHAIN, before),)), \
                patch.object(self.p.miner, "_submit_first_gold", side_effect=exp.CoreObservationError("no block yet")):
            with self.assertRaises(exp.CoreObservationError):
                self.fx.produce(1478)
        path = compact_report_path(self.p.root, self.p.work["request_id"])
        first = read_state(path)
        self.assertNotIn("deposit", first)
        self.assertIn("early_proof", first)
        answer = self.fx.fixture.publish()
        self.assertTrue(answer["accepted"])
        state = read_state(path)
        self.assertIn(state["deposit"], self.templates[-1][14])
        self.assertEqual({k: first[k] for k in ("ticket", "assigned_ticket", "report_root", "scientific_root")},
                         {k: state[k] for k in ("ticket", "assigned_ticket", "report_root", "scientific_root")})
        kept, = path.parent.glob(path.name + ".superseded-*")
        self.assertEqual(read_state(kept), first)

    def test_relay_then_restart_and_place_without_origin(self):
        # A and B have different SQLite stores and share only the branch and the signed piece.
        path = "file:m20-source?mode=memory&cache=shared"
        source_db = sqlite3.connect(path)
        self.addCleanup(source_db.close)
        clock = lambda: self.f.now
        origin = exp.Gateway(path, clock)
        core = production.Core(origin)
        origin._head, origin._call = core.head, core.call
        origin.gold_settlement = PlannedGoldSettlement(
            origin, path, autonomous_curve=key, autonomous_verify=exp.verify,
            autonomous_admits=self.f.settlement.autonomous_admits)
        a, b = DepositPeer(origin, clock), DepositPeer(self.f.g, clock)
        relay.link(a, b, 1, 2)
        payload = self.ordinary(1466)
        a.gateway.planned_report(payload)
        piece = relay.encode_report(exp.CHAIN, payload)
        self.assertEqual(a.reports.pieces(), [piece])
        self.assertEqual(b.reports.pieces(), [])
        raw = bytearray.fromhex(payload["deposit"])
        raw[-1] ^= 1
        for bad in ({k:v for k,v in payload.items() if k != "deposit"}, dict(payload, deposit=raw.hex())):
            self.assertIs(b.reports.verify(relay.encode_report(exp.CHAIN, bad)), False)
        self.assertEqual(b.reports.pieces(), [])
        relay.TravelTest.travel(a, b)
        self.assertEqual(b.relay.stats["report_in"], 1)
        self.assertEqual(b.reports.pieces(), [piece])
        source_db.close()
        self.restart()
        restarted = relay.ReportKind(self.f.g, clock=clock)
        self.assertEqual(restarted.pieces(), [piece])
        self.fx.produce(1478)
        self.assertIn(payload["deposit"], self.templates[-1][14])
        self.assertEqual(restarted.pieces(), [])
        self.assertEqual(restarted.verify(piece), relay.STALE)

    def test_stage_rejects_missing_different_or_historical_deposit(self):
        payload = self.ordinary(1466)
        for bad in ({k:v for k,v in payload.items() if k != "deposit"},
                    dict(payload, deposit=self.ordinary(1478)["deposit"])):
            with self.assertRaises(exp.InvalidScope):
                self.f.settlement.stage_report(bad)
        with patch.object(rules, "RULE_TABLE", ((exp.CHAIN, replace(self.rules, autonomous_audits_from=442)),)):
            with self.assertRaises(exp.InvalidScope):
                self.f.settlement.stage_report(payload)
        self.assertEqual(self.f.db.execute("SELECT COUNT(*) FROM compact_gold_reports").fetchone()[0], 0)

    def test_expiry_removes_deposit_and_invalidates_frozen_membership(self):
        payload = self.ordinary(1466)
        reports = relay.ReportKind(self.f.g, clock=lambda: self.f.now)
        reports.watch(self.f.settlement.stage_report)(payload)
        wire = relay.encode_report(exp.CHAIN, payload)
        self.assertEqual(reports.pieces(), [wire])
        piece = exp.reservation(1466)
        root = self.f.batch(piece)
        self.f.now = piece.deadline
        self.assertEqual(reports.pieces(), [])
        self.assertEqual(reports.verify(wire), relay.STALE)
        self.f.service.window()
        self.assertEqual(self.f.db.execute("SELECT COUNT(*) FROM compact_gold_deposits").fetchone()[0], 0)
        with self.assertRaises(exp.InvalidScope):
            list(self.f.settlement.batches.deposit_rows((exp.CHAIN, exp.PARENT, piece.request), root))
        with self.assertRaises(exp.InvalidScope):
            self.f.settlement.stage_report(payload)

    def test_batch_is_bound_to_parent_assignment_and_exact_deposit(self):
        payload = self.ordinary(1466)
        self.f.settlement.stage_report(payload)
        piece = exp.reservation(1466)
        root = self.f.batch(piece)
        report = Deposit.read(exp.CHAIN, bytes.fromhex(payload["deposit"]), key, exp.verify).report
        claim = report.claim(payload["signature"])
        template = self.f.settlement._deposit_template
        self.assertEqual(template(exp.PARENT, 441, piece.request, claim, root), [payload["deposit"]])
        with self.assertRaises(exp.InvalidScope):
            template(exp.FORK, 441, piece.request, claim, root)
        with self.assertRaises(exp.InvalidScope):
            template(exp.PARENT, 442, piece.request, claim, root)
        with self.f.db:
            self.f.db.execute("UPDATE compact_gold_deposits SET script=zeroblob(length(script))")
        with self.assertRaises(exp.InvalidScope):
            template(exp.PARENT, 441, piece.request, claim, root)
