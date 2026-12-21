"""Alex, 20 Dec 2026: lighten the nodes without losing a function. Bench zero-doublon44 (WIZZ): a node asked its Core for
the head 250 to 340 times a minute, 250 of them only to list its own announcements every two seconds."""
from contextlib import closing
import os
from pathlib import Path
import sqlite3
import sys
import tempfile
import threading
import time
import types
import unittest
from unittest import mock
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / "src/engine/gold"), str(ROOT / "src/engine/runtime_host"), str(ROOT / "src/protocol"),
                str(ROOT / "tests")]

import autonomous_rounds
from autonomous_audits import Placed
from autonomous_deposit import Deposit
from autonomous_index import VALIDATED
import autonomous_witness_proto as proto
import light_gateway
from light_gateway import LightGateway
from neighbour_relay import NeighbourRelay
from native_work_transport import ReplyRouter
import test_autonomous_audits as audits
from test_neighbour_relay import FakeCore
import witness_curve


class Node(LightGateway):
    def __init__(self):
        self.genesis, self.genesis_work, self.tip, self.asked = "0" * 64, False, "a" * 64, []

    def _call(self, method, args=None):
        self.asked.append(method)
        return dict(bestblockhash=self.tip, blocks=7, headers=7, initialblockdownload=False)


class Kind:
    """A kind of piece whose list begins by the head, then checks it again before it writes."""

    def __init__(self, name, node, between=lambda: None):
        self.name, self.node, self.between, self.heads = name, node, between, []

    def pieces(self):
        first = self.node._head()
        self.between()
        self.heads.append((first["head_hash"], self.node._head()["head_hash"]))
        yield from ()


class SweepHead(unittest.TestCase):
    def setUp(self):
        self.node = Node()
        self.relay = NeighbourRelay(FakeCore(), ReplyRouter(FakeCore()), lambda: None, sweep_head=self.node.sweep_head)

    def add(self, count, **options):
        return [self.relay.add_kind(Kind(f"kind{i}", self.node, **options)) for i in range(count)]

    def test_a_sweep_reads_the_head_once_to_open_its_lists(self):
        self.add(7)
        self.relay.publish_kinds()
        self.assertEqual(self.relay.stats["errors"], 0)
        self.assertEqual(len(self.node.asked), 1 + 7)  # one opening for all, and every check before a write

    def test_a_check_inside_a_list_still_sees_a_block_that_came_meanwhile(self):
        kind, = self.add(1, between=lambda: setattr(self.node, "tip", "b" * 64))
        self.relay.publish_kinds()
        self.assertEqual(kind.heads, [("a" * 64, "b" * 64)])

    def test_a_list_after_the_delay_reads_the_head_again(self):
        first, second = self.add(2)
        first.between = lambda: (setattr(self.node, "tip", "b" * 64), time.sleep(0.06))
        with mock.patch.object(light_gateway, "SWEEP_HEAD_SECONDS", 0.05):
            self.relay.publish_kinds()
        self.assertEqual(second.heads, [("b" * 64, "b" * 64)])

    def test_outside_a_sweep_every_reading_asks_core(self):
        self.add(1)
        self.relay.publish_kinds()
        self.node.tip = "c" * 64
        self.assertEqual(self.node._head()["head_hash"], "c" * 64)
        with self.node.sweep_head():  # another thread, another node: never this sweep's head
            seen = []
            thread = threading.Thread(target=lambda: seen.append(self.node._head()["head_hash"]))
            self.node.tip = "d" * 64
            thread.start()
            thread.join()
            self.assertEqual(seen, ["d" * 64])
            self.assertEqual(Node()._head()["head_hash"], "a" * 64)

    def test_a_node_that_is_not_ready_is_asked_again(self):
        self.add(3)
        ready, self.node._call = self.node._call, lambda method, args=None: (
            self.node.asked.append(method), dict(bestblockhash="a" * 64, blocks=7, headers=9, initialblockdownload=False))[1]
        self.relay.publish_kinds()
        self.assertEqual(len(self.node.asked), 6)


