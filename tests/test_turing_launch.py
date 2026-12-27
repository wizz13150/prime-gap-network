"""CPU-only checks of Horizon's Turing launch admission."""

from pathlib import Path
import sys
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / path) for path in (
    'src/engine/runtime_host', 'src/engine/gold', 'src/engine/shared_composite',
    'src/engine/cpu_auditor/shared_service', 'src/protocol',
)]

import desktop_light_worker as desktop
import horizon_engine_host as host
import horizon_hardware_probe as hardware
import horizon_network_worker as network


CARD = 'GPU-75000000-0000-0000-0000-000000000075'


class TuringLaunchTests(unittest.TestCase):
    def engine(self, architecture, ceiling=16):
        probe = self.enterContext(patch.object(hardware, 'turing_profile_for_gpu', return_value=ceiling))
        self.enterContext(patch.object(host, 'state_path'))
        self.enterContext(patch.object(host, 'Manager'))
        self.enterContext(patch.object(host, 'PrimeProof'))
        self.enterContext(patch.object(host, 'ArtifactLease'))
        self.enterContext(patch('horizon_archive_lane.ArchiveLane'))
        engine = host.EngineService(ROOT, ROOT, CARD, architecture)
        self.addCleanup(engine.close)
        return engine, probe

    def test_turing_controller_carries_ceiling_across_tickets(self):
        engine, probe = self.engine(75)
        profiles = [(16, ROOT / 'prime-gap-worker-sm75-k16'), (8, ROOT / 'prime-gap-worker-sm75-k8')]
        with patch.object(host, 'qualified_workers', return_value=profiles) as qualify:
            self.assertEqual(engine.workers(), profiles)
            self.assertEqual(engine.workers(), profiles)
            self.assertEqual(qualify.call_count, 2)
            qualify.assert_called_with(ROOT, 75, max_profile_k=16)
        probe.assert_called_once_with(ROOT, CARD)
        self.assertEqual(engine.environment['CUDA_VISIBLE_DEVICES'], CARD)

    def test_legacy_controller_uses_existing_inventory_without_turing_probe(self):
        for architecture in (86, 89, 120):
            with self.subTest(architecture=architecture):
                engine, probe = self.engine(architecture)
                with patch.object(host, 'qualified_workers') as qualify:
                    engine.workers()
                qualify.assert_called_once_with(ROOT, architecture)
                probe.assert_not_called()

    def test_installed_hardware_command_qualifies_against_its_bundle(self):
        bundle = ROOT / 'EngineRuntime'
        for name in ('horizon-engine-host.exe', 'horizon-engine-host'):
            with self.subTest(executable=name):
                executable = bundle / 'network' / name
                with patch.object(sys, 'argv', [str(executable), '--hardware']), \
                     patch.object(sys, 'frozen', True, create=True), patch.object(sys, 'executable', str(executable)), \
                     patch.object(hardware, 'main', return_value=0) as hardware_main:
                    self.assertEqual(host.main(), 0)
                hardware_main.assert_called_once_with(bundle=bundle)

    def test_unqualified_turing_never_constructs_native_owner(self):
        with patch.object(host, 'state_path'), \
             patch.object(hardware, 'turing_profile_for_gpu', side_effect=ValueError('No qualified optimized engine')), \
             patch.object(host, 'Manager') as owner:
            with self.assertRaisesRegex(ValueError, 'No qualified optimized engine'):
                host.EngineService(ROOT, ROOT, CARD, 75)
        owner.assert_not_called()

    def test_turing_network_command_passes_device_and_architecture(self):
        args = ['engine-host', '--network', '--bundle', str(ROOT), '--state-root', 'inert-test-state',
                '--gpu', CARD, '--architecture', '75', '--rpc-port', '49152', '--cookie', 'inert-test-auth',
                '--genesis', 'fixture', '--wallet', 'fixture', '--reward', 'fixture',
                '--proof-builder', 'inert-test-proof']
        with patch.object(sys, 'argv', args), patch.object(network, 'NetworkWorker') as controller:
            self.assertEqual(network.main(), 0)
        self.assertEqual(controller.call_args.args[0].architecture, 75)
        self.assertEqual(controller.call_args.args[0].gpu, CARD)
        controller.return_value.run.assert_called_once_with()

    def test_light_miner_refuses_unqualified_turing_before_connecting(self):
        args = ['light-worker', '--bundle', str(ROOT), '--state-root', 'inert-test-state', '--genesis', 'fixture']
        env = {'PGN_HORIZON_LIGHT_LOCAL_GPU': CARD, 'PGN_HORIZON_LIGHT_LOCAL_ARCH': '75'}
        with patch.object(sys, 'argv', args), patch.dict(desktop.os.environ, env, clear=True), \
             patch.object(hardware, 'turing_profile_for_gpu', side_effect=ValueError('Unqualified Turing image')) as probe, \
             patch.object(desktop, 'record_worker_failure') as failure, patch.object(desktop, 'LightWorkClient') as client:
            self.assertEqual(desktop.main(), 1)
        probe.assert_called_once_with(ROOT, CARD)
        self.assertEqual(str(failure.call_args.args[1]), 'Unqualified Turing image')
        client.assert_not_called()


if __name__ == '__main__':
    unittest.main()
