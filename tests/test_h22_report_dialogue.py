"""Replay H22 from retained worker descriptors without an intervening draw.

The database, peers and transport calls are local fixtures. Native proofs,
scientific results, signatures and Core responses are simulated.
"""
import json
import sqlite3
from contextlib import closing

from incident_audits_dialogue import Dialogue, f, report, subject
from gold_audit_proof import ReportBatch
from self_reservations import lane_request


class ArchiveDialogue(Dialogue):
    def retain_six(self):
        chain = self.genesis
        h = self.core.at(21)
        records, targets = [], []
        with closing(sqlite3.connect(self.a.batches.database)) as db, db:
            for ticket in (27, 71, 102, 76, 51, 92):
                archived = ticket in (27, 71, 92)
                item = report(ticket, request=lane_request(chain, chain, ticket-1),
                              owner=f.OWNER if archived else f.OUTSIDER)
                records.append(item)
                row = [chain, item.request, chain, f'{ticket-1:016x}', 0, item.owner,
                       item.count_root, item.scientific_root, h, 'placeholder']
                self.core.include(item, 22, gold=ticket == 102)
                if archived:
                    evidence = json.dumps(dict(compact_gold_reports=[row], places=[]))
                    db.execute('INSERT INTO expired_self_reports VALUES (?,?,?,?,?,?,?,?,NULL)',
                               (chain, item.request, 'placeholder', 3600, 3601, self.core.at(440), row[3], evidence))
                    targets.append(item)
                else:
                    db.execute('INSERT INTO compact_gold_reports VALUES (?,?,?,?,?,?,?,?,?,?)', row)
        batch = ReportBatch(records, owned=True)
        self.assertEqual([batch.positions[x.request] for x in targets], [0, 1, 5])
        self.core.roots[self.core.at(22)] = batch.root
        return targets

    def test_returning_owner_opens_all_three_and_two_answers_each_reach_the_witness(self):
        targets = self.retain_six()
        self.start(targets, 440)
        expected = {subject(item, False) for item in targets}
        self.assertEqual(set(self.a.open_audits.openings), expected, self.notes)
        self.finish(expected, peer=self.a)
