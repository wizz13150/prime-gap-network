"""Offline update fixtures. Code, process identities and profiles are disposable."""
from pathlib import Path
import json
import sys
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / 'tools'), str(ROOT / 'src/update')]
import build_component_bundle as builder
import stage_component_bundle as stage
import horizon_component_install as install
import test_component_install as fixtures


class Update(unittest.TestCase):
    def setUp(self):
        self.f = fixtures.InstallTests()
        self.f.setUp()
        self.addCleanup(self.f.tearDown)
        self.store = self.f.store

    def interrupt(self, candidate, phase='prepared'):
        """Interrupt the real installer immediately after a durable state change."""
        write = install._write
        journal = self.store.root / 'transaction.json'

        def cut(path, value):
            write(path, value)
            if path == journal and value['state'] == phase:
                raise OSError('test power cut')

        with patch.object(install, '_write', cut), self.assertRaisesRegex(OSError, 'test power cut'):
            self.store.activate(candidate, lambda: True, self.fail, self.fail)
        self.assertEqual(json.loads(journal.read_bytes())['state'], phase)


def core_package(folder, platform):
    """Two files. Stale bytes in either must fail even at the same file size."""
    primary = builder.primary_programs(platform)['core']
    template = 'Core/core-template.json'
    ctx = dict(platform=platform, genesis_hash='5' * 64, network='testnet')
    root = folder / platform
    (root / 'Core').mkdir(parents=True)
    records = []
    for path in [primary, 'Core/support.bin']:
        raw = path.encode() + b'-83'
        (root / path).write_bytes(raw)
        records.append(dict(path=Path(path).name, bytes=len(raw), sha256=stage.sha(raw)))
    deployment = dict(product='PGN Core', genesis_hash=ctx['genesis_hash'],
                      executable=records[0]['path'], executable_sha256=records[0]['sha256'])
    bundle = dict(schema='PGN_CORE_BUNDLE_V1', files=records, deployment=deployment)

    def verify():
        (root / template).write_bytes(json.dumps(bundle).encode())
        builder.validate_core_deployment(root, {primary, template, 'Core/support.bin'}, ctx)
    verify()
    return root, bundle, verify
