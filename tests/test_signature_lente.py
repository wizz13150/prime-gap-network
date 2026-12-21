"""Bench lot 140-144, 19 Dec 2026: a local signature slower than 15 s on a loaded computer made the Light Miner exit.

A timeout is asked once more with a longer delay; a refusal is never asked again; creating the key is never repeated.
"""
import subprocess
import sys
import unittest
from pathlib import Path
from types import SimpleNamespace
from unittest import mock

SOURCE = Path(__file__).resolve().parents[1] / "src" / "engine" / "gold"
sys.path[:0] = [str(SOURCE), str(SOURCE.parents[1] / "protocol"), str(SOURCE.parent / "runtime_host")]

import light_wallet_worker as wallet_module  # noqa: E402

SCRIPT = "0014" + "ab" * 20
DEFI = "PGN/UNAPPROVED/SCRIPT-WORK/1:" + "ab" * 32


class SlowSignature(unittest.TestCase):
    def setUp(self):
        self.wallet = wallet_module.Wallet(Path("etat"), Path("paquet"), "00" * 32)
        self.calls = []

    def run_with(self, answers):
        def run(command, **options):
            self.calls.append((command[1], options["timeout"]))
            answer = answers.pop(0)
            if isinstance(answer, BaseException):
                raise answer
            return SimpleNamespace(stdout=answer)
        return mock.patch.object(wallet_module.subprocess, "run", side_effect=run)

    def test_a_slow_signature_is_asked_once_more(self):
        timeout = subprocess.TimeoutExpired("pgn-light-key-provider", 15)
        with self.run_with([timeout, b"c2lnbmF0dXJl\n"]):
            self.assertEqual(self.wallet.sign_work(SCRIPT, DEFI), "c2lnbmF0dXJl")
        self.assertEqual(self.calls, [("--sign", 15), ("--sign", 60)])

    def test_two_timeouts_are_an_error(self):
        timeout = subprocess.TimeoutExpired("pgn-light-key-provider", 15)
        with self.run_with([timeout, timeout]), self.assertRaises(RuntimeError):
            self.wallet.sign_work(SCRIPT, DEFI)
        self.assertEqual(len(self.calls), 2)

    def test_a_refusal_is_never_asked_again(self):
        refused = subprocess.CalledProcessError(1, "pgn-light-key-provider")
        with self.run_with([refused]), self.assertRaises(RuntimeError):
            self.wallet.sign_work(SCRIPT, DEFI)
        self.assertEqual(self.calls, [("--sign", 15)])

    def test_creating_the_key_is_never_repeated(self):
        timeout = subprocess.TimeoutExpired("pgn-light-key-provider", 15)
        with self.run_with([timeout]), self.assertRaises(wallet_module.WalletError):
            self.wallet.local("--create-key", Path("etat/cle"))
        self.assertEqual(self.calls, [("--create-key", 15)])


if __name__ == "__main__":
    unittest.main()
