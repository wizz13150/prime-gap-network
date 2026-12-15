"""D28 · 06, unavailable subtree or duplicate file, simulated at os.walk only."""
import unittest
from unittest.mock import patch
from incident_updates_common import Update, install, stage


class Inventory(Update):
    def setUp(self):
        super().setUp()
        walk = install.os.walk

        def visit(root, *, onerror=None, **kw):
            for path, dirs, names in walk(root, **kw):
                if self.alias and install.Path(path) == self.f.base:
                    names.append('COMPONENTS.JSON')
                yield path, dirs, names
            if not self.alias and onerror:
                onerror(PermissionError('inaccessible'))

        self.accepted = []
        for self.alias in (False, True):
            with patch.object(install.os, 'walk', visit):
                try:
                    digest = install.inventory(self.f.base)[2]
                except (PermissionError, stage.StageError):
                    self.accepted.append(False)
                else:
                    self.assertEqual(digest, self.f.original)
                    self.accepted.append(True)

    @unittest.expectedFailure
    def test_defaut_ouvert_d28_racine_illisible(self):
        self.assertFalse(self.accepted[0], 'Omitted traversal error treated as complete')

    @unittest.expectedFailure
    def test_defaut_ouvert_d28_alias_de_casse(self):
        self.assertFalse(self.accepted[1], 'Duplicate inventory key collapsed')
