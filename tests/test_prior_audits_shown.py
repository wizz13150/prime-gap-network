"""The audits of finished tickets show before any block holds them (Alex, 16 Dec 2026), on the real ticket page.

Testnet 551f12d3, block 31, WIZZ: a single miner, no block for 30 minutes, seven finished tickets. The node held their
answers and sent them with each page, but without `issued`: Horizon refused the whole page ("Audit slot or issue height
invalid") and kept the last one it had accepted, all orange. Real miner, real node service, Horizon's own page check.
"""
from contextlib import closing
from dataclasses import replace
from pathlib import Path
import sqlite3
from tempfile import TemporaryDirectory
from types import SimpleNamespace
import unittest
from unittest.mock import patch

import test_m20_autonomous as m20
from autonomous_deposit import Deposit
from incident_ticket_keys import probe
from planned_work_gateway import PlannedWorkGateway

m = m20.m
TICKETS = 3


class PriorAuditsShown(unittest.TestCase):
    miner, restart = m20.BlockAuditTests.miner, m20.BlockAuditTests.restart

    @classmethod
    def setUpClass(cls):
        cls.reports = {}
        for number in range(TICKETS):
            script = m.submit(number, False).script
            cls.reports[number] = SimpleNamespace(
                script=script, report=Deposit.read(m.CHAIN, script, m.key, m.verify).report)

    def setUp(self):
        self.rules = replace(m.RULES, universal_auditors_from=m.HEIGHT, claim_anchor_from=1, prior_anchor_from=1,
                             prior_anchor_reach=6)
        self.enterContext(patch("gold_chain_rules.RULE_TABLE", ((m.CHAIN, self.rules),)))
        self.calls, self.events = [], []
        self.blocks = {m.HEIGHT: m.vectors.beacon(68)}
        self.height = m.HEIGHT
        folder = Path(self.enterContext(TemporaryDirectory()))
        self.restart()
        self.database = folder / "publications.sqlite"
        self.gateway.gold_settlement = SimpleNamespace(database=str(self.database))
        with closing(sqlite3.connect(self.database)) as db, db:
            db.execute("""CREATE TABLE compact_gold_deposits (genesis TEXT, request_id TEXT, report_id TEXT,
                          proof TEXT, deadline INTEGER, script BLOB)""")
            for row in self.reports.values():
                r = row.report
                db.execute("INSERT INTO compact_gold_deposits VALUES(?,?,?,?,?,?)",
                           (m.CHAIN, r.request, r.identity[::-1].hex(), "", 1 << 40, row.script))

    def head(self):
        return dict(ready=True, head_hash=self.blocks[self.height], head_height=self.height)

    def rpc(self, method, args):
        if method == "getblockhash":
            return self.blocks[args[0]]
        if method == "getblock":  # no block holds a report
            height = next(h for h, block in self.blocks.items() if block == args[0])
            return dict(height=height, hash=args[0], previousblockhash=self.blocks.get(height - 1, m.PARENT),
                        tx=[dict(vout=[])])
        self.assertEqual(method, "getpgngoldpriordraw")
        self.assertEqual(args[1], self.head()["head_hash"])
        r = self.reports[args[0]].report
        self.assertEqual(args[2:], [r.request, r.identity[::-1].hex(), r.owner])
        lo, hi = m.interval(args[0])
        identity = r.identity[::-1].hex()
        return dict(autonomous=True, prior=True, audited=False, owner=r.owner, request_id=r.request,
                    report_id=identity, start=str(lo), end=str(hi), beacon=args[1], solo=True, bootstrap=True,
                    seed=m.open_audit_seed(r.chain, args[1], r.request, identity), ranked=[],
                    window=self.rules.draw.window(0))

    def page(self):
        """The ticket page this node sends: one row per finished ticket, in no block yet."""
        self.service.step()
        self.assertEqual(self.service.stats["errors"], 0)
        leases, reports = [], []
        for number, row in self.reports.items():
            r = row.report
            key, root = f"{number + 1:064x}", r.identity[::-1].hex()
            leases.append(dict(request=key, ticket_request=r.request, miner_script=r.owner, report_root=root,
                               ticket_number=str(number + 1), state="report_submitted", source="gateway_pending",
                               report_staged=True))
            reports.append(dict(request_id=key, report_root=root, miner_script=r.owner, scientific_accepted=False,
                                source="gateway_pending"))
        head = self.head()
        view = dict(schema="PGN_WORK_VIEW_V1", kind="tickets", offset=0, limit=100, reports=reports, audits=[],
                    state=dict(genesis=m.CHAIN, height=head["head_height"], bestblockhash=head["head_hash"],
                               leases=leases, lease_offset=0, active_lease_count=len(leases)))
        PlannedWorkGateway._show_autonomous_audits(SimpleNamespace(open_audits=self.service), view)
        return view

    def states(self, view):
        audits = {row["request_id"]: row for row in view["audits"]}
        return [[job["state"] for job in audits.get(lease["request"], {}).get("jobs", ())]
                for lease in view["state"]["leases"]]

    def run_the_miner(self):
        """Its audits before each ticket, three at most, until none is left. Every page it meets on the way."""
        worker, pages = self.miner(m.OWNER), [self.page()]
        while tasks := worker.open_audit_round(self.head()["head_hash"]):
            pages.append(self.page())
            for task in tasks:
                self.assertTrue(worker.compute(task), self.events)
            pages.append(self.page())
            self.assertLess(len(pages), 20)
        return pages

    def test_a_single_miner_and_no_block(self):
        pages = self.run_the_miner()
        self.assertEqual(self.states(pages[0]), [[]] * TICKETS, "orange until a miner takes an audit")
        self.assertEqual(sum(s.count("assigned") for s in self.states(pages[1])), 3, "violet, three at most")
        self.assertEqual(self.states(pages[-1]), [["committed"] * 2] * TICKETS, "blue, without any block")
        self.assertEqual(len(self.calls), 8 * TICKETS, "each audit is computed once")
        # Horizon's own check, compiled from its source, on each of these pages.
        for page, shown in zip(pages, probe([dict(mode="page", page=page) for page in pages]), strict=True):
            self.assertEqual(shown["error"], "")
            self.assertEqual([[job["state"] for audit in row["audits"] for job in audit["jobs"]]
                              for row in shown["rows"]], self.states(page))

    def test_the_issue_block_stays_the_one_that_drew_them(self):
        self.run_the_miner()
        drawn = self.height
        self.height += 1
        self.blocks[self.height] = m.vectors.beacon(69)
        page = self.page()
        self.assertEqual(self.states(page), [["committed"] * 2] * TICKETS, "a new block loses no answer")
        self.assertEqual({job["issued"] for audit in page["audits"] for job in audit["jobs"]}, {drawn})


if __name__ == "__main__":
    unittest.main()
