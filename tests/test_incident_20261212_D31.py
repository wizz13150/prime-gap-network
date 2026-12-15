"""D31 · 06c, equal Core version cannot replace signed byte identity."""
from types import SimpleNamespace
import unittest
from incident_updates_common import install, stage


class Sequence116(unittest.TestCase):
    def setUp(self):
        self.admitted = []
        for platform, extension in [('windows-x86_64', '.exe'), ('linux-x86_64', '')]:
            context = SimpleNamespace(context={'platform': platform})
            core = dict(id='core', version='1.0.23', abi='catalogue')
            gpu = dict(id='gpu', version='1.0.59', dependencies=[dict(core)], files=[])
            files = [dict(path='pgn-core' + extension, bytes=2, sha256=stage.sha(b'AB')),
                     dict(path='core-template.json', bytes=3, sha256=stage.sha(b'cfg'))]
            signed = [dict(row, path='payload/core/Core/' + row['path']) for row in files]
            new = dict(release_version='1.0', network='testnet',
                       components=[dict(core, files=signed, dependencies=[]), gpu])

            def merge(installed, selected):
                old = dict(components=[dict(id='core', version='1.0.23', files=installed)])
                return install.CohortStore._merged_preparation(context, old, new, selected)[0]
            self.assertEqual(len(merge(files[::-1], {'gpu'})['components']), 2)
            for stale in ([dict(files[0], sha256=stage.sha(b'CD')), files[1]], files[:1],
                          [files[0], dict(files[1], bytes=50)]):
                self.assertEqual(merge(stale, {'gpu', 'core'})['components'][0]['files'], files)
                try:
                    merge(stale, {'gpu'})
                except stage.StageError:
                    continue
                self.admitted.append((platform, stale))

    @unittest.expectedFailure
    def test_defaut_ouvert_d31_coeur_de_meme_version_aux_octets_differents(self):
        self.assertEqual(self.admitted, [])
