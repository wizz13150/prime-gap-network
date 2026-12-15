"""A60 · The deployer must reject yesterday's trusted startup hash."""
from incident_updates_common import Update, core_package, stage


class Deployment(Update):
    def test_core_neuf_et_empreinte_de_demarrage_perimee(self):
        for platform in ['windows-x86_64', 'linux-x86_64']:
            root, bundle, check = core_package(self.f.root, platform)
            exe = root / 'Core' / bundle['deployment']['executable']
            bundle['deployment']['executable_sha256'] = stage.sha(exe.read_bytes()[:-2] + b'82')
            with self.assertRaisesRegex(stage.StageError, 'startup fingerprint'):
                check()
            bundle['deployment']['executable_sha256'] = stage.sha(exe.read_bytes())
            check()
