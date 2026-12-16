"""Inert UI images assembled by the real component builder. No executable runs."""
from pathlib import Path
import json
import io
import unittest
import zipfile

from incident_updates_common import builder, stage
import test_authenticated_updates as signed
import check_ui_provenance as provenance

WIN, LINUX = 'windows-x86_64', 'linux-x86_64'
FRESH = b'rev=b127123;close=wait'
STALE = b'rev=b834768;close=skip'

def build_records(root, genesis, version, windows, ubuntu, revision="b"*40):
    """Fixtures from the build inputs, never the inventory or the candidate ZIP."""
    log, receipt = root / (revision+".log"), root / (revision+".json")
    log.write_text(f"source {revision}\nPGN_GOLD_TESTNET_GENESIS:STRING={genesis}\n"
                   f"{stage.sha(windows)} *PGN-Horizon.exe\nCONSTRUCTION ET TESTS REUSSIS : {revision[:7]}\n")
    receipt.write_text(json.dumps(dict(commit=revision, genese=genesis, fichiers={
        "PGN-Horizon": dict(octets=len(ubuntu), sha256=stage.sha(ubuntu))})))
    return provenance.UiRelease(revision, version, log, receipt)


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

    def evidence(self, source=FRESH):
        return build_records(self.root, self.f.context["genesis_hash"], "1.0.75",
                             self.header[WIN]+source, self.header[LINUX]+source,
                             "b"*40 if source == FRESH else "a"*40)

    def sign_and_prepare(self, args, **options):
        package, receipt = builder.build_in_memory(*args, **options)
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
