"""Check Pascal identity and CUDA preference with recorded-shaped inventories."""

import json
from pathlib import Path
import sys
from types import SimpleNamespace
import unittest
from unittest.mock import patch


sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "src/engine/runtime_host"))

import horizon_hardware_probe as hardware


UUID = "abcdef01-2345-6789-abcd-ef0123456789"
OTHER_UUID = "11111111-2222-3333-4444-555555555555"
PCI = "0000:03:00.0"


def opencl_card(**overrides):
    row = dict(vendor_id=0x10DE, name="NVIDIA GeForce GTX 1080 Ti", compute_capability="6.1",
               discrete=True, driver_version="580.1", uuid=UUID, pci_bus=PCI,
               memory_total_bytes=11 << 30, max_allocation_bytes=3 << 30,
               local_memory_bytes=48 << 10, max_work_group_size=1024)
    row.update(overrides)
    return row


def opencl_inventory(*cards):
    return hardware.parse_opencl_inventory(json.dumps({"schema": hardware.OPENCL_SCHEMA, "devices": cards}))


def nvidia_card(uuid=UUID, name="NVIDIA GeForce GTX 1080 Ti", capability="6.1"):
    [device] = hardware.parse_gpu_csv(
        f"GPU-{uuid},{name},{capability},580.1,11264,0,0,0,150,30,1500,1000\n")
    return device


class PascalInventoryTests(unittest.TestCase):
    def test_only_named_discrete_devices_with_confirmed_pascal_capability(self):
        for model in ("1070", "1070 Ti", "1080", "1080 Ti"):
            with self.subTest(model=model):
                [device] = opencl_inventory(opencl_card(name=f"GeForce GTX {model}"))
                self.assertEqual(device["id"], f"OPENCL-UUID-{UUID}")
                self.assertEqual(device["local_memory_bytes"], 48 << 10)
        for changes in (dict(name="GeForce GTX 1060"), dict(name="GeForce GTX 1080 Ti counterfeit"),
                        dict(name="GeForce RTX 3080"), dict(compute_capability="8.6"),
                        dict(compute_capability=None), dict(discrete=False), dict(uuid=None, pci_bus=None)):
            with self.subTest(changes=changes):
                self.assertEqual(opencl_inventory(opencl_card(**changes)), [])

    def test_shared_uuid_substitutes_only_unsupported_pascal(self):
        opencl = opencl_inventory(opencl_card(uuid=UUID.upper()))
        old = nvidia_card()
        ada = nvidia_card(OTHER_UUID, "NVIDIA GeForce RTX 4070", "8.9")
        with patch.object(hardware, "_nvidia_pci_buses") as query:
            self.assertEqual(hardware._merge_gpu_inventories([old, ada], opencl, "fixture"), [opencl[0], ada])
            query.assert_not_called()
        self.assertIsNone(old["implementation_architecture"])

    def test_pci_only_identity_normalizes_the_cuda_bus_and_preserves_cuda_preference(self):
        opencl = opencl_inventory(opencl_card(uuid=None))
        self.assertEqual(opencl[0]["id"], f"OPENCL-PCI-{PCI}")
        response = SimpleNamespace(returncode=0, stdout=f"GPU-{UUID.upper()}, 00000000:03:00.0\n")
        with patch.object(hardware, "query", return_value=response) as query:
            self.assertEqual(hardware._merge_gpu_inventories([nvidia_card()], opencl, "fixture"), opencl)
            query.assert_called_once_with("fixture", ("uuid", "pci.bus_id"))
        ampere = nvidia_card(name="NVIDIA GeForce RTX 3080", capability="8.6")
        with patch.object(hardware, "query", return_value=response):
            self.assertEqual(hardware._merge_gpu_inventories([ampere], opencl, "fixture"), [ampere])

    def test_pci_with_incomplete_or_conflicting_proof_keeps_the_native_inventory(self):
        opencl = opencl_inventory(opencl_card(uuid=None))
        first, second = nvidia_card(), nvidia_card(OTHER_UUID)
        cuda = [first, second]
        for buses in ({}, {UUID: PCI, OTHER_UUID: PCI}):
            with self.subTest(buses=buses), patch.object(hardware, "_nvidia_pci_buses", return_value=buses):
                self.assertEqual(hardware._merge_gpu_inventories(cuda, opencl, "fixture"), cuda)
        with patch.object(hardware, "_nvidia_pci_buses", return_value={UUID: PCI}):
            contradictory = opencl_inventory(opencl_card(uuid=OTHER_UUID))
            self.assertEqual(hardware._merge_gpu_inventories([first], contradictory, "fixture"), [first])

    def test_deduplicates_distinct_opencl_aliases_using_cuda_inventory(self):
        opencl = opencl_inventory(opencl_card(pci_bus=None), opencl_card(uuid=None))
        self.assertEqual(len(opencl), 2)
        with patch.object(hardware, "_nvidia_pci_buses", return_value={UUID: PCI}):
            [published] = hardware._merge_gpu_inventories([nvidia_card()], opencl, "fixture")
        self.assertEqual(published["id"], f"OPENCL-UUID-{UUID}")
        self.assertEqual(opencl_inventory(opencl_card(), opencl_card(uuid=OTHER_UUID)), [])

    def test_direct_opencl_selection_rechecks_cuda_preference(self):
        opencl = opencl_inventory(opencl_card(uuid=None))
        ampere = nvidia_card(name="NVIDIA GeForce RTX 3080", capability="8.6")
        with (patch.object(hardware, "opencl_image"),
              patch.object(hardware, "probe_opencl", return_value=dict(available=True, devices=opencl)),
              patch.object(hardware, "_probe_nvidia", return_value=dict(available=True, devices=[ampere])),
              patch.object(hardware, "_nvidia_pci_buses", return_value={UUID: PCI}),
              patch.object(hardware, "qualified_opencl_device") as qualify):
            with self.assertRaisesRegex(ValueError, "already served by CUDA"):
                hardware.opencl_profile_for_gpu("fixture", opencl[0]["id"])
            qualify.assert_not_called()


if __name__ == "__main__":
    unittest.main()
