"""libsecp256k1 (the library of Bitcoin Core, from our Core's src/secp256k1) and the plain Python curve give the same
answers, byte for byte: the official BIP340 vectors, then random keys, messages and broken signatures (21 Dec 2026)."""
import csv
import os
import sys
import time
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "src" / "engine" / "gold"))
import witness_curve as wc  # noqa: E402

VECTORS = ROOT / "wallet" / "riecoin-core-upstream-v2606" / "test" / "functional" / "test_framework" / "bip340_test_vectors.csv"
NATIVE = wc.native_curve
NEEDED = os.environ.get("PGN_SECP256K1_REQUIRED") == "1"


def rows():
    with open(VECTORS, newline="", encoding="utf-8") as table:
        return list(csv.DictReader(table))


class Bip340Vectors(unittest.TestCase):
    def curves(self):
        return [("python", wc.python_curve)] + ([("native", NATIVE)] if NATIVE is not None else [])

    def test_the_native_library_is_there_when_required(self):
        if NEEDED:
            self.assertIsNotNone(NATIVE, "PGN_SECP256K1_REQUIRED=1 but libsecp256k1 was not loaded")

    def test_every_official_vector(self):
        for name, curve in self.curves():
            for row in rows():
                public, message = bytes.fromhex(row["public key"]), bytes.fromhex(row["message"])
                signature = bytes.fromhex(row["signature"])
                expected = row["verification result"] == "TRUE"
                with self.subTest(curve=name, index=row["index"]):
                    self.assertEqual(curve.verify_schnorr(public, signature, message), expected)
                    if row["secret key"] and len(message) == 32:
                        secret, aux = bytes.fromhex(row["secret key"]), bytes.fromhex(row["aux_rand"])
                        self.assertEqual(curve.compute_xonly_pubkey(secret)[0], public)
                        self.assertEqual(curve.sign_schnorr(secret, message, aux), signature)


@unittest.skipIf(NATIVE is None, "libsecp256k1 not beside the engine")
class NativeEqualsPython(unittest.TestCase):
    def test_random_keys_messages_and_broken_signatures(self):
        py = wc.python_curve
        for i in range(300):
            secret, message, aux = os.urandom(32), os.urandom(32), os.urandom(32)
            if not 0 < int.from_bytes(secret, "big") < wc.ORDER:
                continue
            self.assertEqual(NATIVE.compute_xonly_pubkey(secret), py.compute_xonly_pubkey(secret))
            signature = NATIVE.sign_schnorr(secret, message, aux)
            self.assertEqual(signature, py.sign_schnorr(secret, message, aux))
            self.assertEqual(NATIVE.sign_schnorr(secret, message), py.sign_schnorr(secret, message))
            public = py.compute_xonly_pubkey(secret)[0]
            broken = bytearray(signature)
            broken[i % 64] ^= 1 << (i % 8)
            for candidate in (signature, bytes(broken)):
                self.assertEqual(NATIVE.verify_schnorr(public, candidate, message),
                                 py.verify_schnorr(public, candidate, message))
            raw = os.urandom(32)
            self.assertEqual(NATIVE.lift_x(raw) is None, py.lift_x(raw) is None)

    def test_the_same_refusals(self):
        for bad in (bytes(32), wc.ORDER.to_bytes(32, "big"), b"short"):
            with self.assertRaises(ValueError):
                NATIVE.compute_xonly_pubkey(bad)
            with self.assertRaises(ValueError):
                NATIVE.sign_schnorr(bad, bytes(32))
        self.assertFalse(NATIVE.verify_schnorr(b"x" * 31, bytes(64), bytes(32)))
        self.assertFalse(NATIVE.verify_schnorr(bytes(32), bytes(63), bytes(32)))
        self.assertIsNone(NATIVE.lift_x(b"x" * 31))
        self.assertIsNone(NATIVE.lift_x(wc.P.to_bytes(32, "big")))

    def test_the_engine_uses_the_native_library(self):
        self.assertIs(wc.verify_schnorr, NATIVE.verify_schnorr)
        self.assertIs(wc.secp256k1.GE.from_bytes_xonly, NATIVE.lift_x)

    def test_a_check_takes_well_under_a_millisecond(self):
        secret, message = bytes(31) + b"\x07", bytes(32)
        public, signature = wc.python_curve.compute_xonly_pubkey(secret)[0], wc.python_curve.sign_schnorr(secret, message)
        started = time.perf_counter()
        for _ in range(200):
            self.assertTrue(NATIVE.verify_schnorr(public, signature, message))
        native = (time.perf_counter() - started) / 200
        started = time.perf_counter()
        for _ in range(20):
            self.assertTrue(wc.python_curve.verify_schnorr(public, signature, message))
        python = (time.perf_counter() - started) / 20
        print(f"\nBIP340 check: native {native * 1000:.3f} ms, Python {python * 1000:.3f} ms, x{python / native:.0f}")
        self.assertLess(native, 0.001)


if __name__ == "__main__":
    unittest.main()
