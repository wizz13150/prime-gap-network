"""Two independent refusals. No application or payload is executed."""
import unittest

from incident_updates_common import stage
import test_authenticated_updates as signed
import test_windows_component_install as windows


class A61(unittest.TestCase):
    def test_signed_catalog_chain_and_live_ui_must_agree_before_profile_changes(self):
        channel = signed.UpdateTests()
        channel.setUp()
        self.addCleanup(channel.tearDown)
        channel.manifest['genesis_hash'] = '6' * 64
        channel.publish()
        with self.assertRaisesRegex(stage.StageError, 'genesis_hash'):
            channel.client().refresh(['cpu'])
        channel.manifest['genesis_hash'] = '5' * 64
        channel.publish(version=2)
        receipt = channel.client().prepare(['cpu'])
        self.assertTrue(receipt['publisher_authenticated'])
        f = windows.WindowsProfileTests()
        f.setUp()
        self.addCleanup(f.tearDown)
        old = f.fixture.store.current()
        self.assertEqual(f.fixture.store.context['genesis_hash'], channel.manifest['genesis_hash'])
        f.state['pgn_update_genesis'] = '6' * 64
        with self.assertRaisesRegex(stage.StageError, 'actual owned UI'):
            f.lifecycle()
        self.assertEqual({p: p.read_bytes() for p in f.runtime.iterdir()}, f.backup)
        self.assertEqual(f.fixture.store.current(), old)
