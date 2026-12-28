"""Exercise the standard host parser and source choice. No device, process, socket or job."""
from contextlib import redirect_stderr, redirect_stdout
from io import StringIO
import json
import os
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch, MagicMock

ROOT = Path(__file__).resolve().parents[1]
for segment in ("src/engine/runtime_host", "src/engine/gold", "src/engine/cpu_auditor/shared_service",
                "src/engine/shared_composite", "src/protocol"):
    sys.path.insert(0, str(ROOT / segment))


class PSEntryPoints(unittest.TestCase):
    def setUp(self):
        import horizon_engine_host as host
        import horizon_network_worker as network
        import horizon_scientific_bundle as bundle

        self.main = host.main
        self.bundle = Path(self.enterContext(tempfile.TemporaryDirectory()))
        self.descriptor = self.bundle / bundle.DESCRIPTOR
        self.state = self.bundle / "state"
        self.engine = MagicMock(name="no_engine")
        self.cpu = MagicMock(name="no_cpu")
        self.enterContext(patch.object(bundle, "_UNPROTECTED_SAID", set()))
        self.enterContext(patch.object(host, "EngineService", self.engine))
        self.enterContext(patch.object(network, "EngineService", self.engine))
        self.enterContext(patch("horizon_cpu_source.CpuOnlyNormalSource", self.cpu))
        self.enterContext(patch("horizon_cpu_bridge.LogicalMinerCpuResources", side_effect=lambda src, *_: src))
        for name in ("PublicProfile", "CoreRpc", "NetworkAudits", "AdmissionMonitor"):
            self.enterContext(patch.object(network, name))
        self.run_loop = self.enterContext(patch.object(network.NetworkWorker, "run"))
        self.enterContext(patch.dict(os.environ, {"PGN_ENGINE_QUIET_PROGRESS": "1", "PGN_PRIVATE_OWNER_BOOTSTRAP": ""}))
        self.err, self.out = StringIO(), StringIO()
        self.enterContext(redirect_stderr(self.err))
        self.enterContext(redirect_stdout(self.out))
        self.enterContext(patch.object(sys, "stdin", StringIO()))

    def invoke(self, *, network=True, cpu=False, require=False, arch=86):
        argv = ["horizon-engine-host", "--bundle", str(self.bundle), "--state-root", str(self.state)]
        if cpu:
            argv += ["--cpu-only"]
        else:
            argv += ["--gpu", "inert", "--architecture", str(arch)]
        if network:
            argv += ["--network", "--rpc-port", "1", "--cookie", str(self.bundle / "unused"),
                     "--genesis", "a" * 64, "--wallet", "inert", "--reward", "inert",
                     "--proof-builder", str(self.bundle / "unused_builder")]
        if require:
            argv.append("--require-scientific-source")
        return self.main_with_args(argv)

    def main_with_args(self, argv):
        with patch.object(sys, "argv", argv):
            return self.main()

    def notices(self):
        return self.err.getvalue().count("pseudoprime protection is absent")

    def ordinary(self, n):
        self.assertEqual(self.engine.call_count, n)
        self.assertTrue(all(call.kwargs.keys() == {"observer"} for call in self.engine.call_args_list))
        self.engine.return_value.run_ticket.assert_not_called()
        self.cpu.assert_not_called()

    def test_gold_host_warns_once_when_optional_source_absent(self):
        for arch in (86, 120):
            self.assertEqual(self.invoke(network=False, arch=arch), 0)
        self.ordinary(2)
        self.assertEqual(self.notices(), 1)
        self.run_loop.assert_not_called()

    def test_network_gpu_warns_once_when_optional_source_absent(self):
        for arch in (86, 120):
            self.assertEqual(self.invoke(arch=arch), 0, self.out.getvalue())
        self.ordinary(2)
        self.assertEqual(self.run_loop.call_count, 2)
        self.assertEqual(self.notices(), 1)

    def test_closed_diagnostic_does_not_prevent_mining(self):
        self.err.close()
        self.assertEqual(self.invoke(), 0, self.out.getvalue())
        self.run_loop.assert_called_once()
        self.ordinary(1)
        with redirect_stderr(StringIO()) as next_log:
            self.assertEqual(self.invoke(network=False), 0)
            self.assertEqual(next_log.getvalue().count("pseudoprime protection is absent"), 1)

    def test_worker_without_console_and_disconnected_pipe(self):
        with patch.object(sys, "stderr", None):
            self.assertEqual(self.invoke(network=False), 0)
        closed = MagicMock()
        closed.write.side_effect = BrokenPipeError()
        with patch.object(sys, "stderr", closed):
            self.assertEqual(self.invoke(), 0)
            closed.write.assert_called_once()
        self.ordinary(2)

    def test_notice_is_shared_between_host_modes(self):
        self.assertEqual(self.invoke(network=False), 0)
        self.assertEqual(self.invoke(), 0, self.out.getvalue())
        self.ordinary(2)
        self.assertEqual(self.notices(), 1)

    def test_required_absence_remains_a_refusal(self):
        for architecture in (86, 89, 120):
            with self.subTest(architecture=architecture):
                self.assertEqual(self.invoke(arch=architecture, require=True), 1)
                report = json.loads(self.out.getvalue().splitlines()[-1])
                self.assertIn("requires a complete scientific source bundle", report["message"])
        self.run_loop.assert_not_called()
        self.ordinary(0)
        self.assertEqual(self.notices(), 0)

    def test_ordinary_cards_use_the_standard_engine_even_with_required_scientific_source(self):
        import horizon_scientific_bundle as bundle

        self.descriptor.parent.mkdir()
        self.descriptor.write_bytes(b"{}")
        with patch.object(bundle, "load") as load:
            for architecture in (0, 75):
                with self.subTest(architecture=architecture):
                    self.assertEqual(self.invoke(arch=architecture, require=True), 0)
                    self.assertEqual(self.invoke(arch=architecture, network=False), 0)
            load.assert_not_called()
        self.ordinary(4)
        self.assertEqual(self.run_loop.call_count, 2)
        self.assertEqual(self.notices(), 2)

    def test_invalid_descriptor_never_uses_fallback(self):
        self.descriptor.parent.mkdir()
        self.descriptor.write_bytes(b"{}")
        self.assertEqual(self.invoke(), 1)
        self.assertIn("Unqualified scientific source descriptor", self.out.getvalue())
        self.assertEqual(self.invoke(network=False), 1)
        error = json.loads(self.out.getvalue().splitlines()[-1])
        self.assertEqual(error["phase"], "FAILED")
        self.assertIn("Unqualified scientific source descriptor", error["message"])
        self.run_loop.assert_not_called()
        self.ordinary(0)
        self.assertEqual(self.notices(), 0)

    def test_cpu_only_stays_outside_gpu_notice(self):
        self.assertEqual(self.invoke(cpu=True), 0, self.out.getvalue())
        self.cpu.assert_called_once()
        self.engine.assert_not_called()
        self.run_loop.assert_called_once()
        self.assertEqual(self.notices(), 0)
