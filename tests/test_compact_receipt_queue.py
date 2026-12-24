"""Gold audit receipts waiting for a Gold block: compact_receipt_queue.CompactReceiptQueue.

A full node keeps every verified audit receipt until a Gold block settles it. Each receipt
is checked by Core when it arrives, checked again when the tip moves, dropped once Core
says it is stale or settled, and taken back from blocks that left the chain. The fake
Core here holds receipts that are valid, stale or settled, and a small chain with a fork.
(Code audit I13: the module had no direct test.)

Run against another copy of the engine: PGN_GOLD_SOURCE=<folder> python test_compact_receipt_queue.py
"""
from contextlib import closing
import os
from pathlib import Path
import sqlite3
import sys
import tempfile
import unittest

SOURCE = Path(os.environ.get("PGN_GOLD_SOURCE") or Path(__file__).resolve().parents[1] / "src/engine/gold")
sys.path[:0] = [str(SOURCE), str(SOURCE.parents[1] / "protocol"), str(SOURCE.parent / "runtime_host")]

from compact_receipt_queue import CompactReceiptQueue  # noqa: E402
from gold_audit_proof import MAX_GOLD_SCRIPT_BYTES, receipt_batch, receipt_batch_bytes  # noqa: E402
from light_gateway import BlockUnknown, CoreObservationError, HeadChanged, InvalidScope  # noqa: E402

GENESIS = "ab" * 32
ROOT, A1, A2, B1 = "c0" * 32, "a1" * 32, "a2" * 32, "b1" * 32


def request_id(n):
    # Letters in every id, so a case change would show.
    return f"{n:02x}" + "ef" * 31


def entry_for(request, filler=0xcd, size=112):
    return bytes.fromhex(request)[::-1] + bytes([filler]) * (size - 32)


class CoreError(Exception):
    def __init__(self, message, code=None):
        super().__init__(message)
        self.code = code


class FakeCore:
    """Answers getpgncompactreceipts, getblockheader and getpgnauditstate like Core does."""

    def __init__(self):
        self.tip = A2
        self.known = {}          # request -> entry bytes Core can verify
        self.stale = set()       # requests Core rejects with -25
        self.audited = set()     # requests already settled on the current branch
        self.blocks = {}         # block hash -> requests it carried
        self.headers = {ROOT: dict(confirmations=3, previousblockhash=None),
                        A1: dict(confirmations=2, previousblockhash=ROOT),
                        A2: dict(confirmations=1, previousblockhash=A1),
                        B1: dict(confirmations=-1, previousblockhash=ROOT)}
        self.calls = []
        self.tamper = None
        self.fail = None
        self.header_failure = None

    def call(self, method, params):
        self.calls.append((method, params))
        if method == "getblockheader":
            if self.header_failure is not None:
                raise self.header_failure
            if params[0] not in self.headers:
                raise CoreError("Block not found", -5)
            return self.headers[params[0]]
        assert method == "getpgncompactreceipts"
        head, kind, value = params
        if self.fail is not None:
            raise self.fail
        if head != self.tip:
            raise CoreError("The accepted tip changed")
        if kind == "script":
            found = [r for r, e in self.known.items() if e.hex() in value]
        else:
            if value not in self.blocks:
                raise CoreError("Expected a validated orphan Gold block", -8)
            found = [r for r in self.blocks[value] if r not in self.audited and r not in self.stale]
        if kind == "script" and any(r in self.stale or r in self.audited for r in found):
            raise CoreError("Gold audit receipt is stale, invalid or already settled", -25)
        result = dict(genesis=GENESIS, head_hash=head,
                      entries=[dict(request_id=r, entry=self.known[r].hex()) for r in found])
        return self.tamper(result) if self.tamper else result


