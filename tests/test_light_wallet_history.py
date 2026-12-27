"""The light wallet's confirmed history is read page by page and never half written.

light_wallet_history.confirmed_wallet_summary reads 24 blocks of wallet activity per call
from the gateway and keeps a cursor bound to a block hash. These tests drive it with a fake
gateway over a small chain and check: pages and their cursor, the rebase after a reorg, that
a bad page leaves nothing behind, spends that must match a kept output, coinbase maturity,
the payment coin selection and the confirmed payment flag.
(Code audit I13: light_wallet_history had no direct test.)

Run against another copy of the engine: PGN_GOLD_SOURCE=<folder> python test_light_wallet_history.py
"""
from contextlib import closing
import os
from pathlib import Path
import sqlite3
import sys
import tempfile
import unittest
from unittest import mock

SOURCE = Path(os.environ.get("PGN_GOLD_SOURCE") or Path(__file__).resolve().parents[1] / "src/engine/gold")
sys.path[:0] = [str(SOURCE), str(SOURCE.parents[1] / "protocol"), str(SOURCE.parent / "runtime_host")]

import gold_chain_rules  # noqa: E402
from light_wallet_history import confirmed_wallet_summary  # noqa: E402
from light_work_client import WorkConnectionError  # noqa: E402

GENESIS = "aa" * 32
SCRIPT = "0014" + "ab" * 20


def block(height):
    return GENESIS if height == 0 else f"{height:064x}"


def txid(number):
    return f"{number:064x}".replace("0", "c", 1)


class Chain:
    """A gateway over a chain of `height` blocks holding the given wallet events (gateway format)."""

    genesis = GENESIS

    def __init__(self, height, events=()):
        self.height = height
        self.events = list(events)
        self.pages = []
        self.tamper = None
        self.median = None

    def status(self):
        head = {"ready": True, "head_hash": block(self.height), "head_height": self.height}
        return head if self.median is None else {**head, "median_time": self.median}

    def _exchange(self, method, route, schema, scope):
        after, after_hash = scope["after"], scope["after_hash"]
        self.pages.append(after)
        head = self.status()
        if after > self.height or block(after) != after_hash:
            return {**head, "rebase": True, "events": []}
        through = min(after + 24, self.height)
        events = [event for event in self.events if after < event["height"] <= through]
        reply = {**head, "rebase": False, "through": through, "through_hash": block(through), "events": events}
        if self.tamper:
            reply = self.tamper(reply)
        return reply


def receive(number, height, amount="1000", coinbase=False):
    return {"type": "receive", "height": height, "block": block(height), "time": 1000 + height,
            "txid": txid(number), "outpoint": txid(number), "index": 0, "amount_atomic": amount, "coinbase": coinbase}


def spend(number, spent, height, amount="1000"):
    return {"type": "spend", "height": height, "block": block(height), "time": 1000 + height,
            "txid": txid(number), "outpoint": txid(spent), "index": 0, "amount_atomic": amount, "coinbase": False}


