"""The light wallet worker checks every request before its key provider or the network is used.

light_wallet_worker.py runs one wallet operation for the Horizon screen with a protected key.
These tests check the request reader, amounts, recipient addresses, the saved payment file,
the signing requests, and the output check against a Full Node reply, with a key provider
and a gateway that are fakes. No key, no network.
(Code audit I13: light_wallet_worker had no direct test.)

Run against another copy of the engine: PGN_GOLD_SOURCE=<folder> python test_light_wallet_worker_checks.py
"""
import io
import json
import os
from pathlib import Path
import sys
import tempfile
import unittest
from unittest import mock

SOURCE = Path(os.environ.get("PGN_GOLD_SOURCE") or Path(__file__).resolve().parents[1] / "src/engine/gold")
sys.path[:0] = [str(SOURCE), str(SOURCE.parents[1] / "protocol"), str(SOURCE.parent / "runtime_host")]

from gold_chain_rules import SHORT_MATURITY_FROM  # noqa: E402
from light_wallet_worker import RECIPIENT, Wallet, WalletError, atomic_amount, read_request  # noqa: E402

GENESIS = "11" * 32
SCRIPT = "0014" + "ab" * 20
TXID = "cd" * 32
HEAD = {"ready": True, "head_hash": "22" * 32}


def line(value):
    return io.BytesIO(json.dumps(value).encode() + b"\n")


class Requests(unittest.TestCase):
    def test_one_json_object_per_line(self):
        self.assertEqual(read_request(line({"operation": "summary"})), {"operation": "summary"})

    def test_refusals(self):
        for raw in (b'{"operation":"summary"}', b"[]\n", b'"x"\n', b"x" * 53249 + b"\n"):
            with self.subTest(raw=raw[:20]), self.assertRaises(WalletError):
                read_request(io.BytesIO(raw))
        with self.assertRaises(ValueError):  # Not JSON: run_wallet answers that the wallet is unavailable.
            read_request(io.BytesIO(b"{\n"))

    def test_only_signing_requests_may_be_long(self):
        padding = "a" * 5000
        with self.assertRaises(WalletError):
            read_request(line({"operation": "pay", "pad": padding}))
        for operation in ("sign_social", "sign_public_name", "sign_profile_binding"):
            with self.subTest(operation=operation):
                self.assertEqual(read_request(line({"operation": operation, "pad": padding}))["operation"], operation)


class Amounts(unittest.TestCase):
    def test_values(self):
        self.assertEqual(atomic_amount("0"), 0)
        self.assertEqual(atomic_amount(str(10**18)), 10**18)
        for value in ("01", "-1", "1.5", "", " 1", str(10**18 + 1), "9" * 20, 1, None, "１"):
            with self.subTest(value=value), self.assertRaises(WalletError):
                atomic_amount(value)


class Recipients(unittest.TestCase):
    def test_testnet_addresses_only(self):
        good = ("tpgn1qw508d6qejxtdg4y5r3zarvary0c5xw7k", "tpgn" + "1" + "a" * 85,
                "tpgn" + "2" * 33)
        bad = ("pgn1qw508d6qejxtdg4y5r3zarvary0c5xw7k", "TPGN1QW508D6QEJXTDG4Y5R3ZARVARY0C5XW7K",
               "tpgn1short", "tpgn1" + "a" * 86, "tpgn" + "0" * 33, "tpgn" + "2" * 32, "tpgn1qw508 d6qejxtdg",
               "tpgn1qw508d6qejxtdg4y5r3zarvary0c5xw7k\n")
        for address in good:
            with self.subTest(address=address):
                self.assertIsNotNone(RECIPIENT.fullmatch(address))
        for address in bad:
            with self.subTest(address=address):
                self.assertIsNone(RECIPIENT.fullmatch(address))


class FakeWallet(Wallet):
    """A wallet whose key provider is a dictionary of answers."""

    def __init__(self, state):
        super().__init__(state, state, GENESIS)
        self.provided = []

    def local(self, operation, argument, data=b""):
        self.provided.append((operation, data))
        answers = {"--public-address": "tpgn1qexample", "--public-script": SCRIPT, "--sign-social": "c2ln",
                   "--sign-public-name": "c2ln", "--sign-profile-binding": "c2ln", "--social-address": "tpgn1qsocial"}
        return answers[operation]


