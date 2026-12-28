"""GPU-free checks of OpenCL discovery and pre-ticket admission."""

from contextlib import redirect_stdout, ExitStack
import io
import json
import os
from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory
from types import SimpleNamespace
import unittest
from unittest.mock import Mock, call, patch

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / path) for path in (
    "src/engine/runtime_host", "src/engine/gold", "src/engine/shared_composite",
    "src/engine/cpu_auditor/shared_service", "src/protocol",
)]

import desktop_light_worker as worker
import horizon_engine_host as host
import horizon_hardware_probe as hardware
import horizon_local_runtime as runtime
import horizon_scientific_bundle as scientific
from horizon_engine_capabilities import opencl_memory_profile, opencl_probe_path, qualified_workers
from pgn_native_contract import OPENCL_IMAGES, bind_plan, module_metadata, opencl_file_id


UUID = "abcdef01-2345-6789-abcd-ef0123456789"
AMD = "OPENCL-UUID-" + UUID
INTEL = "OPENCL-PCI-0000:03:00.0"
TURING = "GPU-75000000-0000-0000-0000-000000000075"
REFUSAL = "No qualified OpenCL engine is available for this card."
NVIDIA = (
    "GPU-89000000-0000-0000-0000-000000000089,RTX 4070,8.9,580,8192,0,1,25,200,40,1500,5001\n"
    "GPU-86000000-0000-0000-0000-000000000086,RTX 3070,8.6,580,8192,0,1,25,200,40,1500,5001\n"
    "GPU-12000000-0000-0000-0000-000000000120,RTX 5070,12.0,580,8192,0,1,25,200,40,1500,5001\n"
)


def card(**fields):
    return dict(dict(vendor_id=0x1002, name="Radeon RX", driver_version="fixture", discrete=True,
                     uuid=UUID, pci_bus="0000:02:00.0"), **fields)


def inventory(*rows):
    return json.dumps(dict(schema="PGN_OPENCL_HARDWARE_V1", devices=rows))