class History(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.path = str(Path(folder.name) / "wallet-history.sqlite")

    def read(self, chain, **options):
        return confirmed_wallet_summary(self.path, chain, SCRIPT, **options)

    def read_all(self, chain, **options):
        for _ in range(100):
            summary = self.read(chain, **options)
            if summary["scanned_through"] == summary["chain_height"]:
                return summary
        self.fail("The history never reached the head")

    def rows(self):
        with closing(sqlite3.connect(self.path)) as db:
            return (db.execute("SELECT count(*) FROM wallet_events").fetchone()[0],
                    db.execute("SELECT height FROM wallet_cursor").fetchone())

    def test_pages_of_24_blocks_until_the_head(self):
        chain = Chain(60, [receive(1, 5), receive(2, 30), receive(3, 59)])
        partial = self.read(chain)
        self.assertEqual(partial, {"scanned_through": 24, "chain_height": 60})
        self.assertEqual(self.read(chain), {"scanned_through": 48, "chain_height": 60})
        summary = self.read(chain)
        self.assertEqual(summary["scanned_through"], 60)
        self.assertEqual(summary["available_atomic"], "3000")
        self.assertEqual(chain.pages, [0, 24, 48])
        self.assertEqual([entry["confirmations"] for entry in summary["entries"]], [2, 31, 56])

    def test_a_synced_wallet_reads_nothing_new(self):
        chain = Chain(10, [receive(1, 5)])
        self.read_all(chain)
        summary = self.read(chain)
        self.assertEqual((summary["scanned_through"], summary["available_atomic"]), (10, "1000"))
        self.assertEqual(chain.pages[-1], 10)

    def test_new_blocks_continue_from_the_cursor(self):
        chain = Chain(10, [receive(1, 5)])
        self.read_all(chain)
        chain.height, chain.events = 12, chain.events + [receive(2, 12)]
        self.assertEqual(self.read(chain)["available_atomic"], "2000")

    def test_a_reorg_below_the_cursor_rebases(self):
        chain = Chain(30, [receive(1, 5)])
        self.read_all(chain)
        chain.height = 20  # The chain the gateway follows is now shorter: the cursor block is gone.
        self.assertEqual(self.read(chain), {"scanned_through": 0, "chain_height": 20})
        self.assertEqual(self.rows(), (0, None))
        self.assertEqual(self.read_all(chain)["available_atomic"], "1000")

    def test_a_bad_page_leaves_nothing(self):
        chain = Chain(30, [receive(1, 5), {**receive(2, 6), "index": -1}])
        with self.assertRaises(WorkConnectionError):
            self.read(chain)
        self.assertEqual(self.rows(), (0, None))

    def test_invalid_events(self):
        cases = {"kind": {"type": "other"}, "coinbase text": {"coinbase": "no"}, "index": {"index": 1 << 32},
                 "height below page": {"height": 0}, "height beyond page": {"height": 25},
                 "time": {"time": -1}, "receive txid": {"txid": txid(9)}, "amount": {"amount_atomic": "1.5"}}
        cases["coinbase spend"] = {**spend(2, 1, 6), "coinbase": True}
        for name, changes in cases.items():
            # The event goes into the raw page, as a faulty gateway would send it, on a fresh history.
            chain = Chain(30)
            chain.tamper = lambda reply, event={**receive(1, 5), **changes}: {**reply, "events": [event]}
            path = str(Path(self.path).with_name(f"history-{len(name)}-{abs(hash(name))}.sqlite"))
            with self.subTest(case=name), self.assertRaises((WorkConnectionError, ValueError)):
                confirmed_wallet_summary(path, chain, SCRIPT)
            with closing(sqlite3.connect(path)) as db:
                self.assertIsNone(db.execute("SELECT height FROM wallet_cursor").fetchone())

    def test_the_last_event_must_be_on_the_page_block(self):
        chain = Chain(24, [{**receive(1, 24), "block": "ef" * 32}])
        with self.assertRaises(WorkConnectionError):
            self.read(chain)

    def test_the_page_must_be_bound_to_its_cursor(self):
        tampers = {"through": lambda reply: {**reply, "through": reply["through"] - 1},
                   "through hash at head": lambda reply: {**reply, "through_hash": "ef" * 32},
                   "moved head": lambda reply: {**reply, "head_height": 31},
                   "rebase text": lambda reply: {**reply, "rebase": "false"},
                   "too many events": lambda reply: {**reply, "events": [receive(1, 5)] * 257}}
        for name, tamper in tampers.items():
            chain = Chain(20)
            chain.tamper = tamper
            with self.subTest(case=name), self.assertRaises(WorkConnectionError):
                self.read(chain)

    def test_a_spend_must_match_a_kept_output(self):
        with self.assertRaises(WorkConnectionError):
            self.read_all(Chain(30, [receive(1, 5), spend(2, 1, 6, amount="999")]))

    def test_spent_outputs_leave_the_balance(self):
        summary = self.read_all(Chain(30, [receive(1, 5), receive(2, 6, "500"), spend(3, 1, 7)]),
                                confirm_txid=txid(3))
        self.assertEqual(summary["available_atomic"], "500")
        self.assertTrue(summary["confirmed_payment"])

    def test_coinbase_maturity(self):
        chain = Chain(200, [receive(1, 100, coinbase=True), receive(2, 101, coinbase=True)])
        summary = self.read_all(chain)
        self.assertEqual((summary["available_atomic"], summary["immature_atomic"]), ("1000", "1000"))
        self.assertEqual((summary["reward_confirmations"], summary["reward_confirmations_since"]), (101, 0))

    def test_the_shorter_wait_starts_after_its_date(self):
        chain = Chain(200, [receive(1, 164, coinbase=True), receive(2, 165, coinbase=True)])
        begins = 1_900_000_000
        with mock.patch.dict(gold_chain_rules.SHORT_MATURITY_FROM, {GENESIS: begins}):
            for median, needed, sums in ((None, 101, ("0", "2000")), (begins - 1, 101, ("0", "2000")),
                                         (begins, 37, ("1000", "1000"))):
                chain.median = median
                summary = self.read_all(chain)
                self.assertEqual(summary["reward_confirmations"], needed)
                self.assertEqual(summary["reward_confirmations_since"], begins if needed == 37 else 0)
                self.assertEqual((summary["available_atomic"], summary["immature_atomic"]), sums)

    def test_coin_selection(self):
        chain = Chain(30, [receive(number, number, str(number * 100)) for number in range(1, 11)])
        summary = self.read_all(chain, payment=(1500, lambda count: 10 * count))
        self.assertEqual([coin["amount_atomic"] for coin in summary["selected"]], ["1000", "900"])
        self.assertEqual(summary["head_hash"], block(30))
        too_much = self.read(chain, payment=(10**6, lambda count: 0))
        self.assertNotIn("selected", too_much)

    def test_selection_stays_within_eight_inputs(self):
        chain = Chain(30, [receive(number, number, "100") for number in range(1, 21)])
        self.assertIn("selected", self.read_all(chain, payment=(800, lambda count: 0)))
        self.assertNotIn("selected", self.read(chain, payment=(801, lambda count: 0)))

    def test_an_unready_head_is_refused(self):
        chain = Chain(10)
        chain.status = lambda: {"ready": False, "head_hash": block(10), "head_height": 10}
        with self.assertRaises(WorkConnectionError):
            self.read(chain)


if __name__ == "__main__":
    unittest.main(verbosity=1)
