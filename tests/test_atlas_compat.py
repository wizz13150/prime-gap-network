"""V1 compatibility of RPC rows, UI clicks and exact lookup. No service is started."""
from pathlib import Path
import json
import shutil
import subprocess
import unittest

import incident_atlas_compat as probe


def key(i):
    return f"{i:064x}"


def clicks(atlases):
    script = Path(__file__).with_name("atlas_click.mjs")
    rail = probe.native.ROOT / "assets/audit3d/audit_native_rail.mjs"
    data = json.dumps(atlases).encode()
    return json.loads(subprocess.check_output([shutil.which("node") or "node",script,rail],input=data,timeout=10))


OLDER = [1, 51, "aa", 1450, 440]
NEWER = [2, 51, "bb", 1450, 503]
PAIR = dict(ticket=1450, rows=[OLDER, NEWER])
CASES = {
    "member": dict(ticket=1450, rows=[OLDER]),
    "pair": PAIR,
    "reverse": dict(ticket=1450, rows=[[2, 51, "aa", 1450, 440], [1, 51, "bb", 1450, 503]]),
    "tie": dict(ticket=1450, rows=[[8, 51, "cc", 1450, 503], NEWER]),
    "gold": dict(ticket=1450, rows=[[51, 51, "aa", 1450, 440]]),
    "legacy": dict(PAIR, remove_link=True),
    "malformed": dict(PAIR, replace={"audit_request":"invalid"}),
    "null": dict(PAIR, replace={"audit_request":None}),
    "zero": dict(PAIR, replace={"audit_request":key(0)}),
    "same": dict(PAIR, replace={"audit_request":key(51)}),
    "wrong_stage": dict(PAIR, replace={"stage":"pending_audits","audit_request":key(2)}),
    "overlap": dict(rows=[OLDER,[3,55,"cc",1451,500]],replace={"audit_request":key(55)}),
    "duplicate": dict(rows=[OLDER,[3,55,"cc",1451,500]],replace={"audit_request":key(3)}),
    "missing": dict(rows=[OLDER,NEWER],ticket=1449),
}
for field in ("request","ticket_request","miner_script"):
    CASES[field] = dict(PAIR,spoof=field)
for n in (100,101):
    CASES[str(n)] = dict(rows=[OLDER,NEWER]+[[i+1000, i+1000, "cc", i, 450] for i in range(1,n)])
for size in (2472,2473,2514):
    CASES[str(size)] = dict(rows=[[i,i+50000,"af"*size,i,44] for i in range(1,101)],bins=1)


class AtlasV1(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        if not hasattr(cls, "results"):
            cls.results = dict(zip(CASES,probe.run(CASES.values()),strict=True))

    def test_wire_and_projection(self):
        for case, rank, owner in (("member",1,"aa"), ("pair",2,"bb"), ("reverse",1,"bb"), ("tie",2,"bb")):
            with self.subTest(case=case):
                r = self.results[case]
                self.assertEqual((r["invalid"],r["lookup_error"]), ("",""))
                wire, = r["atlas"]["details"]
                self.assertEqual((wire["request"],wire["audit_request"]),(key(51),key(rank)))
                self.assertEqual(wire["miner_script"], owner)
                self.assertEqual([r["summary"]],r["shown"])
                self.assertEqual(r["selection_reads"],1)
                self.assertEqual(r["selections"],[dict(request=key(rank),ticket_number="1450")])
                for detail in (r["summary"],r["lookup"]):
                    self.assertEqual(detail["miner_script"],owner)
                    self.assertEqual(detail["request"],key(rank))
                    self.assertEqual(detail["ticket_request"],key(51))

    def test_gold_and_legacy_rows(self):
        gold = self.results["gold"]
        self.assertNotIn("audit_request",gold["summary"])
        self.assertEqual(gold["summary"]["request"],key(51))
        for case in ("gold","legacy"):
            r = self.results[case]
            self.assertFalse(r["invalid"] or r["lookup_error"])
            self.assertEqual(r["shown"],r["atlas"]["details"])
            self.assertNotIn("audit_request",r["summary"])
            self.assertEqual(r["lookup"]["request"],key(51))

    def test_coverage_and_legend(self):
        pair = self.results["pair"]
        self.assertIn("1 tickets in view · 1 tracked · 1 overlapping assignment · Individual tickets",pair["legend"])
        self.assertEqual(pair["atlas"]["totals"]["audits_passed"],{"tickets": 1,"positions":"250000000000000"})
        self.assertFalse(self.results["missing"]["lookup_error"])
        self.assertNotIn("lookup", self.results["missing"])
        self.assertEqual(self.results["missing"]["selection_reads"],1)
        self.assertEqual(self.results["missing"]["selections"],[])
        for n in (100,101):
            r = self.results[str(n)]
            self.assertFalse(r["invalid"])
            atlas = r["atlas"]
            self.assertEqual(len(atlas["details"]),100)
            self.assertEqual((atlas["tracked_assignments"],atlas["visible_assignments"],atlas["overlapping_assignments"]),(n,n,1))
            self.assertEqual(atlas["details_truncated"],n>100)
            self.assertIn("Coverage groups" if n>100 else "Individual tickets",r["legend"])

    def test_click(self):
        r = self.results["pair"]
        stages = [dict(r["summary"],request=key(2))]
        click, = clicks([dict(r["atlas"],details=r["shown"],ticket_stages=stages)])
        self.assertEqual(click["ticks"], ["#1450"])
        self.assertEqual(click["sent"], [
            dict(event="atlas", action="near", ticket_number="1025"),
            dict(event="atlas", action="inspect", request=key(2), ticket_number="1450"),
        ])

    def test_alias_guard(self):
        for case in ("malformed","null","zero","same","wrong_stage","overlap","duplicate"):
            with self.subTest(case=case):
                self.assertIn("identity", self.results[case]["invalid"])
                self.assertNotIn("shown",self.results[case])
        for case in ("request","ticket_request","miner_script"):
            with self.subTest(case=case):
                self.assertEqual(self.results[case]["lookup_error"],"Ticket changed while searching")
                self.assertNotIn("lookup",self.results[case])

    def test_byte_budget(self):
        # Sizes are measured from the real UniValue writer, including 100 details.
        exact, fallback, excess = (self.results[str(i)] for i in (2472,2473,2514))
        self.assertEqual(exact["bytes"],524288)
        self.assertTrue(all("audit_request" in r for r in exact["atlas"]["details"]))
        self.assertEqual(fallback["bytes"],516188)
        self.assertEqual(len(fallback["atlas"]["details"]),100)
        self.assertTrue(all("audit_request" not in r for r in fallback["atlas"]["details"]))
        self.assertFalse(exact["invalid"] or fallback["invalid"])
        self.assertIn("Atlas byte budget exceeded",excess["rpc_error"])


if __name__ == "__main__":
    unittest.main()
