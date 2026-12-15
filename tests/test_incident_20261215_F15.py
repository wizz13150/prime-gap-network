"""F15. A replacement beacon must not make previously disclosed counts reusable."""
import unittest
from dataclasses import replace
from incident_audits_dialogue import Dialogue, block, f, report


class BeaconChange(Dialogue):
    def setUp(self):
        super().setUp()
        r = report(1209)
        self.core.include(r, 361)
        self.start([r], 362)
        previous = self.a.open_audits.openings[r.request][0]
        saved = self.archived(previous)
        for i in range(100):
            fork = block(362, f'replacement-{i}')
            candidate = replace(previous, beacon=fork)
            if set(self.archived(candidate)) & saved.keys():
                break
        self.core.chain[362] = fork
        self.a.open_audits.step()
        self.owner.open_audit_round(self.core.head)
        current = self.a.open_audits.openings[r.request][0]
        self.assertEqual(current.beacon, fork)
        self.assertNotEqual(current.seed, previous.seed)
        needed = set(self.archived(current))
        self.assertTrue(saved.keys() & needed)
        counts = {i: f.COUNTS[i] for i in needed - saved.keys()}
        self.accepted = self.verify_answers(current, counts | saved)

    @unittest.expectedFailure
    def test_defaut_ouvert_old_counts_new_signatures(self):
        self.assertFalse(self.accepted)
