"""A15 — Un refus d'offre ne termine pas le passage sur les rapports conservés."""
from pathlib import Path
from tempfile import TemporaryDirectory
from types import SimpleNamespace
import json
import unittest

import test_audit_offer_refused as fx


class ContinuePastRefusal(unittest.TestCase):
    def test_second_report_offered_in_the_same_pass_after_stale_first(self):
        with TemporaryDirectory() as folder:
            run = fx.RetainedOffers(folder)
            old = run.state()
            run.refused_seeds.add(old["early_opening"]["anchor"])
            new_path = Path(folder) / "compact-audits" / "next.json"
            identity = bytes(reversed(fx.IDENTITY))
            current = SimpleNamespace(**dict(vars(fx.REPORT), request="2" * 64, identity=identity))
            opening = dict(fx.OPENING, anchor="f" * 64, report=identity[::-1].hex())
            fresh = dict(old, request=current.request, ticket="3" * 64, report_root="5" * 64,
                         early_opening=opening, early_pledge=dict(anchor=opening["anchor"]))
            new_path.write_text(json.dumps(fresh), encoding="utf-8")
            # Supply a fixed enumeration of the two retained reports. Exercise both real offer
            # loops and the normal simulated issuer response, including the rejected seed.
            run.audit._inspect = lambda *a, **kw: [(run.path, old, fx.REPORT, old["early_opening"]),
                                                   (new_path, fresh, current, opening)]
            result = run.audit.prepare_gold_candidates(lambda: False, expected_head=fx.HEAD)
            self.assertIsNotNone(result)
            self.assertEqual(run.offers, [(fx.HEAD, fx.OPENING["report"], fx.OPENING["anchor"]),
                                          (fx.HEAD, opening["report"], opening["anchor"]),
                                          (fx.HEAD, opening["report"], opening["anchor"])])
            self.assertNotIn("open_audit_offer", run.state())
            self.assertEqual(json.loads(new_path.read_text(encoding="utf-8"))["open_audit_offer"],
                             [opening["report"], opening["anchor"]])
