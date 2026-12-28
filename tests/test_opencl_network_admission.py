"""Verify that GPU admission precedes network work and ticket signing."""
from pathlib import Path
from tempfile import TemporaryDirectory
from types import SimpleNamespace
import sys
import unittest
from unittest.mock import Mock, patch


ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / subtree) for subtree in
               ("src/engine/runtime_host", "src/engine/gold", "src/protocol")]

from horizon_network_worker import NetworkWorker
from horizon_gpu_qualification import QualificationError


class NetworkAdmissionTest(unittest.TestCase):
    def worker(self):
        worker = object.__new__(NetworkWorker)
        worker.args = SimpleNamespace(wallet="fixture", reward="reward", genesis="chain")
        worker.rpc = Mock()
        worker.rpc.call.return_value = ["fixture"]
        worker.rpc.verify.return_value = dict(ticket_width="250000000000000")
        worker.source = Mock()
        worker.controls = Mock()
        worker.startup_phase = Mock()
        return worker

    @patch("horizon_mining_flow.MiningFlow")
    def test_device_refusal_prevents_any_work_cycle(self, flow):
        worker = self.worker()
        worker.source.qualify_device.side_effect = RuntimeError("Reference gap count differs")
        with self.assertRaisesRegex(RuntimeError, "Reference gap count differs"):
            worker.run()
        flow.assert_not_called()
        worker.source.close.assert_called_once_with()

    @patch("horizon_native_work_duty.gate")
    def test_slow_device_is_refused_before_signing(self, duty):
        worker = self.worker()
        worker.address = Mock(return_value="miner")
        check = Mock(side_effect=RuntimeError("Measured ticket needs 95 seconds"))
        worker.device_qualification = Mock(return_value=SimpleNamespace(require_deadline=check))
        ticket = dict(schema="PGN_TICKET_REQUEST_RPC_V2", request_body_version=2,
                      deadline_clock="median_chain_time", lease_seconds=90, challenge="fixture")
        worker.rpc.call.side_effect = lambda method, *args, **kwargs: (
            ["fixture"] if method == "listwallets" else ticket
        )
        with TemporaryDirectory(prefix="opencl_network_", dir=ROOT / "tests") as directory:
            worker.root = Path(directory)
            with self.assertRaisesRegex(RuntimeError, "Measured ticket needs 95 seconds"):
                worker.assign()
            self.assertFalse((worker.root / "controller.json").exists())
        check.assert_called_once_with(90, positions=250_000_000_000_000)
        self.assertEqual([call.args[0] for call in worker.rpc.call.call_args_list],
                         ["listwallets", "getpgnticketrequest"])

    def test_height_clock_cannot_supply_a_duration(self):
        worker = self.worker()
        worker.device_qualification = Mock()
        with self.assertRaisesRegex(RuntimeError, "chain-height deadline"):
            worker.check_device_request_deadline(dict(deadline_clock="ledger_height"), {})
        worker.device_qualification.assert_not_called()

    def test_driver_change_at_ticket_boundary_is_a_qualification_refusal(self):
        worker = self.worker()
        worker.device_qualification = Mock(side_effect=ValueError('GPU driver changed'))
        request = dict(schema='PGN_TICKET_REQUEST_RPC_V2', request_body_version=2,
                       deadline_clock='median_chain_time', lease_seconds=3600)
        with self.assertRaisesRegex(QualificationError, 'GPU driver changed'):
            worker.check_device_request_deadline(request, dict(ticket_width='250000000000000'))


if __name__ == "__main__":
    unittest.main()