class FakeGateway:
    def __init__(self, core):
        self.core, self.rpc, self.genesis = core, core, GENESIS

    def _ready_head(self, head, label):
        if head != self.core.tip:
            raise HeadChanged(f"{label} head changed")
        return {"head_hash": head, "height": 7}

    def _call(self, method, params):
        # As LightGateway._call: Core's -5 for getblockheader becomes BlockUnknown, any other
        # failure an observation error.
        self.core.calls.append((method, params))
        if method == "getblockheader":
            if self.core.header_failure is not None:
                raise CoreObservationError("Core read getblockheader failed")
            if params[0] not in self.core.headers:
                raise BlockUnknown("Core read getblockheader failed")
            return self.core.headers[params[0]]
        assert method == "getpgnauditstate"
        requests = params[3]
        return [dict(request_id=r, audited=r in self.core.audited) for r in requests]


class QueueCase(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.database = str(Path(self.tmp.name) / "gateway.sqlite")
        self.core = FakeCore()
        self.queue = CompactReceiptQueue(FakeGateway(self.core), self.database)

    def add(self, *numbers, filler=0xcd):
        requests = [request_id(n) for n in numbers]
        for r in requests:
            self.core.known[r] = entry_for(r, filler)
        return requests

    def stage(self, *requests, head=None):
        script = receipt_batch(self.core.known[r] for r in requests)
        return self.queue.stage({"head_hash": head or self.core.tip, "receipt": script})

    def collect(self, winner=None, max_bytes=MAX_GOLD_SCRIPT_BYTES, head=None):
        return self.queue.collect({"head_hash": head or self.core.tip,
                                   "winner": winner or "99" * 32, "max_bytes": max_bytes})

    def stored(self):
        with closing(sqlite3.connect(self.database)) as db:
            return [row[0] for row in db.execute("SELECT request_id FROM compact_gold_receipts ORDER BY rowid")]

    def carried(self, answer):
        script = answer["receipt"]
        return [] if script is None else [r for r, e in self.core.known.items() if e.hex() in script]


class Staging(QueueCase):
    def test_a_verified_receipt_is_kept_and_named(self):
        requests = self.add(1, 2)
        answer = self.stage(*requests)
        self.assertEqual(answer["schema"], "PGN_LIGHT_COMPACT_RECEIPTS_V1")
        self.assertEqual((answer["head_hash"], answer["height"]), (A2, 7))
        self.assertEqual(sorted(answer["staged"]), sorted(requests))
        self.assertEqual(sorted(self.stored()), sorted(requests))

    def test_malformed_submissions_are_refused_before_core(self):
        good = receipt_batch([entry_for(request_id(1))])
        for payload in (None, [], {"head_hash": A2}, {"receipt": good},
                        {"head_hash": A2, "receipt": good, "extra": 1},
                        {"head_hash": A2.upper(), "receipt": good}, {"head_hash": "0" * 64, "receipt": good},
                        {"head_hash": A2, "receipt": ""}, {"head_hash": A2, "receipt": 5},
                        {"head_hash": A2, "receipt": "ab" * (MAX_GOLD_SCRIPT_BYTES + 1)}):
            with self.subTest(payload=str(payload)[:60]), self.assertRaises(InvalidScope):
                self.queue.stage(payload)
        self.assertEqual(self.core.calls, [])

    def test_an_old_head_is_refused(self):
        requests = self.add(1)
        with self.assertRaises(HeadChanged):
            self.stage(*requests, head=A1)
        self.assertEqual(self.stored(), [])

    def test_a_tip_change_inside_core_becomes_head_changed(self):
        requests = self.add(1)
        self.core.fail = CoreError("The accepted tip changed")
        with self.assertRaises(HeadChanged):
            self.stage(*requests)

    def test_a_stale_or_settled_receipt_is_a_scope_refusal(self):
        stale, settled = self.add(1, 2)
        self.core.stale.add(stale)
        self.core.audited.add(settled)
        for r in (stale, settled):
            with self.subTest(request=r), self.assertRaises(InvalidScope):
                self.stage(r)
        self.assertEqual(self.stored(), [])

    def test_any_other_core_failure_is_an_observation_error(self):
        requests = self.add(1)
        for failure in (CoreError("Gold audit receipt is stale, invalid or already settled", -8),
                        CoreError("something else", -25), RuntimeError("connection reset")):
            self.core.fail = failure
            with self.subTest(failure=repr(failure)), self.assertRaises(CoreObservationError) as caught:
                self.stage(*requests)
            self.assertNotIsInstance(caught.exception, HeadChanged)

    def test_an_incoherent_core_answer_is_refused(self):
        requests = self.add(1)
        r = requests[0]
        good = self.core.known[r].hex()
        bad = {
            "other genesis": lambda x: {**x, "genesis": "cd" * 32},
            "other head": lambda x: {**x, "head_hash": A1},
            "entries not a list": lambda x: {**x, "entries": {}},
            "bad request id": lambda x: {**x, "entries": [dict(request_id=r.upper(), entry=good)]},
            "too short": lambda x: {**x, "entries": [dict(request_id=r, entry=good[:192])]},
            "upper case hex": lambda x: {**x, "entries": [dict(request_id=r, entry=good.upper())]},
            "not hex": lambda x: {**x, "entries": [dict(request_id=r, entry="zz" * 100)]},
            "other identity": lambda x: {**x, "entries": [dict(request_id=r, entry=entry_for(request_id(2)).hex())]},
            "id not reversed": lambda x: {**x, "entries": [dict(request_id=r,
                                                               entry=(bytes.fromhex(r) + b"\xcd" * 80).hex())]},
        }
        for name, tamper in bad.items():
            self.core.tamper = tamper
            with self.subTest(name), self.assertRaises(CoreObservationError):
                self.stage(*requests)
        self.assertEqual(self.stored(), [])

    def test_a_broken_database_is_an_observation_error(self):
        requests = self.add(1)
        with closing(sqlite3.connect(self.database)) as db, db:
            db.execute("DROP TABLE compact_gold_receipts")
        with self.assertRaisesRegex(CoreObservationError, "storage unavailable"):
            self.stage(*requests)


class Collection(QueueCase):
    def test_the_winner_never_settles_its_own_receipt(self):
        first, second, third = self.add(1, 2, 3)
        self.stage(first, second, third)
        answer = self.collect(winner=second)
        self.assertEqual(sorted(self.carried(answer)), sorted([first, third]))
        self.assertEqual(self.collect(winner=first)["receipt"], receipt_batch(
            [self.core.known[second], self.core.known[third]]))

    def test_nothing_waiting_gives_no_receipt(self):
        self.assertIsNone(self.collect()["receipt"])

    def test_the_byte_budget_is_respected_oldest_first(self):
        requests = self.add(1, 2, 3)
        for r in requests:
            self.stage(r)
        one = receipt_batch_bytes(1, 112)
        answer = self.collect(max_bytes=one)
        self.assertEqual(self.carried(answer), requests[:1])
        two = receipt_batch_bytes(2, 224)
        self.assertEqual(self.carried(self.collect(max_bytes=two)), requests[:2])
        self.assertEqual(self.carried(self.collect(max_bytes=one - 1)), [])

    def test_the_request_of_a_gold_is_accepted_whatever_the_size_of_a_block(self):
        # The smallest proof leaves the largest budget: 1.93 MB since the blocks of 2 MB, above the bound of one script.
        from gold_audit_proof import publication_receipt_budget
        budget = publication_receipt_budget("", "")
        self.assertGreater(budget, MAX_GOLD_SCRIPT_BYTES)
        with self.assertRaises(InvalidScope):
            self.collect(max_bytes=budget)
        self.assertIsNone(self.collect(max_bytes=min(budget, MAX_GOLD_SCRIPT_BYTES))["receipt"])

    def test_malformed_requests_are_refused(self):
        for payload in (None, {"head_hash": A2, "winner": "99" * 32},
                        {"head_hash": A2, "winner": "99" * 32, "max_bytes": 0},
                        {"head_hash": A2, "winner": "99" * 32, "max_bytes": MAX_GOLD_SCRIPT_BYTES + 1},
                        {"head_hash": A2, "winner": "99" * 32, "max_bytes": True},
                        {"head_hash": A2, "winner": "99" * 32, "max_bytes": 10.0},
                        {"head_hash": A2, "winner": "nope", "max_bytes": 10},
                        {"head_hash": A2, "winner": "99" * 32, "max_bytes": 10, "x": 1}):
            with self.subTest(payload=str(payload)[:70]), self.assertRaises(InvalidScope):
                self.queue.collect(payload)

    def test_on_the_same_tip_nothing_is_verified_again(self):
        requests = self.add(1, 2)
        self.stage(*requests)
        self.collect()
        before = len(self.core.calls)
        self.collect()
        self.assertEqual(self.core.calls[before:], [])


class NewTip(QueueCase):
    def move_to(self, tip, confirmations):
        self.core.tip = tip
        for block, value in confirmations.items():
            self.core.headers[block]["confirmations"] = value

    def test_receipts_still_valid_on_the_new_tip_are_checked_in_one_call(self):
        requests = self.add(1, 2, 3)
        self.stage(*requests)
        self.collect()
        self.core.headers[A2] = dict(confirmations=2, previousblockhash=A1)
        new_tip = "a3" * 32
        self.core.headers[new_tip] = dict(confirmations=1, previousblockhash=A2)
        self.core.tip = new_tip
        before = len(self.core.calls)
        self.assertEqual(sorted(self.carried(self.collect())), sorted(requests))
        checks = [c for c in self.core.calls[before:] if c[0] == "getpgncompactreceipts"]
        self.assertEqual(len(checks), 1)

    def test_one_stale_receipt_is_found_by_splitting_and_only_it_is_dropped(self):
        requests = self.add(1, 2, 3, 4, 5)
        self.stage(*requests)
        self.collect()
        new_tip = "a3" * 32
        self.core.headers[new_tip] = dict(confirmations=1, previousblockhash=A2)
        self.core.headers[A2]["confirmations"] = 2
        self.core.tip = new_tip
        self.core.stale.add(requests[3])
        kept = [r for r in requests if r != requests[3]]
        self.assertEqual(self.carried(self.collect()), kept)
        self.assertEqual(sorted(self.stored()), sorted(kept))

    def test_receipts_settled_by_a_gold_block_are_dropped_without_verification(self):
        requests = self.add(1, 2, 3)
        self.stage(*requests)
        self.collect()
        new_tip = "a3" * 32
        self.core.headers[new_tip] = dict(confirmations=1, previousblockhash=A2)
        self.core.headers[A2]["confirmations"] = 2
        self.core.tip = new_tip
        self.core.audited.update(requests[:2])
        before = len(self.core.calls)
        self.assertEqual(self.carried(self.collect()), requests[2:])
        self.assertEqual(self.stored(), requests[2:])
        states = [c for c in self.core.calls[before:] if c[0] == "getpgnauditstate"]
        self.assertEqual(len(states), 1)
        self.assertEqual(sorted(states[0][1][3]), sorted(requests))
        checks = [c[1][2] for c in self.core.calls[before:] if c[0] == "getpgncompactreceipts"]
        self.assertTrue(all(self.core.known[r].hex() not in script for script in checks for r in requests[:2]))

    def test_settled_retires_the_bytes_of_included_receipts(self):
        requests = self.add(1, 2)
        self.stage(*requests)
        self.collect()
        new_tip = "a3" * 32
        self.core.headers[new_tip] = dict(confirmations=1, previousblockhash=A2)
        self.core.headers[A2]["confirmations"] = 2
        self.core.tip = new_tip
        self.core.audited.update(requests)
        self.queue.settled(new_tip)
        self.assertEqual(self.stored(), [])

    def test_receipts_of_blocks_that_left_the_chain_are_taken_back(self):
        waiting, in_a1, in_a2 = self.add(1, 2, 3)
        self.stage(waiting)
        self.collect()                        # the queue now remembers A2 as its last head
        self.core.blocks = {A2: [in_a2], A1: [in_a1]}
        self.move_to(B1, {A2: -1, A1: -1, ROOT: 2, B1: 1})
        answer = self.collect()
        self.assertEqual(sorted(self.carried(answer)), sorted([waiting, in_a1, in_a2]))
        self.assertEqual(sorted(self.stored()), sorted([waiting, in_a1, in_a2]))
        walked = [c[1][0] for c in self.core.calls if c[0] == "getblockheader"]
        self.assertEqual(walked, [A2, A1, ROOT])

    def test_a_disconnected_block_core_cannot_read_does_not_stop_the_walk(self):
        self.add(1)
        in_a1 = self.add(2)[0]
        self.stage(request_id(1))
        self.collect()
        self.core.blocks = {A1: [in_a1]}       # A2 is not a validated orphan for Core
        self.move_to(B1, {A2: -1, A1: -1, ROOT: 2, B1: 1})
        self.assertIn(in_a1, self.carried(self.collect()))

    def test_a_remembered_head_from_a_rebuilt_chain_does_not_block_collection(self):
        # WIZZ, 8 Dec: the queue remembered block 127 of the chain rebuilt on 7 Dec. Core no
        # longer knew it, every collection failed with 503, and no Gold block came for 8 hours.
        waiting = self.add(1)[0]
        self.stage(waiting)
        with closing(sqlite3.connect(self.database)) as db, db:
            db.execute("UPDATE compact_gold_receipt_head SET head=?", ("de" * 32,))
        answer = self.collect()
        self.assertEqual(self.carried(answer), [waiting])
        with closing(sqlite3.connect(self.database)) as db:
            self.assertEqual(db.execute("SELECT head FROM compact_gold_receipt_head").fetchone()[0], self.core.tip)

    def test_any_other_header_failure_is_still_an_observation_error(self):
        self.stage(*self.add(1))
        self.collect()
        self.move_to(B1, {A2: -1, A1: -1, ROOT: 2, B1: 1})
        self.core.header_failure = CoreError("Work queue depth exceeded", -32603)
        with self.assertRaises(CoreObservationError):
            self.collect()

    def test_the_gateway_names_only_minus_5_as_an_unknown_block(self):
        from light_gateway import LightGateway
        gateway = object.__new__(LightGateway)
        gateway.rpc = self.core
        with self.assertRaises(BlockUnknown):
            gateway._call("getblockheader", ["de" * 32])
        self.core.header_failure = CoreError("Work queue depth exceeded", -32603)
        with self.assertRaises(CoreObservationError) as caught:
            gateway._call("getblockheader", [A1])
        self.assertNotIsInstance(caught.exception, BlockUnknown)

    def test_older_receipts_stay_ahead_of_newer_ones(self):
        old = self.add(5)
        self.stage(*old)
        newer = self.add(1, 2)
        for r in newer:
            self.stage(r)
        self.assertEqual(self.carried(self.collect()), old + newer)
        new_tip = "a3" * 32
        self.core.headers[new_tip] = dict(confirmations=1, previousblockhash=A2)
        self.core.headers[A2]["confirmations"] = 2
        self.core.tip = new_tip
        self.assertEqual(self.carried(self.collect()), old + newer)

    def test_a_tip_that_moves_during_collection_saves_nothing(self):
        requests = self.add(1, 2)
        self.stage(*requests)
        self.collect()
        new_tip = "a3" * 32
        self.core.headers[new_tip] = dict(confirmations=1, previousblockhash=A2)
        self.core.headers[A2]["confirmations"] = 2
        self.core.tip = new_tip
        real = self.queue.gateway._ready_head
        seen = []

        def moving(head, label):
            seen.append(label)
            if len(seen) == 2:
                raise HeadChanged("moved")
            return real(head, label)

        self.queue.gateway._ready_head = moving
        with self.assertRaises(HeadChanged):
            self.collect()
        with closing(sqlite3.connect(self.database)) as db:
            heads = {row[0] for row in db.execute("SELECT checked_head FROM compact_gold_receipts")}
            mark = db.execute("SELECT head FROM compact_gold_receipt_head").fetchone()[0]
        self.assertEqual((heads, mark), ({A2}, A2))


if __name__ == "__main__":
    unittest.main()
