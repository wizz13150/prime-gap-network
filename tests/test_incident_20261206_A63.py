"""A63 · A stale file in the internal Core manifest, even with correct EXE."""
from incident_updates_common import Update, core_package, stage


class Sequence82(Update):
    def test_82_sans_changement_de_taille_puis_83(self):
        for platform in ['linux-x86_64', 'windows-x86_64']:
            root, bundle, check = core_package(self.f.root, platform)
            dependency = (root / 'Core/support.bin').read_bytes()
            row = bundle['files'][1]
            row['sha256'] = stage.sha(dependency[:-2] + b'82')
            with self.assertRaisesRegex(stage.StageError, 'descriptor fingerprint'):
                check()
            row['sha256'] = stage.sha(dependency)
            check()