class OpenClAdmissionTests(unittest.TestCase):
    def test_selects_largest_profile_with_local_and_global_limits(self):
        facts = dict(memory_total_bytes=2 << 30, max_allocation_bytes=1 << 30,
                     local_memory_bytes=48 << 10, max_work_group_size=1024)
        self.assertEqual(opencl_memory_profile(facts), 32)
        with self.assertRaisesRegex(ValueError, "smallest"):
            opencl_memory_profile(dict(facts, max_allocation_bytes=1 << 27))
        with self.assertRaisesRegex(ValueError, "local memory"):
            opencl_memory_profile(dict(facts, local_memory_bytes=8192))
        self.assertEqual(opencl_file_id(INTEL), "OPENCL-PCI-0000-03-00-0")

    def test_opencl_image_plan_and_command_bind_selected_profile(self):
        program = opencl_probe_path(ROOT)
        image = "AB" * 32
        source = "CD" * 32
        platform = "windows" if os.name == "nt" else "linux"
        with patch.dict(OPENCL_IMAGES[platform], {image: source}, clear=True), \
             patch("pgn_native_contract.file_digest", return_value=image):
            [(profile, binary)] = qualified_workers(ROOT, 0, max_profile_k=32)
            self.assertEqual(binary, program.with_name(f"{program.stem}-k32{program.suffix}"))
            metadata = module_metadata(binary)
        self.assertEqual((metadata["build_arch"], profile), (0, 32))
        start = 150_000_000_000_000_000_000
        plan = dict(optimized_domain_schema="SCOUT_WORD_DOMAINS_V1", optimized_high_begin=4,
                    optimized_high_end=128, word_tail_clipping=True, minimum_gap_floor=30,
                    bounded_scan=True, schema="pgn-memory-plan-1", gap_runtime_schema="PGN_NATIVE_GAP_RUNTIME_V1",
                    gap_min=976, start=str(start), length="2048", profile_k=32, build_arch=0,
                    range_valid=True, fits=True)
        self.assertEqual(bind_plan(plan, metadata, image, start, 2048, 976)["worker_source_sha256"], source)
        with self.assertRaises(ValueError):
            bind_plan(dict(plan, optimized_high_end=1 << 31), metadata, image, start, 2048, 976)
        service = host.EngineService.__new__(host.EngineService)
        service.architecture = 0
        service.gpu_uuid, service.opencl_worker = INTEL, binary
        service.opencl_driver, service.opencl_profile = "driver build", 32
        command = [str(binary), "--device", "0"]
        expected = [str(binary), "--device", INTEL, "--driver-version", "driver build", "--profile-k", "32"]
        self.assertEqual(service.native_plan(command), expected)
        self.assertEqual(service.native_command(command, 0), expected)
        self.assertEqual(command[-1], "0")

    def test_qualified_light_profile_passes_opencl_preflight(self):
        with patch.object(hardware, "opencl_profile_for_gpu", return_value=(8, ROOT, "fixture")) as qualify, \
             patch.object(host, "qualify_worker") as check, patch.object(host, "file_sha", return_value="AB" * 32), \
             patch.object(host, "emit") as output:
            self.assertEqual(host.check_admission(["--bundle", str(ROOT), "--gpu", AMD,
                                                   "--architecture", "0"]), 0)
        qualify.assert_called_once_with(ROOT, AMD)
        check.assert_called_once_with(AMD, ROOT, "fixture")
        check.return_value.require_deadline.assert_called_once_with(3600)
        binding = dict(gpu=AMD, architecture=0, profile_k=8, driver_version="fixture", image_sha256="AB" * 32)
        event = dict(type="installation", verified=True, gpu_preflight=binding)
        output.assert_called_once_with(event)
        good = SimpleNamespace(returncode=0, stdout=json.dumps(event).encode())
        parsed = {}
        with patch.object(worker.subprocess, "run", return_value=good):
            self.assertIsNone(worker.engine_admission_refusal(ROOT, ROOT, AMD, 0, preflight=parsed))
        self.assertEqual(parsed, binding)

    def test_slow_card_is_refused_by_exact_profile_before_light_client(self):
        from horizon_gpu_qualification import Qualification
        args = ["light-worker", "--bundle", str(ROOT), "--state-root", str(ROOT), "--genesis", "fixture"]

        def run_host(command, **options):
            output = io.StringIO()
            with patch.object(sys, "argv", list(map(str, command))), redirect_stdout(output):
                code = host.main()
            return subprocess.CompletedProcess(command, code, output.getvalue().encode())

        with patch.object(sys, "argv", args), \
             patch.dict(os.environ, {"PGN_HORIZON_LIGHT_PROFILE": "fixture",
                                     "PGN_HORIZON_LIGHT_ORIGIN": "fixture"}, clear=True), \
             patch.object(worker, "read_object", return_value=dict(
                 schema="PGN_PRIVATE_LIGHT_WORKER_PROFILE_V1", gpu=AMD, architecture=0)), \
             patch.object(worker.subprocess, "run", side_effect=run_host), \
             patch.object(hardware, "opencl_profile_for_gpu", return_value=(8, ROOT, "fixture")), \
             patch.object(host, "qualify_worker", return_value=Qualification(100, 1.0)), \
             patch.object(worker, "LightWorkClient") as client, patch.object(worker, "status") as status:
            self.assertEqual(worker.main(), 78)
        client.assert_not_called()
        self.assertIn("3600", status.call_args.args[0])
        self.assertIn("2500000000000", status.call_args.args[0])

    def test_direct_ticket_rejects_an_unqualified_card_before_binding_a_ticket(self):
        service = host.EngineService.__new__(host.EngineService)
        service.architecture = 0
        service.gpu_uuid, service.opencl_worker, service.opencl_driver = AMD, ROOT, "fixture"
        service.workers = Mock(return_value=[(16, ROOT)])
        with patch.object(host, "qualify_worker", side_effect=RuntimeError("Reference gap differs")) as check, \
             patch.object(host, "file_sha", return_value="AB" * 32), \
             patch.object(host, "ticket_configuration") as bind:
            with self.assertRaisesRegex(RuntimeError, "Reference gap differs"):
                service.run_ticket({})
        check.assert_called_once_with(AMD, ROOT, "fixture")
        bind.assert_not_called()

    def test_changed_program_is_not_requalified_inside_a_live_controller(self):
        service = host.EngineService.__new__(host.EngineService)
        service.architecture = 75
        service.gpu_uuid = TURING
        service.workers = Mock(return_value=[(16, ROOT)])
        with patch.object(hardware, "turing_driver_for_gpu", return_value="fixture"), \
             patch.object(host, "qualify_worker") as check, \
             patch.object(host, "file_sha", side_effect=("AB" * 32, "CD" * 32)):
            self.assertIs(service.qualify_device(), check.return_value)
            with self.assertRaisesRegex(ValueError, "changed after qualification"):
                service.qualify_device()
        check.assert_called_once_with(TURING, ROOT, "fixture")

    def test_turing_resumes_the_saved_profile_before_switching_back(self):
        service = host.EngineService.__new__(host.EngineService)
        service.architecture = host.TURING_ARCHITECTURE
        service.bundle, service.gpu_uuid = ROOT, TURING
        service.turing_max_profile_k = 64
        primary, retained = ROOT / "worker-k64", ROOT / "worker-k32"
        service.qualified_device_binding = (64, primary, "fixture", "AB" * 32)
        service.workers = Mock(return_value=[(64, primary)])
        service.manager = Mock()
        service.environment, service.rates, service.rate_identity = {}, Mock(), None
        service.publish, service.diagnostic, service.boundary = Mock(), Mock(), Mock()
        service.pause_requested = Mock(return_value=False)
        job = service.manager.create.return_value
        job.pid, job.birth, job.nonce = 123, "fixture", "a" * 32
        job.stdout = iter(["[pgn-counters] positions=30 gaps=0 tests=42 batches=1"])
        job.wait.return_value = 0
        job.poll.return_value = 0
        job.clock.return_value.elapsed.return_value = 1.0
        job.clock.return_value.finish.return_value = (1.0, None)

        start = 4 << 64
        identity = dict(profile_k=32, start=str(start), length="30", base_positions=0,
                        base_tests=0, gap_min=976, worker_sha256="AB" * 32)
        store = Mock(sequence=1)
        store.configuration_hash.return_value = "fixture"
        store.restore_checkpoint.return_value = (5, 12)
        store.meta = dict(configuration=dict(ticket_id="fixture", start=str(start), end=str(start + 60),
                                             threshold_policy={}, emit_min_gap=976),
                          positions=5, tests=12, session_id="fixture", current_chunk=dict(identity=identity))
        trace = Mock()
        trace.attach_mock(service.manager, "manager")
        trace.attach_mock(store.trusted_worker_path, "bind_saved_image")

        def credit(*args, **kwargs):
            store.meta.update(positions=30, tests=42, current_chunk=None)

        with TemporaryDirectory(prefix="opencl_turing_resume_", dir=ROOT / "tests") as folder, \
             patch("pgn_owner_recovery.recover"), patch.object(host, "piece_fields"), \
             patch.object(host, "atomic_bytes"), patch.object(host, "commit_bound_output"), \
             patch.object(host, "qualified_workers", return_value=[(32, retained)]) as installed, \
             patch.object(host, "qualify_worker") as check, \
             patch.object(host, "close_durable_output", side_effect=credit) as close:
            store.folder = Path(folder)
            trace.attach_mock(check, "qualify")
            trace.attach_mock(close, "commit")
            self.assertEqual(service._run(store, 60, should_yield=lambda: True)["state"], "YIELDED")

        installed.assert_called_once_with(ROOT, host.TURING_ARCHITECTURE, max_profile_k=32)
        self.assertEqual(service.manager.create.call_args.args[0][0], str(retained))
        self.assertEqual(trace.mock_calls[:3], [
            call.bind_saved_image(retained), call.manager.shutdown(), call.qualify(TURING, retained, "fixture"),
        ])
        self.assertEqual([entry[0] for entry in trace.mock_calls][-2:], ["commit", "manager.shutdown"])
        self.assertEqual(service.workers(), [(64, primary)])

    def test_light_preflight_uses_the_chain_reservation_duration(self):
        from gold_chain_rules import TWO_HOURS_FROM
        genesis, changed_at = next(iter(TWO_HOURS_FROM.items()))
        args = ["light-worker", "--bundle", str(ROOT), "--state-root", str(ROOT), "--genesis", genesis]
        with patch.object(sys, "argv", args), patch.object(worker, "time", return_value=changed_at), \
             patch.dict(os.environ, {"PGN_HORIZON_LIGHT_PROFILE": "fixture"}, clear=True), \
             patch.object(worker, "read_object", return_value=dict(
                 schema="PGN_PRIVATE_LIGHT_WORKER_PROFILE_V1", gpu=AMD, architecture=0)), \
             patch.object(worker, "engine_admission_refusal", return_value="fixture") as preflight, \
             patch.object(worker, "status"):
            self.assertEqual(worker.main(), 78)
        self.assertEqual(preflight.call_args.kwargs["deadline_seconds"], 7200)

    def test_bundled_probe_lists_only_discrete_amd_and_intel(self):
        executable = opencl_probe_path(ROOT)
        payload = inventory(
            card(),
            card(name="Intel Arc", vendor_id=0x8086, uuid=None, pci_bus="0000:03:00.0"),
            card(name="Integrated Radeon", discrete=False),
            card(name="GeForce", vendor_id=0x10DE),
            card(name="Unknown GPU", discrete=None),
            card(name="No persistent identity", uuid=None, pci_bus=None),
        )
        fake_code = f"import sys; assert sys.argv[1:] == ['--list-json']; print({payload!r})"
        real_child = hardware.run_bounded_child

        def fake_child(command, request, **limits):
            self.assertEqual(command, [str(executable), "--list-json"])
            self.assertEqual(request, b"")
            self.assertEqual(limits, dict(timeout=6, stdout_limit=65536))
            return real_child([sys.executable, "-I", "-B", "-c", fake_code, *command[1:]], request, **limits)

        with patch.object(hardware.shutil, "which", return_value=None), \
             patch.object(Path, "is_file", autospec=True, side_effect=lambda path: path == executable), \
             patch.object(hardware, "run_bounded_child", side_effect=fake_child) as child:
            found = hardware.probe(bundle=ROOT)
        child.assert_called_once()
        self.assertTrue(found["available"])
        self.assertEqual([(row["id"], row["name"]) for row in found["devices"]],
                         [(INTEL, "Intel Arc"), (AMD, "Radeon RX")])
        for row in found["devices"]:
            self.assertIs(row["engine_qualified"], False)
            self.assertEqual(row["engine_refusal_reason"], REFUSAL)

    def test_aliases_and_identity_across_reboots_and_slots(self):
        uuid_row = card(uuid=UUID.upper())
        pci_only = card(name="Other driver", uuid=None)
        uuid_only = card(pci_bus=None)
        peer = card(uuid=None, pci_bus="0000:0A:00.0")
        for rows in [(pci_only, uuid_only, uuid_row, peer), (peer, uuid_row, uuid_only, pci_only)]:
            devices = hardware.parse_opencl_inventory(inventory(*rows))
            self.assertEqual([row["id"] for row in devices], ["OPENCL-PCI-0000:0a:00.0", AMD])
        moved, = hardware.parse_opencl_inventory(inventory(card(pci_bus="0000:09:00.0")))
        self.assertEqual(moved["id"], AMD)

    def test_invalid_or_timed_out_opencl_probe_preserves_nvidia_inventory(self):
        native = SimpleNamespace(returncode=0, stdout=NVIDIA)
        with patch.object(hardware, "query", return_value=native):
            nvidia = hardware.probe(program="fixture-nvidia")
            with patch.object(Path, "is_file", side_effect=PermissionError):
                self.assertEqual(hardware.probe(program="fixture-nvidia", bundle=ROOT), nvidia)
            for output in (b"not JSON", inventory().encode(), b"x" * 65537):
                with self.subTest(output=output[:40]), patch.object(
                    hardware, "run_bounded_child", return_value=SimpleNamespace(returncode=0, stdout=output)
                ):
                    self.assertEqual(hardware.probe(program="fixture-nvidia", opencl_program="fixture"), nvidia)
            with patch.object(hardware, "run_bounded_child", side_effect=subprocess.TimeoutExpired("fixture", 6)):
                self.assertEqual(hardware.probe(program="fixture-nvidia", opencl_program="fixture"), nvidia)

    def test_valid_opencl_inventory_survives_malformed_nvidia_output(self):
        broken = SimpleNamespace(returncode=0, stdout="unexpected NVIDIA row")
        opencl = SimpleNamespace(returncode=0, stdout=inventory(card()).encode())
        with patch.object(hardware, "query", return_value=broken), \
             patch.object(hardware, "run_bounded_child", return_value=opencl):
            with self.assertRaisesRegex(ValueError, "Unexpected NVIDIA inventory fields"):
                hardware.probe(program="fixture-nvidia")
            mixed = hardware.probe(program="fixture-nvidia", opencl_program="fixture")
        self.assertEqual([row["id"] for row in mixed["devices"]], [AMD])

    def test_mixed_preparation_keeps_nvidia_profiles_in_order_and_refuses_opencl(self):
        bootstrap_path = ROOT / "network" / "bootstrap.json"
        host_path = ROOT / "network" / ("horizon-engine-host.exe" if os.name == "nt" else "horizon-engine-host")
        genesis = "a" * 64
        checkpoint = dict(height=1, hash="b" * 64)
        bootstrap = dict(schema="PGN_TESTNET_BOOTSTRAP_V1", genesis=genesis, checkpoint=checkpoint)
        connection = dict(schema="PGN_CORE_LOCAL_CONNECTION_V1", genesis=genesis, rpc_port=49152,
                          wallet="fixture", cookie_file=str(ROOT / "unused-test-auth"))
        nvidia = hardware.parse_gpu_csv(NVIDIA)
        opencl = hardware.parse_opencl_inventory(inventory(card()))
        real_stat = Path.stat
        rpc, qualify = Mock(), Mock()
        rpc.call.return_value = ["fixture"]

        def prepare(devices):
            return runtime.prepare(
                ROOT, ROOT / "unused-test-state", connection,
                dict(schema="PGN_LOCAL_HARDWARE_V1", devices=devices),
                rpc=rpc, module_checker=qualify,
            )

        with patch.object(Path, "is_file", autospec=True, side_effect=lambda path: path in (bootstrap_path, host_path)), \
             patch.object(Path, "read_bytes", autospec=True, return_value=json.dumps(bootstrap).encode()), \
             patch.object(Path, "stat", autospec=True, side_effect=lambda path, **kwargs: (
                 SimpleNamespace(st_size=256) if path == bootstrap_path else real_stat(path, **kwargs)
             )), patch.object(runtime, "registered_wallet_address", return_value="fixture-miner"), \
             patch.object(runtime, "owned_address") as address:
            baseline = prepare(nvidia)
            qualify.reset_mock()
            mixed = prepare(nvidia + opencl)
        self.assertEqual(mixed["profiles"], baseline["profiles"])
        self.assertEqual([profile["implementation_architecture"] for profile in mixed["profiles"]], [89, 86, 120])
        self.assertEqual(qualify.call_args_list, [call(ROOT, arch) for arch in (89, 86, 120)])
        self.assertEqual(mixed["unsupported"], [dict(id=AMD, name="Radeon RX", reason=REFUSAL)])
        self.assertFalse(mixed["allocation_requested"])
        address.assert_not_called()

    def test_prepare_command_passes_bundle_to_probe(self):
        with patch.object(sys, "stdin", io.StringIO("{}")), redirect_stdout(io.StringIO()), \
             patch.object(runtime, "probe", return_value={}) as probe, \
             patch.object(runtime, "prepare", return_value={}):
            self.assertEqual(runtime.main(["--bundle", str(ROOT), "--state-root", str(ROOT)]), 0)
        probe.assert_called_once_with(bundle=ROOT, qualify_turing=False)

    def test_direct_opencl_engine_is_refused_before_scientific_source_loading(self):
        with patch.object(scientific, "load") as load, self.assertRaisesRegex(ValueError, "No qualified OpenCL"):
            scientific.create_engine(ROOT, ROOT, AMD, 0, Mock())
        load.assert_not_called()

    def test_direct_profiles_preflight_with_host_before_reserving(self):
        args = ["light-worker", "--bundle", str(ROOT), "--state-root", str(ROOT), "--genesis", "fixture"]
        engine = worker.program(ROOT / "network" / "horizon-engine-host")

        def run_host(command, **options):
            output = io.StringIO()
            with patch.object(sys, "argv", list(map(str, command))), redirect_stdout(output):
                code = host.main()
            return subprocess.CompletedProcess(command, code, output.getvalue().encode())

        for gpu, architecture, expected in ((AMD, 0, REFUSAL), (TURING, 75, "No qualified Turing fixture")):
            with self.subTest(architecture=architecture), ExitStack() as stack:
                stack.enter_context(patch.dict(os.environ, {"PGN_HORIZON_LIGHT_PROFILE": "fixture-profile",
                                                            "PGN_HORIZON_LIGHT_ORIGIN": "fixture"}, clear=True))
                stack.enter_context(patch.object(sys, "argv", args))
                stack.enter_context(patch.object(worker, "read_object", return_value=dict(
                    schema="PGN_PRIVATE_LIGHT_WORKER_PROFILE_V1", gpu=gpu, architecture=architecture)))
                launch = stack.enter_context(patch.object(worker.subprocess, "run", side_effect=run_host))
                turing = stack.enter_context(patch.object(hardware, "turing_profile_for_gpu",
                                                          side_effect=ValueError(expected)))
                status = stack.enter_context(patch.object(worker, "status"))
                forbidden = [stack.enter_context(patch.object(module, name)) for module, name in (
                    (worker, "LightWorkClient"), (worker, "Wallet"), (worker, "LightTicketCycle"),
                    (host, "EngineService"), (Path, "mkdir"),
                )]
                self.assertEqual(worker.main(), 78)
                for operation in forbidden:
                    operation.assert_not_called()
                self.assertEqual(launch.call_args.args[0], [engine, "--check-admission", "--bundle", ROOT,
                                                            "--gpu", gpu, "--architecture", str(architecture),
                                                            "--deadline-seconds", "3600"])
                status.assert_called_once_with(f"Light Miner needs attention \u00b7 {expected}")
                if architecture == 75:
                    turing.assert_called_once_with(ROOT, TURING)
                else:
                    turing.assert_not_called()

    def test_turing_admission_can_succeed_without_constructing_engine(self):
        with patch.object(hardware, "turing_profile_for_gpu", return_value=16) as qualify, \
             patch.object(hardware, "turing_driver_for_gpu", return_value="fixture"), \
             patch.object(host, "qualified_workers", return_value=[(16, ROOT)]), \
             patch.object(host, "qualify_worker") as check, patch.object(host, "file_sha", return_value="AB" * 32), \
             patch.object(host, "EngineService") as service, patch.object(host, "emit") as output:
            self.assertEqual(host.check_admission(["--bundle", str(ROOT), "--gpu", TURING,
                                                   "--architecture", "75"]), 0)
        qualify.assert_called_once_with(ROOT, TURING)
        check.assert_called_once_with(TURING, ROOT, "fixture")
        check.return_value.require_deadline.assert_called_once_with(3600)
        service.assert_not_called()
        output.assert_called_once_with(dict(type="installation", verified=True,
            gpu_preflight=dict(gpu=TURING, architecture=75, profile_k=16, driver_version="fixture",
                               image_sha256="AB" * 32)))

    def test_legacy_light_profiles_bypass_preflight(self):
        args = ["light-worker", "--bundle", str(ROOT), "--state-root", str(ROOT), "--genesis", "fixture"]
        for arch in (86, 89, 120):
            with self.subTest(arch=arch), patch.object(sys, "argv", args), \
                 patch.dict(os.environ, {"PGN_HORIZON_LIGHT_PROFILE": "fixture-profile"}, clear=True), \
                 patch.object(worker, "read_object", return_value=dict(
                     schema="PGN_PRIVATE_LIGHT_WORKER_PROFILE_V1", gpu=TURING, architecture=arch)), \
                 patch.object(worker.subprocess, "run") as launch, patch.object(worker, "status") as status:
                self.assertEqual(worker.main(), 1)
                launch.assert_not_called()
                status.assert_called_once_with("Light Miner needs attention \u00b7 The Gold gateway is not configured")


if __name__ == "__main__":
    unittest.main()
