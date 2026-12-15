"""C01. The same three reports under winner-only and whole-batch audit rules."""
from dataclasses import replace

from incident_audits_dialogue import Dialogue, OpeningKind, ReportBatch, f, report, subject
from test_report_audits import CHAIN, REPORT_CHAIN, WEEKLY_HOURLY_CHAIN


class AuditScope(Dialogue):
    def replay(self, audit_members):
        height = 25
        block = self.core.move(height)
        self.assertIs(self.a.batches.owned(self.core.at(height - 1)), audit_members)
        rows = [report(n, chain=self.genesis) for n in (62, 60, 61)]
        winner, *members = rows
        batch = ReportBatch(rows, owned=audit_members)
        # Roots generated with the named historical versions of GoldReport and ReportBatch.
        self.assertEqual(batch.root, self.historical_root)
        if audit_members:
            for peer in (self.a, self.b):
                self.batch(peer, members, height, winner)
        else:
            # Old blocks commit all three leaves but provide no owner-bound places.
            self.core.roots[block] = batch.root
            self.core.include(winner, height)
        self.assertEqual(self.core.roots[block], batch.root)

        expected = {subject(winner)}
        if audit_members:
            expected.update(subject(r, False) for r in members)
        self.start(rows, height + 1)
        self.assertEqual(self.transfer(OpeningKind, self.a, self.b), len(expected))
        openings = self.b.open_audits.openings
        self.assertEqual(set(openings), expected)
        self.assertIsNone(openings[subject(winner)][0].place)

        # Reread the relay's persisted proofs. A change of owner affected only
        # the new leaves, while the historical report identity stayed the same.
        reopened = self.peer(f.AUDITOR).batches
        for r in rows:
            position, path = batch.path_for(r.request)
            self.assertEqual(r.batch_root(position, path, owned=audit_members), batch.root)
            other = replace(r, owner=f.OUTSIDER)
            self.assertEqual(other.identity, r.identity)
            self.assertEqual(other.batch_root(position, path, owned=audit_members) != batch.root,
                             audit_members)
            place = reopened.report_place(r.request, r.owner, height, r, strict=True)
            if not audit_members:
                self.assertIsNone(place)
                continue
            self.assertEqual(place, dict(block=block, position=position, path=list(path), height=height))
            self.assertIsNone(reopened.report_place(r.request, r.owner, height, other, strict=True))
            if r != winner:
                self.assertEqual(openings[subject(r, False)][0].place, (block, position, tuple(path)))

        # A first answer alone must never suffice, nor can a receipt be carried twice.
        self.finish(expected)
        self.assertEqual(len(self.core.checked), len(expected))


class Beta71(AuditScope):
    genesis = "1042aed3beff69a19b9aad347c404fb6a3ce7517b69df7f3a7ea67c1369254c5"
    historical_root = "4b52d23ec2a555aee2643e513aa3e907184f04cfeed3c09144dc135ce39d115d"  # b385e8b

    def test_only_gold(self):
        self.replay(False)


class Frontier(AuditScope):
    genesis = CHAIN
    historical_root = "737c2e7661cedffd9a77289ee1a11026da5bb4bd0868d5c23d545d4a72ee149b"  # cfa954e

    def test_only_gold(self):
        self.replay(False)


class Beta85(AuditScope):
    genesis = REPORT_CHAIN
    historical_root = "37e6bec984dbe41b3d1f02598463d429f91bd9474301875933a47c75b572fc29"  # 97fb48c

    def test_gold_and_both_members(self):
        self.replay(True)


class Weekly(AuditScope):
    genesis = WEEKLY_HOURLY_CHAIN
    historical_root = "cd5db72d87e842133c599b7cb113e6b14f7cccd6c82f02cad9d57514e5272f15"  # 63507cf

    def test_gold_and_both_members(self):
        self.replay(True)
