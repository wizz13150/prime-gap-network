"""Near-miss (rosette) claims waiting for a Gold block: compact_gold_rosettes.

A full node keeps each claim Core verified until a Gold block carries it. Claims Core
already sees confirmed are dropped, the block's byte budget is respected, and a claim
Core refuses at the publication tip is left out by splitting the batch. A damaged row
or two claims for the same record must not stop the Gold block.
(Code audit I13: the module had no direct test.)

Run against another copy of the engine: PGN_GOLD_SOURCE=<folder> python test_compact_gold_rosettes.py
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

from compact_gold_rosettes import CompactGoldRosettes, claim_wire_key, rosette_entries, rosettes_in  # noqa: E402
from gold_audit_proof import MAX_GOLD_SCRIPT_BYTES, ROSETTE_TAG, rosette_batch  # noqa: E402
from gold_publication import pushed_payload  # noqa: E402
from horizon_core_rpc import CoreRpcError  # noqa: E402
from horizon_gold_proof import compact  # noqa: E402
from light_gateway import CoreObservationError, HeadChanged, InvalidScope  # noqa: E402

GENESIS, HEAD = "ab" * 32, "cd" * 32


def request_hex(n):
    return f"{n:02x}" + "fe" * 31


def make_entry(n, segment=3, record=7, proof=b"\xaa" * 40, combined=False):
    seg = segment | (0x8000_0000 if combined else 0)
    return bytes.fromhex(request_hex(n))[::-1] + seg.to_bytes(4, "little") + compact(record) + proof


def gap_hex(n):
    return f"{n:02x}" + "9c" * 31


class Claim:
    def __init__(self, n, **options):
        self.n, self.entry, self.gap, self.request = n, make_entry(n, **options), gap_hex(n), request_hex(n)
        self.key = claim_wire_key(self.entry)


def script_of(*claims):
    return rosette_batch((c.key, c.entry) for c in claims)


class FakeCore:
    def __init__(self):
        self.claims = {}         # entry -> Claim
        self.confirmed = set()   # gaps already carried by a Gold block
        self.refused = set()     # gaps Core refuses at this tip
        self.calls = []
        self.tamper = None
        self.fail = None

    def call(self, method, params):
        assert method == "getpgnrosetteclaims"
        self.calls.append(params)
        head, script = params
        if self.fail is not None:
            raise self.fail
        payload = pushed_payload(bytes.fromhex(script), ROSETTE_TAG)
        found = [c for e, c in self.claims.items() if e in payload]
        if any(c.gap in self.refused for c in found):
            raise CoreRpcError(-25, "Rosette claim is not valid at this tip")
        result = dict(head=head, claims=[dict(gap=c.gap, request=c.request, confirmed=c.gap in self.confirmed,
                                              entry=c.entry.hex()) for c in found])
        return self.tamper(result) if self.tamper else result


class FakeGateway:
    def __init__(self, core):
        self.rpc, self.genesis, self.tip = core, GENESIS, HEAD

    def _ready_head(self, head, label):
        if head != self.tip:
            raise HeadChanged(label)
        return {"head_hash": head, "height": 12}


class Case(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.database = str(Path(tmp.name) / "rosettes.sqlite")
        self.core = FakeCore()
        self.queue = CompactGoldRosettes(FakeGateway(self.core), self.database)

    def claims(self, *numbers, **options):
        made = [Claim(n, **options) for n in numbers]
        for c in made:
            self.core.claims[c.entry] = c
        return made

    def stage(self, *claims):
        return self.queue.stage({"head_hash": HEAD, "claims": script_of(*claims)})

    def queued(self):
        with closing(sqlite3.connect(self.database)) as db:
            return [row[0] for row in db.execute("SELECT gap FROM compact_gold_rosette_claims ORDER BY gap")]

    def carried(self, script):
        if script is None:
            return []
        payload = pushed_payload(bytes.fromhex(script), ROSETTE_TAG)
        return sorted(c.gap for e, c in self.core.claims.items() if e in payload)


class WireKey(unittest.TestCase):
    def test_the_key_is_request_segment_and_record(self):
        entry = make_entry(5, segment=0x1234, record=300, combined=True)
        key = claim_wire_key(entry)
        self.assertEqual(key, (bytes.fromhex(request_hex(5))[::-1], 0x1234, 300))
        self.assertEqual(claim_wire_key(make_entry(5, segment=0x1234, record=300)), key)

    def test_truncated_or_noncanonical_records_are_refused(self):
        base = make_entry(1)[:36]
        for name, entry in {"short": base[:38], "fd small": base + b"\xfd\x05\x00" + b"\x00" * 4,
                            "fe small": base + b"\xfe\x05\x00\x00\x00" + b"\x00" * 4,
                            "fd cut": base + b"\xfd\x05"}.items():
            with self.subTest(name), self.assertRaises(ValueError):
                claim_wire_key(entry)
        self.assertEqual(claim_wire_key(base + b"\xfd\x00\x01" + b"\x00")[2], 256)


class Staging(Case):
    def test_verified_claims_are_queued_and_confirmed_ones_dropped(self):
        a, b, c = self.claims(1, 2, 3)
        answer = self.stage(a, b)
        self.assertEqual((answer["schema"], answer["verified"], answer["head_hash"]),
                         ("PGN_LIGHT_ROSETTE_CLAIMS_V1", 2, HEAD))
        self.assertEqual(self.queued(), sorted([a.gap, b.gap]))
        self.core.confirmed.add(a.gap)
        self.stage(a, c)
        self.assertEqual(self.queued(), sorted([b.gap, c.gap]))

    def test_malformed_outputs_are_refused_before_core(self):
        good = script_of(*self.claims(1))
        for payload in (None, {"head_hash": HEAD}, {"head_hash": HEAD, "claims": good, "x": 1},
                        {"head_hash": "0" * 64, "claims": good}, {"head_hash": HEAD, "claims": b"\x6a"},
                        {"head_hash": HEAD, "claims": ""}, {"head_hash": HEAD, "claims": good.upper()},
                        {"head_hash": HEAD, "claims": "6a" + good[2:4]},
                        {"head_hash": HEAD, "claims": good[:-2]},
                        {"head_hash": HEAD, "claims": "ab" * (MAX_GOLD_SCRIPT_BYTES + 1)}):
            with self.subTest(payload=str(payload)[:60]), self.assertRaises(InvalidScope):
                self.queue.stage(payload)
        self.assertEqual(self.core.calls, [])

    def test_core_refusals_and_failures(self):
        a, = self.claims(1)
        for code in (-8, -25):
            self.core.fail = CoreRpcError(code, "refused")
            with self.subTest(code=code), self.assertRaises(InvalidScope):
                self.stage(a)
        for failure in (CoreRpcError(-1, "boom"), ):
            self.core.fail = failure
            with self.assertRaises(CoreObservationError):
                self.stage(a)
        self.assertEqual(self.queued(), [])

    def test_an_incoherent_core_answer_is_refused(self):
        a, b = self.claims(1, 2)
        bad = {
            "other head": lambda r: {**r, "head": "ef" * 32},
            "no claims": lambda r: {**r, "claims": []},
            "not a dict": lambda r: [r],
            "bad gap": lambda r: {**r, "claims": [{**r["claims"][0], "gap": "XY"}]},
            "confirmed not bool": lambda r: {**r, "claims": [{**r["claims"][0], "confirmed": 0}]},
            "upper entry": lambda r: {**r, "claims": [{**r["claims"][0], "entry": a.entry.hex().upper()}]},
            "truncated entry": lambda r: {**r, "claims": [{**r["claims"][0], "entry": a.entry.hex()[:70]}]},
            "other request": lambda r: {**r, "claims": [{**r["claims"][0], "entry": b.entry.hex()}]},
            "no entry": lambda r: {**r, "claims": [{k: v for k, v in r["claims"][0].items() if k != "entry"}]},
        }
        for name, tamper in bad.items():
            self.core.tamper = tamper
            with self.subTest(name), self.assertRaises(CoreObservationError):
                self.stage(a)
        self.assertEqual(self.queued(), [])

    def test_a_moved_tip_saves_nothing(self):
        a, = self.claims(1)
        self.queue.gateway.tip = "ee" * 32
        with self.assertRaises(HeadChanged):
            self.stage(a)
        self.assertEqual((self.queued(), self.core.calls), ([], []))

    def test_a_broken_database_is_an_observation_error(self):
        a, = self.claims(1)
        with closing(sqlite3.connect(self.database)) as db, db:
            db.execute("DROP TABLE compact_gold_rosette_claims")
        with self.assertRaisesRegex(CoreObservationError, "unavailable"):
            self.stage(a)
        with self.assertRaisesRegex(CoreObservationError, "unavailable"):
            self.queue.for_block(HEAD, 10_000)


class ForBlock(Case):
    def test_no_budget_or_no_claim_gives_nothing(self):
        self.assertIsNone(self.queue.for_block(HEAD, 10_000))
        self.stage(*self.claims(1))
        for budget in (0, -5):
            self.assertIsNone(self.queue.for_block(HEAD, budget))

    def test_all_queued_claims_ride_in_one_verified_batch(self):
        made = self.claims(1, 2, 3)
        self.stage(*made)
        before = len(self.core.calls)
        script = self.queue.for_block(HEAD, 100_000)
        self.assertEqual(self.carried(script), sorted(c.gap for c in made))
        self.assertEqual(script, script_of(*made))
        self.assertEqual(len(self.core.calls) - before, 1)

    def test_the_budget_skips_what_does_not_fit_but_keeps_looking(self):
        big = self.claims(1, proof=b"\xbb" * 400)[0]
        small = self.claims(2, 3)
        self.stage(big, *small)
        budget = 2 * len(small[0].entry) + 80
        self.assertEqual(self.carried(self.queue.for_block(HEAD, budget)), sorted(c.gap for c in small))
        self.assertEqual(len(self.queued()), 3)

    def test_a_long_queue_in_a_block_of_2_mb_never_exceeds_one_proof(self):
        """23 Dec 2026: with 1.9 MB of room, 1.5 MB of claims made a proof nothing accepts, and the Gold was lost."""
        for batch in range(3):
            self.queue.stage(dict(head_hash=HEAD, claims=script_of(
                *self.claims(*range(1 + 5 * batch, 6 + 5 * batch), proof=b"\xaa" * 100_000))))
        script = self.queue.for_block(HEAD, 1_900_000)
        self.assertLessEqual(len(script), 2 * MAX_GOLD_SCRIPT_BYTES)
        self.assertEqual(sum(c.entry in bytes.fromhex(script) for c in self.core.claims.values()), 9)

    def test_claims_already_confirmed_are_dropped_from_the_queue(self):
        made = self.claims(1, 2, 3)
        self.stage(*made)
        self.core.confirmed.add(made[1].gap)
        self.assertEqual(self.carried(self.queue.for_block(HEAD, 100_000)), sorted([made[0].gap, made[2].gap]))
        self.assertEqual(self.queued(), sorted([made[0].gap, made[2].gap]))

    def test_all_confirmed_gives_nothing(self):
        made = self.claims(1, 2)
        self.stage(*made)
        self.core.confirmed.update(c.gap for c in made)
        self.assertIsNone(self.queue.for_block(HEAD, 100_000))
        self.assertEqual(self.queued(), [])

    def test_a_claim_refused_at_the_tip_is_left_out_by_splitting(self):
        made = self.claims(1, 2, 3, 4, 5)
        self.stage(*made)
        self.core.refused.add(made[2].gap)
        kept = sorted(c.gap for c in made if c is not made[2])
        self.assertEqual(self.carried(self.queue.for_block(HEAD, 100_000)), kept)
        # Kept for a later tip where it may become valid again.
        self.assertEqual(len(self.queued()), 5)

    def test_a_relay_fault_is_reported_for_the_block_builder(self):
        self.stage(*self.claims(1))
        self.core.fail = CoreRpcError(-1, "boom")
        with self.assertRaises(CoreObservationError):
            self.queue.for_block(HEAD, 100_000)

    def test_a_damaged_row_does_not_stop_the_gold_block(self):
        made = self.claims(1, 2)
        self.stage(*made)
        with closing(sqlite3.connect(self.database)) as db, db:
            db.execute("INSERT INTO compact_gold_rosette_claims VALUES (?,?,?)", (GENESIS, "00" + "11" * 31, b"\x01" * 20))
            db.execute("INSERT INTO compact_gold_rosette_claims VALUES (?,?,?)", (GENESIS, "01" + "11" * 31, "text"))
        self.assertEqual(self.carried(self.queue.for_block(HEAD, 100_000)), sorted(c.gap for c in made))

    def test_two_claims_for_the_same_record_do_not_stop_the_gold_block(self):
        plain = self.claims(1)[0]
        twin = Claim(1, combined=True)
        twin.gap = "ff" + "9c" * 31
        self.core.claims[twin.entry] = twin
        self.stage(plain)
        self.stage(twin)
        self.assertEqual(len(self.queued()), 2)
        self.assertEqual(self.carried(self.queue.for_block(HEAD, 100_000)), [plain.gap])

    def test_claims_of_another_testnet_are_never_used(self):
        self.stage(*self.claims(1))
        self.queue.gateway.genesis = "12" * 32
        self.assertIsNone(self.queue.for_block(HEAD, 100_000))


if __name__ == "__main__":
    unittest.main()
