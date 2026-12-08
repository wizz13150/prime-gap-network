"""One reader for the actor roster of a Core Gold ticket plan (audit M7)."""
import sys
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
for path in ("src/engine/gold", "src/engine/runtime_host",
             "src/engine/cpu_auditor/shared_service", "src/protocol"):
    sys.path.insert(0, str(ROOT / path))

from compact_audit_relay import plan_roster
from gold_audit_proof import MAX_GOLD_SCRIPT_BYTES
from light_gateway import CoreObservationError


def compact_size(value):
    if value < 0xfd:
        return bytes([value])
    return b"\xfd" + value.to_bytes(2, "little")


def plan(*scripts, header=b"\xab" * 16, tail=b""):
    body = header + compact_size(len(scripts))
    for script in scripts:
        body += compact_size(len(script)) + script
    return (body + tail).hex()


class PlanRoster(unittest.TestCase):
    def test_reads_every_actor_script(self):
        first, second = bytes.fromhex("51ab"), bytes.fromhex("0014" + "cd" * 20)
        self.assertEqual(plan_roster(plan(first, second), "plan"), [first, second])

    def test_malformed_plans_are_core_observation_errors(self):
        good = bytes.fromhex("51ab")
        cases = {
            "missing": None,
            "not text": 1234,
            "too short": "ab" * 16,
            "too long": "ab" * (MAX_GOLD_SCRIPT_BYTES + 1),
            "not hex": plan(good)[:-2] + "zz",
            "upper case": plan(good).upper(),
            "odd length": plan(good) + "a",
            "no actor": plan(),
            "count past the end": (b"\xab" * 16 + b"\x09" + b"\x02\x51\xab").hex(),
            "trailing bytes": plan(good, tail=b"\xef"),
            "cut script": plan(good)[:-2],
        }
        for name, encoded in cases.items():
            with self.subTest(name), self.assertRaises(CoreObservationError) as caught:
                plan_roster(encoded, "test roster")
            self.assertIn("test roster", str(caught.exception))


if __name__ == "__main__":
    unittest.main()
