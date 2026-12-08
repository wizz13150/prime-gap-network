"""The gateway's wallet routes refuse malformed requests and read the Core exactly.

light_wallet_gateway.py answers light wallets on /v1/wallet-fee, -activity, -coin and -submit.
These tests check each route's request shape (refused before any Core call), the exact
amount conversion, the 24-block activity pages and their rebase, coinbase detection, and the
payment submit paths: already relayed, relayed now, confirmed after a lost answer, refused.
(Code audit I13: light_wallet_gateway had no direct test.)

Run against another copy of the engine: PGN_GOLD_SOURCE=<folder> python test_light_wallet_gateway.py
"""
from decimal import Decimal
import os
from pathlib import Path
import sys
import unittest

SOURCE = Path(os.environ.get("PGN_GOLD_SOURCE") or Path(__file__).resolve().parents[1] / "src/engine/gold")
sys.path[:0] = [str(SOURCE), str(SOURCE.parents[1] / "protocol"), str(SOURCE.parent / "runtime_host")]

from light_gateway import CoreObservationError, HeadChanged, InvalidScope  # noqa: E402
from light_wallet_gateway import LightWalletGateway, exact_atomic  # noqa: E402

SCRIPT = "0014" + "ab" * 20
TXID = "cd" * 32


def block_hash(height):
    return f"{height + 1:064x}"


class Gateway(LightWalletGateway):
    """The wallet routes over a scripted Core. Any unscripted call fails the test."""

    def __init__(self, height=100, answers=None):  # noqa: D107 - no LightGateway setup: nothing else is used.
        self.head = {"ready": True, "head_hash": block_hash(height), "head_height": height}
        self.answers = answers or {}
        self.calls = []
        self.moves = 0

    def _ready_head(self, head_hash, _what):
        if head_hash != self.head["head_hash"]:
            raise HeadChanged("moved")
        return dict(self.head)

    def _head(self):
        if self.moves:
            self.moves -= 1
            return {**self.head, "head_hash": block_hash(999)}
        return dict(self.head)

    def _call(self, method, params=()):
        self.calls.append((method, params))
        if method == "getblockhash":
            return block_hash(params[0])
        answer = self.answers[method]
        return answer(*params) if callable(answer) else answer


class Amounts(unittest.TestCase):
    def test_exact_values(self):
        self.assertEqual(exact_atomic("0.00000001"), 100)
        self.assertEqual(exact_atomic(Decimal("1.5")), 15_000_000_000)
        self.assertEqual(exact_atomic(2), 20_000_000_000)
        self.assertEqual(exact_atomic("0.0000000001"), 1)
        self.assertEqual(exact_atomic("100000000"), 10**18)

    def test_refusals(self):
        for value in (0.1, None, True and 1.0, "0.00000000001", "-1", "100000000.0000000001", "NaN", "Infinity",
                      "x", [1]):
            with self.subTest(value=value), self.assertRaises(CoreObservationError):
                exact_atomic(value)


class Requests(unittest.TestCase):
    def setUp(self):
        self.gateway = Gateway()
        self.head = self.gateway.head["head_hash"]

    def refused(self, method, payload):
        with self.assertRaises(InvalidScope):
            getattr(self.gateway, method)(payload)
        self.assertEqual(self.gateway.calls, [])

    def test_fee(self):
        for payload in (None, {}, {"head_hash": "x"}, {"head_hash": self.head, "x": 1}):
            with self.subTest(payload=payload):
                self.refused("wallet_fee", payload)

    def test_activity(self):
        good = {"head_hash": self.head, "after": 0, "after_hash": block_hash(0), "script": SCRIPT}
        for changes in ({"after": -1}, {"after": 1 << 31}, {"after": True}, {"after_hash": "0" * 64},
                        {"script": "0020" + "ab" * 32}, {"script": SCRIPT.upper()}, {"head_hash": "x"}, {"x": 1}):
            with self.subTest(changes=changes):
                self.refused("wallet_activity", {**good, **changes})

    def test_coin(self):
        good = {"txid": TXID, "index": 0, "script": SCRIPT, "head_hash": self.head}
        for changes in ({"txid": "0" * 64}, {"index": -1}, {"index": 1 << 32}, {"index": "0"},
                        {"script": "51"}, {"head_hash": "x"}, {"x": 1}):
            with self.subTest(changes=changes):
                self.refused("wallet_coin", {**good, **changes})

    def test_submit(self):
        good = {"head_hash": self.head, "txid": TXID, "raw": "ab" * 10}
        for changes in ({"raw": ""}, {"raw": "AB"}, {"raw": "abc"}, {"raw": "ab" * 1537}, {"raw": 5},
                        {"txid": "x"}, {"x": 1}):
            with self.subTest(changes=changes):
                self.refused("wallet_submit", {**good, **changes})

    def test_a_moved_head_is_head_changed(self):
        with self.assertRaises(HeadChanged):
            self.gateway.wallet_fee({"head_hash": "ef" * 32})


