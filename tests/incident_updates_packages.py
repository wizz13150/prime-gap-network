"""Inert UI images assembled by the real component builder. No executable runs."""
from pathlib import Path
import json
import io
import unittest
import zipfile

from incident_updates_common import builder, stage
import test_authenticated_updates as signed

WIN, LINUX = 'windows-x86_64', 'linux-x86_64'
FRESH = b'rev=b127123;close=wait'
STALE = b'rev=b834768;close=skip'


class Package(unittest.TestCase):
    def setUp(self):
        self.f = signed.UpdateTests()
        self.f.setUp()
        self.addCleanup(self.f.tearDown)
        self.root = self.f.root
        elf = bytearray(256)
        elf[:6], elf[18:20] = b'\x7fELF\x02\x01', b'\x3e\x00'
        self.header = {WIN: self.f.pe, LINUX: bytes(elf)}

    def assembled(self, platform, source=FRESH, *, image=None):
        folder = self.root / platform
        folder.mkdir(exist_ok=True)
        name = builder.primary_programs(platform)['ui']
        data = self.header[image or platform] + source
        (folder / name).write_bytes(data)
        record = dict(path=name, bytes=len(data), sha256=stage.sha(data))
        inventory = dict(schema='PGN_COMPONENT_MANIFEST_V1', network='testnet', platform=platform,
                         components=[dict(id='ui', version='1.0.75', files=[record])])
        (folder / 'components.json').write_text(json.dumps(inventory), encoding='utf-8')
        context = self.root / (platform + '.json')
        context.write_text(json.dumps(dict(self.f.context, platform=platform)), encoding='utf-8')
        return folder, context, 136, '1.0.75', 'qa.abi'

    def sign_and_prepare(self, args):
        package, receipt = builder.build_in_memory(*args)
        f = self.f
        f.context, f.context_sha = stage.read_context(args[1])
        f.manifest = receipt['manifest']
        primary = f.manifest['components'][0]['primary']
        with zipfile.ZipFile(io.BytesIO(package)) as z:
            f.pe = z.read(primary)
        f.publish(version=136)
        prepared = f.client().prepare(['ui'])
        self.assertTrue(prepared['publisher_authenticated'])
        self.assertFalse(prepared['process_control_performed'])
        return (Path(prepared['stage']) / primary).read_bytes()
