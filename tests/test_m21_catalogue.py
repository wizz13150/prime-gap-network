"""An interrupted Gold keeps its own immutable journal across legitimate reissues."""
import json
import unittest

import test_gold_production_cycle as cycle


class Catalogue(unittest.TestCase):
    def setUp(self):
        self.c = c = cycle.ProductionCycle()
        c.setUp()
        self.addCleanup(c.doCleanups)
        c.expire()
        prepare = c.p.client.planned_gold_batch
        old = prepare.side_effect
        prepare.side_effect = cycle.h440.WorkServiceUnavailable("batch interrupted")
        with self.assertRaisesRegex(cycle.h440.WorkServiceUnavailable, "batch interrupted"):
            c.produce(1478)
        prepare.side_effect = old
        self.journal = c.p.root / "gold-followups" / (c.p.work["request_id"] + ".json")
        self.before = self.journal.read_bytes()

    def test_same_lease_does_not_authorize_reseal(self):
        c = self.c
        j = json.loads(self.before)
        other = cycle.seal_report(c.p.computed, c.p.work)
        with self.assertRaisesRegex(ValueError, "immutable"):
            c.p.miner._retain_gold_followups(c.p.work, other, j["target"], j["commitment"],
                                            j["rosette_root"], j["membership_root"], j["retained_manifest"])
        self.assertEqual(self.journal.read_bytes(), self.before)

    def test_reissue_archives_first_intent_and_preserves_both_seals(self):
        c = self.c
        c.f.now += cycle.exp.HOUR
        c.f.service.window()
        c.produce(1478)
        archive, = self.journal.parent.glob(self.journal.name + ".expired-*")
        self.assertEqual(archive.read_bytes(), self.before)
        a, b = [json.loads(p.read_bytes())["sealed"] for p in (archive, self.journal)]
        self.assertNotEqual(a["report_root"], b["report_root"])
        for sealed in (a, b):
            saved, _ = c.p.miner._retained_report(c.p.work["ticket"], sealed["report_root"])
            self.assertEqual(saved, sealed)
