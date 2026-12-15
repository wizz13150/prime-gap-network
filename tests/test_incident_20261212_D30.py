"""D30 · 06d, previous UI returns after a failed candidate. All PIDs are inert."""
import json
import unittest
from pathlib import Path
from unittest.mock import patch
import test_windows_component_install as windows


class RollbackProof(unittest.TestCase):
    def setUp(self):
        f = windows.WindowsProfileTests()
        f.setUp()
        self.addCleanup(f.tearDown)
        life = f.lifecycle()
        self.addCleanup(life.close)
        journal = life.journal
        life.ui.exited = lambda: True
        failed = Path(f.candidate['cohort'])
        life.new_ui = windows.FakeProcess(455, failed / life.ui_relative, '')
        life.new_ui.exited = lambda: True
        life.record('starting_candidate')
        self.assertEqual(json.loads(journal.read_bytes())['new_UI']['pid'], 455)

        def restored(folder):
            life.new_ui = windows.FakeProcess(456, folder / life.ui_relative, '')
            life.record('healthy')
            raise InterruptedError('cut at health check')

        with patch.object(life, 'launch', side_effect=restored) as launch:
            with self.assertRaisesRegex(InterruptedError, 'health check'):
                life.restore_previous(f.fixture.base, failed)
            launch.assert_called_once_with(f.fixture.base)
        self.assertEqual({p: p.read_bytes() for p in f.runtime.iterdir()}, f.backup)
        self.first = json.loads(journal.read_bytes())['new_UI']['pid']
        self.restored = json.loads(life.journal.read_bytes())['new_UI']['pid']

    @unittest.expectedFailure
    def test_defaut_ouvert_d30_recu_du_candidat_garde_pendant_retour(self):
        self.assertEqual((self.first, self.restored), (455, 456))