class Fee(unittest.TestCase):
    def test_the_higher_of_relay_and_mempool_minimums(self):
        gateway = Gateway(answers={"getmempoolinfo": {"minrelaytxfee": Decimal("0.00001"),
                                                      "mempoolminfee": Decimal("0.00002")}})
        answer = gateway.wallet_fee({"head_hash": gateway.head["head_hash"]})
        self.assertEqual(answer["atomic_per_kvb"], "200000")

    def test_an_incomplete_core_answer(self):
        gateway = Gateway(answers={"getmempoolinfo": {"minrelaytxfee": Decimal("0.00001")}})
        with self.assertRaises(CoreObservationError):
            gateway.wallet_fee({"head_hash": gateway.head["head_hash"]})


class Activity(unittest.TestCase):
    def payload(self, gateway, after, after_hash=None):
        return {"head_hash": gateway.head["head_hash"], "after": after,
                "after_hash": after_hash or block_hash(after), "script": SCRIPT}

    def test_a_cursor_off_the_chain_rebases(self):
        gateway = Gateway()
        for payload in (self.payload(gateway, 50, "ef" * 32), self.payload(gateway, 101)):
            with self.subTest(after=payload["after"]):
                answer = gateway.wallet_activity(payload)
                self.assertEqual((answer["rebase"], answer["events"]), (True, []))

    def test_pages_of_24_blocks(self):
        asked = []
        gateway = Gateway(answers={"getdescriptoractivity": lambda hashes, *_: asked.append(hashes) or {"activity": []}})
        answer = gateway.wallet_activity(self.payload(gateway, 10))
        self.assertEqual(len(asked[0]), 24)
        self.assertEqual((answer["rebase"], answer["through"], answer["through_hash"]), (False, 34, block_hash(34)))
        answer = gateway.wallet_activity(self.payload(gateway, 90))
        self.assertEqual((answer["through"], len(asked[1])), (100, 10))
        answer = gateway.wallet_activity(self.payload(gateway, 100))
        self.assertEqual((answer["through"], answer["through_hash"], answer["events"]), (100, block_hash(100), []))

    def test_receive_and_spend_events(self):
        reward_block, spend_block = block_hash(12), block_hash(13)
        activity = [{"type": "receive", "blockhash": reward_block, "height": 12, "txid": TXID, "vout": 0,
                     "output_spk": {"hex": SCRIPT}, "amount": Decimal("2")},
                    {"type": "spend", "blockhash": spend_block, "height": 13, "spend_txid": "ef" * 32,
                     "prevout_txid": TXID, "prevout_vout": 0, "prevout_spk": {"hex": SCRIPT}, "amount": Decimal("2")}]
        gateway = Gateway(answers={"getdescriptoractivity": {"activity": activity},
                                   "getblock": {"hash": reward_block, "time": 1000, "tx": [TXID]},
                                   "getblockheader": {"hash": spend_block, "time": 1100}})
        events = gateway.wallet_activity(self.payload(gateway, 10))["events"]
        self.assertEqual([(event["type"], event["coinbase"], event["amount_atomic"], event["time"]) for event in events],
                         [("receive", True, "20000000000", 1000), ("spend", False, "20000000000", 1100)])

    def test_inconsistent_core_events_are_refused(self):
        base = {"type": "receive", "blockhash": block_hash(12), "height": 12, "txid": TXID, "vout": 0,
                "output_spk": {"hex": SCRIPT}, "amount": Decimal("1")}
        for changes in ({"type": "other"}, {"height": 13}, {"blockhash": block_hash(50)}, {"output_spk": {"hex": "51"}},
                        {"vout": -1}, {"txid": "x"}, {"amount": 0.5}):
            gateway = Gateway(answers={"getdescriptoractivity": {"activity": [{**base, **changes}]},
                                       "getblock": {"hash": block_hash(12), "time": 1, "tx": [TXID]}})
            with self.subTest(changes=changes), self.assertRaises(CoreObservationError):
                gateway.wallet_activity(self.payload(gateway, 10))
        gateway = Gateway(answers={"getdescriptoractivity": {"activity": [base] * 257}})
        with self.assertRaises(CoreObservationError):
            gateway.wallet_activity(self.payload(gateway, 10))


