"""Owner gone before beacon, including ticket 60 in ticket 62's batch.

Only the observed prefixes of requests at H201, H296 and H361 are recorded.
Ticket indices for H201/296 are stand-ins. They are not historical measurements.
"""
import unittest
from incident_audits_dialogue import Dialogue, f, report, OpeningKind, subject, block


class InterruptedOwner(Dialogue):
    def setUp(self):
        super().setUp()
        self.core.move(25)
        member = report(60)
        self.batch(self.b, [member], 25, winner=report(62, owner=f.OUTSIDER))
        self.batch(self.a, [member], 25, winner=report(62, owner=f.OUTSIDER))
        self.expected = {subject(member, False)}
        self.retain(member)
        for h, number, prefix in [(201, 201, 'd4a7214e'), (296, 296, 'dd5c6cc9'), (361, 1209, '7d11a979')]:
            r = report(number, request=prefix.ljust(64,'0'))
            self.core.include(r, h)
            self.retain(r)
            self.expected.add(r.request)
        self.core.move(362)
        self.b.open_audits.step()
        self.assertIsNotNone(self.b.batches.report_place(member.request, member.owner, 362, member))
        self.offline = {j.opening.subject for j in self.miner(self.b, f.AUDITOR).open_audit_round(self.core.head)}

    @unittest.expectedFailure
    def test_defaut_ouvert_owner_shutdown_before_beacon_prevents_audits(self):
        """Even a proof-bearing peer has no work without the opening."""
        self.assertEqual(self.offline, self.expected)

    def test_branch_change_requires_new_beacon_then_peer_can_finish(self):
        miner = self.miner(self.a, f.OWNER)
        miner.open_audit_round(self.core.head)
        self.assertEqual(self.transfer(OpeningKind, self.a, self.b), 4, self.notes)
        moved = '7d11a979'.ljust(64,'0')
        former = self.b.open_audits.openings[moved][0]
        self.core.chain[362] = block(362, 'other')
        for node in self.a, self.b:
            node.open_audits.step()
            self.assertNotIn(moved, node.open_audits.openings)
        miner.open_audit_round(self.core.head)
        self.transfer(OpeningKind, self.a, self.b)
        self.assertNotEqual(former.beacon, self.b.open_audits.openings[moved][0].beacon)
        self.finish(self.expected)
