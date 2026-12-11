"""A Light Miner alone gets its protected key on its first start.

On the issuer-free chain a Light Miner signs its own reservations, so without a key it cannot ask for a
ticket. desktop_light_worker.work_identity creates the key through the wallet's own local provider (a fake
here: no key, no vault, no network) and shows the address with a reminder to back it up.

1. No key, Light Miner alone on the issuer-free chain: one key is created, its address is announced.
2. An existing key is returned as it is: nothing is created, nothing is announced.
3. A worker bound to a profile, a full node's own miner, or an issuer chain: nothing is created.
"""
from pathlib import Path
import sys
import unittest
from unittest import mock

sys.dont_write_bytecode = True
SOURCE = Path(__file__).resolve().parents[1] / "src/engine/gold"
sys.path[:0] = [str(SOURCE), str(SOURCE.parents[1] / "protocol"), str(SOURCE.parent / "runtime_host")]

from desktop_light_worker import work_identity  # noqa: E402

IDENTITY = {"address": "tpgn1qexample", "script": "0014" + "ab" * 20}


class Wallet:
    def __init__(self, present):
        self.present, self.created = present, 0

    def identity(self, create=False):
        if not self.present:
            if not create:
                return {}
            self.present, self.created = True, self.created + 1
        return dict(IDENTITY)


def client(signs_own_reservations):
    return mock.Mock(signs_own_reservations=signs_own_reservations)


class FirstStart(unittest.TestCase):
    def setUp(self):
        self.said = []

    def test_a_light_miner_alone_gets_its_key(self):
        wallet = Wallet(False)
        self.assertEqual(work_identity(wallet, client(True), None, self.said.append), IDENTITY)
        self.assertEqual(wallet.created, 1)
        self.assertEqual(len(self.said), 1)
        self.assertIn(IDENTITY["address"], self.said[0])
        self.assertIn("Back it up", self.said[0])
        # The second start finds the key: same identity, no new key, no message.
        self.assertEqual(work_identity(wallet, client(True), None, self.said.append), IDENTITY)
        self.assertEqual((wallet.created, len(self.said)), (1, 1))

    def test_an_existing_key_is_never_replaced(self):
        wallet = Wallet(True)
        self.assertEqual(work_identity(wallet, client(True), None, self.said.append), IDENTITY)
        self.assertEqual((wallet.created, self.said), (0, []))

    def test_beside_a_full_node_too(self):
        # Robert and WIZZ, 11 Dec 2026: a miner beside its own full node signs its reservations too.
        wallet = Wallet(False)
        self.assertEqual(work_identity(wallet, mock.Mock(signs_own_reservations=True, door_dialogue=False),
                                       None, self.said.append), IDENTITY)
        self.assertEqual(wallet.created, 1)

    def test_no_key_is_created_elsewhere(self):
        for signs, profile in ((False, None), (True, "profile"), (False, "profile")):
            with self.subTest(signs_own_reservations=signs, profile=profile):
                wallet = Wallet(False)
                self.assertEqual(work_identity(wallet, client(signs), profile, self.said.append), {})
                self.assertEqual((wallet.created, self.said), (0, []))


if __name__ == "__main__":
    unittest.main()