class Coin(unittest.TestCase):
    def coin(self, answer, moves=0):
        gateway = Gateway(answers={"gettxout": answer})
        gateway.moves = moves
        return gateway.wallet_coin({"txid": TXID, "index": 1, "script": SCRIPT, "head_hash": gateway.head["head_hash"]})

    def test_an_owned_output(self):
        head = block_hash(100)
        answer = self.coin({"bestblock": head, "scriptPubKey": {"hex": SCRIPT}, "coinbase": False,
                            "confirmations": 3, "value": Decimal("0.5")})
        self.assertEqual(answer["coin"], {"txid": TXID, "index": 1, "script": SCRIPT, "amount_atomic": "5000000000",
                                          "confirmations": 3, "coinbase": False})

    def test_spent_or_foreign_outputs_are_none(self):
        head = block_hash(100)
        self.assertIsNone(self.coin(None)["coin"])
        self.assertIsNone(self.coin({"bestblock": head, "scriptPubKey": {"hex": "51"}, "coinbase": False,
                                     "confirmations": 3, "value": Decimal("1")})["coin"])

    def test_the_core_must_answer_at_this_head(self):
        with self.assertRaises(CoreObservationError):
            self.coin({"bestblock": block_hash(99), "scriptPubKey": {"hex": SCRIPT}, "coinbase": False,
                       "confirmations": 3, "value": Decimal("1")})
        with self.assertRaises(HeadChanged):
            self.coin(None, moves=1)


class Submit(unittest.TestCase):
    RAW = "ab" * 10

    def submit(self, answers, moves=0):
        gateway = Gateway(answers={"decoderawtransaction": {"txid": TXID, "vout": [{}, {}]}, **answers})
        gateway.moves = moves
        return gateway, gateway.wallet_submit({"head_hash": gateway.head["head_hash"], "txid": TXID, "raw": self.RAW})

    def test_already_in_the_mempool_is_relayed(self):
        gateway, answer = self.submit({"getmempoolentry": {}})
        self.assertEqual(answer["state"], "relayed")
        self.assertNotIn("sendrawtransaction", [method for method, _ in gateway.calls])

    def test_an_acceptable_payment_is_sent(self):
        def absent(_txid):
            raise CoreObservationError("not in mempool")
        gateway, answer = self.submit({"getmempoolentry": absent,
                                       "testmempoolaccept": [{"txid": TXID, "allowed": True}],
                                       "sendrawtransaction": TXID})
        self.assertEqual(answer["state"], "relayed")

    def test_a_payment_already_mined_is_confirmed(self):
        head = block_hash(100)
        outputs = {0: None, 1: {"bestblock": head, "confirmations": 2}}
        gateway, answer = self.submit({"getmempoolentry": None,
                                       "testmempoolaccept": [{"txid": TXID, "allowed": False}],
                                       "gettxout": lambda txid, index, mempool: outputs[index]})
        self.assertEqual(answer["state"], "confirmed")

    def test_an_unacceptable_payment_is_refused(self):
        with self.assertRaises(InvalidScope):
            self.submit({"getmempoolentry": None, "testmempoolaccept": [{"txid": TXID, "allowed": False}],
                         "gettxout": None})

    def test_another_transaction_is_refused(self):
        with self.assertRaises(CoreObservationError):
            self.submit({"decoderawtransaction": {"txid": "ef" * 32}})

    def test_the_head_must_hold_until_sending(self):
        with self.assertRaises(HeadChanged):
            self.submit({"getmempoolentry": None, "testmempoolaccept": [{"txid": TXID, "allowed": True}],
                         "sendrawtransaction": TXID}, moves=1)


if __name__ == "__main__":
    unittest.main(verbosity=1)