class Operations(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.state = Path(folder.name)
        self.wallet = FakeWallet(self.state)
        self.wallet.vault.write_bytes(b"protected")

    def test_unknown_operation(self):
        for operation in ("delete", None, "IDENTITY"):
            with self.subTest(operation=operation), self.assertRaises(WalletError):
                self.wallet.perform({"operation": operation})

    def test_without_a_wallet(self):
        self.wallet.vault.unlink()
        self.assertEqual(self.wallet.perform({"operation": "identity"}), {"pending": False})
        self.assertEqual(self.wallet.perform({"operation": "summary"}), {"pending": False})
        with self.assertRaises(WalletError):
            self.wallet.perform({"operation": "pay"})

    def test_identity(self):
        self.assertEqual(self.wallet.perform({"operation": "identity"}),
                         {"address": "tpgn1qexample", "script": SCRIPT, "pending": False})

    def test_social_signing_is_bounded_and_bound_to_this_wallet(self):
        message = "ab" * 64
        answer = self.wallet.perform({"operation": "sign_social", "message_hex": message, "script": SCRIPT})
        self.assertEqual(answer, {"signature": "c2ln"})
        self.assertEqual(self.wallet.provided[-1], ("--sign-social", f"{SCRIPT}\n{GENESIS}\n{message}\n".encode()))
        for changes in ({"message_hex": "ab" * 63}, {"message_hex": "ab" * 24577}, {"message_hex": "abc" * 51},
                        {"message_hex": "AB" * 64}, {"message_hex": "ab" * 63 + "\n0"}, {"script": "0014" + "cd" * 20},
                        {"message_hex": 5}):
            with self.subTest(changes=str(changes)[:40]), self.assertRaises(WalletError):
                self.wallet.perform({"operation": "sign_social", "message_hex": message, "script": SCRIPT, **changes})

    def test_public_name_consent(self):
        for operation, side in (("sign_public_name", "social"), ("sign_public_name", "operator"),
                                ("sign_profile_binding", "operator")):
            with self.subTest(operation=operation, side=side):
                self.wallet.perform({"operation": operation, "certificate": "name", "side": side, "script": SCRIPT})
        for changes in ({"side": "other"}, {"certificate": ""}, {"certificate": "a\nb"}, {"certificate": "é"},
                        {"certificate": "a" * 24577}, {"script": "0014" + "cd" * 20}):
            with self.subTest(changes=str(changes)[:40]), self.assertRaises(WalletError):
                self.wallet.perform({"operation": "sign_public_name", "certificate": "name", "side": "social",
                                     "script": SCRIPT, **changes})
        with self.assertRaises(WalletError):
            self.wallet.perform({"operation": "sign_profile_binding", "certificate": "name", "side": "social",
                                 "script": SCRIPT})


class SavedPayment(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.wallet = Wallet(Path(folder.name), Path(folder.name), GENESIS)

    def write(self, data):
        self.wallet.outbox.write_bytes(data)

    def payment(self, **changes):
        value = {"txid": TXID, "raw": "ab" * 100, "status": "pending", "genesis": GENESIS}
        value.update(changes)
        return value

    def test_no_saved_payment(self):
        self.assertIsNone(self.wallet.pending())

    def test_a_saved_payment_round_trips(self):
        self.wallet.save(self.payment())
        self.assertEqual(self.wallet.pending(), self.payment())

    def test_invalid_saved_payments(self):
        for changes in ({"genesis": "33" * 32}, {"status": "lost"}, {"txid": "x"}, {"raw": "AB"}, {"raw": "a"},
                        {"raw": "ab" * 1537}):
            with self.subTest(changes=str(changes)[:30]), self.assertRaises(WalletError):
                self.wallet.save(self.payment(**changes))
                self.wallet.pending()

    def test_a_damaged_file_is_never_read_as_a_payment(self):
        self.write(json.dumps(self.payment()).encode() + b"\n" + b"extra")
        with self.assertRaises(WalletError):
            self.wallet.pending()
        self.write(json.dumps(self.payment()).encode())
        with self.assertRaises(WalletError):
            self.wallet.pending()


class Gateway:
    def __init__(self, coin, head=HEAD):
        self.coin, self.head = coin, head
        self.asked = []

    def status(self):
        return HEAD

    def _exchange(self, method, route, schema, scope):
        self.asked.append(scope)
        return {**self.head, "coin": self.coin}


class Outputs(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.wallet = Wallet(Path(folder.name), Path(folder.name), GENESIS)

    def coin(self, **changes):
        value = {"txid": TXID, "index": 1, "script": SCRIPT, "amount_atomic": "5000", "confirmations": 3,
                 "coinbase": False}
        value.update(changes)
        return value

    def test_a_confirmed_output(self):
        found = self.wallet.coin(Gateway(self.coin()), TXID, 1, SCRIPT)
        self.assertEqual(found, {**self.coin(), "head_hash": HEAD["head_hash"]})

    def test_the_request_is_checked_before_asking(self):
        for txid, index in (("x", 1), (TXID.upper(), 1), (TXID, -1), (TXID, 2**32), (TXID, "1"), (TXID, True)):
            gateway = Gateway(self.coin())
            with self.subTest(txid=txid[:8], index=index), self.assertRaises(WalletError):
                self.wallet.coin(gateway, txid, index, SCRIPT)
            self.assertEqual(gateway.asked, [])

    def test_unexpected_or_unready_outputs(self):
        cases = {"spent or foreign": None, "other txid": self.coin(txid="ef" * 32), "other index": self.coin(index=2),
                 "other script": self.coin(script="0014" + "cd" * 20), "zero": self.coin(amount_atomic="0"),
                 "unconfirmed": self.coin(confirmations=0), "young coinbase": self.coin(coinbase=True, confirmations=100),
                 "confirmations text": self.coin(confirmations="3"), "coinbase int": self.coin(coinbase=0),
                 "amount number": self.coin(amount_atomic=5000), "not object": []}
        for name, coin in cases.items():
            with self.subTest(case=name), self.assertRaises(WalletError):
                self.wallet.coin(Gateway(coin), TXID, 1, SCRIPT)

    def test_a_mature_coinbase(self):
        self.assertTrue(self.wallet.coin(Gateway(self.coin(coinbase=True, confirmations=101)), TXID, 1, SCRIPT))

    def test_the_shorter_wait_of_a_mined_coin(self):
        young, begins = self.coin(coinbase=True, confirmations=37), 1_900_000_000
        with mock.patch.dict(SHORT_MATURITY_FROM, {GENESIS: begins}):
            told = {**HEAD, "median_time": begins}
            self.assertTrue(self.wallet.coin(Gateway(young), TXID, 1, SCRIPT, head=told))
            for head, coin in ((HEAD, young), ({**HEAD, "median_time": begins - 1}, young),
                               (told, self.coin(coinbase=True, confirmations=36))):
                with self.assertRaises(WalletError):
                    self.wallet.coin(Gateway(coin), TXID, 1, SCRIPT, head=head)

    def test_the_head_must_not_move(self):
        with self.assertRaises(WalletError):
            self.wallet.coin(Gateway(self.coin(), head={"ready": True, "head_hash": "33" * 32}), TXID, 1, SCRIPT)
        with self.assertRaises(WalletError):
            self.wallet.coin(Gateway(self.coin()), TXID, 1, SCRIPT, head={"ready": False, "head_hash": HEAD["head_hash"]})

    def test_reviewed_outputs_must_be_distinct_and_unchanged(self):
        gateway = Gateway(self.coin())
        entry = {"txid": TXID, "index": 1, "amount_atomic": "5000"}
        self.assertEqual(len(self.wallet.reviewed_coins(gateway, HEAD, SCRIPT, [entry])), 1)
        for entries in ([entry, entry], [{**entry, "amount_atomic": "4999"}], [], [{**entry, "x": 1}], None,
                        [entry] * 9):
            with self.subTest(entries=str(entries)[:40]), self.assertRaises(WalletError):
                self.wallet.reviewed_coins(gateway, HEAD, SCRIPT, entries)


if __name__ == "__main__":
    unittest.main(verbosity=1)
