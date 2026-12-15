"""D27 · 06, interrupted first selector must not block a clean retry."""
from unittest.mock import patch
import unittest
from incident_updates_common import Update, install, stage


class Selector(Update):
    def setUp(self):
        super().setUp()
        root = self.f.root / 'new-install'
        args = root, self.f.base, self.f.context, self.f.context_sha
        with patch.object(install, '_write', side_effect=OSError('cut')), self.assertRaisesRegex(OSError, 'cut'):
            install.CohortStore.initialize(*args)
        try:
            self.after_retry = install.CohortStore.initialize(*args).current()['cohort']
        except stage.StageError as error:
            self.assertIn('Installation store already exists', str(error))
            self.assertFalse((root / 'current.json').exists())
            self.after_retry = None

    @unittest.expectedFailure
    def test_defaut_ouvert_d27_nouvel_essai_apres_coupure(self):
        self.assertEqual(self.after_retry, str(self.f.base), 'Store retained without a current selector')
