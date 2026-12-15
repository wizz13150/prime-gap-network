"""F14. The verifier must distinguish published data from verifier-side computation."""
import unittest
from incident_audits_dialogue import Dialogue, report


class PublishedSample(Dialogue):
    def setUp(self):
        super().setUp()
        r = report(1209)
        self.core.include(r, 361)
        self.start([r], 362)
        opening = self.a.open_audits.openings[r.request][0]
        public = self.archived(opening)
        self.assertEqual(len(public), 8)
        self.accepted = self.verify_answers(opening, public)

    @unittest.expectedFailure
    def test_defaut_ouvert_published_sample_alone_must_not_qualify(self):
        self.assertFalse(self.accepted)