class DepositPoints(unittest.TestCase):
    """Bench zero-doublon46 (WIZZ, 20 Dec 2026): the audits thread checked the same 100 points at every turn."""

    def curve(self):
        asked = []

        def lift(raw):
            asked.append(raw)
            return witness_curve._lift_x(raw)
        curve = types.ModuleType("counting curve")
        curve.secp256k1 = types.SimpleNamespace(GE=types.SimpleNamespace(from_bytes_xonly=lift))
        return curve, asked

    def report(self, data):
        return types.SimpleNamespace(chain="0" * 64, request="1" * 64, count_root=proto._public_nodes(data)[1].hex())

    def test_the_points_of_a_deposit_are_checked_once(self):
        curve, asked = self.curve()
        data = b"".join(witness_curve.compute_xonly_pubkey((i + 1).to_bytes(32, "big"))[0] for i in range(100))
        roots = {proto.check_deposit(curve, self.report(data), bytes(bytearray(data))).root for _ in range(5)}
        self.assertEqual((len(asked), len(roots)), (100, 1))

    def test_the_reader_of_the_blocks_brings_its_own_curve(self):
        """It trusts the points Core checked, with a plain namespace: such a curve cannot be a cache key."""
        data = b"".join(witness_curve.compute_xonly_pubkey((i + 1).to_bytes(32, "big"))[0] for i in range(100))
        for curve in (VALIDATED, witness_curve, VALIDATED):
            self.assertEqual(proto.check_deposit(curve, self.report(data), data).root, self.report(data).count_root)

    def test_a_curve_that_trusts_never_vouches_for_one_that_checks(self):
        data = b"\xff" * 3200
        proto.check_deposit(VALIDATED, self.report(data), data)
        with self.assertRaises(ValueError):
            proto.check_deposit(witness_curve, self.report(data), data)

    def test_the_report_is_still_compared_every_time(self):
        curve, _ = self.curve()
        data = b"".join(witness_curve.compute_xonly_pubkey((i + 1).to_bytes(32, "big"))[0] for i in range(100))
        proto.check_deposit(curve, self.report(data), data)
        other = self.report(data)
        other.count_root = "2" * 64
        with self.assertRaises(ValueError):
            proto.check_deposit(curve, other, data)

    def test_a_false_deposit_is_refused_every_time(self):
        curve, _ = self.curve()
        data = b"\xff" * 3200  # above the field: never a point
        for _ in range(3):
            with self.assertRaises(ValueError):
                proto.check_deposit(curve, self.report(data), data)


class FinishedReports(unittest.TestCase):
    """Bench zero-doublon46 (WIZZ, 20 Dec 2026): a report audited in its block was read and asked of Core again at
    every turn until its hour was over; the node then read a new block 18 to 26 s late."""
    HEIGHT = 110

    def setUp(self):
        with patch.object(audits, "key", witness_curve):
            scripts = [audits.submit(number, False).script for number in (1, 2, 3)]
        self.deposits = [Deposit.read(audits.CHAIN, script, witness_curve, audits.verify) for script in scripts]
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        store = os.path.join(folder.name, "publications")
        with closing(sqlite3.connect(store)) as db, db:
            db.execute("CREATE TABLE compact_gold_deposits (genesis,request_id,report_id,script,deadline)")
            db.executemany("INSERT INTO compact_gold_deposits VALUES (?,?,?,?,?)", [
                (audits.CHAIN, d.report.request, d.report.identity[::-1].hex(), script, int(time.time()) + 3600)
                for d, script in zip(self.deposits, scripts)])
        self.branch, self.asked, self.read = 0, [], []
        service = types.SimpleNamespace(
            genesis=audits.CHAIN, settled={}, _verify=audits.verify, rpc=types.SimpleNamespace(call=self.core),
            gateway=types.SimpleNamespace(gold_settlement=types.SimpleNamespace(database=store)))
        self.rounds = autonomous_rounds.AutonomousRounds(service, witness_curve, lambda *_: True)
        self.rules = types.SimpleNamespace(prior_anchor_open=lambda _: True)
        read = Deposit.read

        def counted(*args):
            self.read.append(args[1])
            return read(*args)
        counting = patch.object(autonomous_rounds, "Deposit", types.SimpleNamespace(read=counted))
        counting.start()
        self.addCleanup(counting.stop)

    def core(self, method, params):
        self.asked.append((method, params[2]))
        return {"audited": True}

    def hash(self, height):
        return "%064x" % (height * 1000 + (self.branch if height >= self.HEIGHT - 1 else 0))

    def block(self, height):
        """The first two reports are in the block before the tip."""
        held = self.deposits[:2] if height == self.HEIGHT - 1 and not self.branch else ()
        return self.hash(height), self.hash(height - 1), tuple(
            Placed(d, height, self.hash(height), i, ("ab" * 32,)) for i, d in enumerate(held))

    def turn(self):
        index = self.rounds.index
        while not index.advance(100, self.HEIGHT, self.hash, self.block):
            pass
        for subject in index.pending():  # Core: both audits of these reports are in a block
            index.settle(subject)
        self.asked.clear()
        self.read.clear()
        found = self.rounds._prior_jobs(self.rules, self.hash(self.HEIGHT), self.HEIGHT, index.pending(), {})
        self.assertEqual(found, {})
        return [request for _, request in self.asked], len(self.read)

    def test_a_report_audited_in_its_block_is_not_read_again(self):
        self.assertEqual([self.turn() for _ in range(3)], [([self.deposits[2].report.request], 1)] * 3)

    def test_it_is_asked_again_when_its_block_leaves_the_branch(self):
        self.turn()
        self.branch = 7
        self.assertEqual((sorted(self.turn()[0])), sorted(d.report.request for d in self.deposits))

    def test_an_index_of_another_tip_decides_nothing(self):
        self.turn()
        self.asked.clear()
        self.rounds._prior_jobs(self.rules, "f" * 64, self.HEIGHT, {}, {})
        self.assertEqual(len(self.asked), 3)


if __name__ == "__main__":
    unittest.main()
