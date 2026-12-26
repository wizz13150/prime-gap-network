import struct
import sys
import time
import unittest
from dataclasses import replace
from hashlib import sha256
from pathlib import Path
from unittest.mock import patch


ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / "src/engine" / folder) for folder in ("runtime_host", "gold")]

from extra_corpus_chain import ScanIncomplete, read_inventory
from gold_chain_rules import COLOUR_RULES
from horizon_gold_proof import compact, push
from horizon_range_awards import DUE_GOLD


GENESIS = "551f12d3bf09cd5a48522b80be1846b2df42713422ef93602ceaf86aaa7437bd"


def hex_id(number):
    return f"{number:064x}"


def numbered_block(height):
    return hex_id(1_000_000 + height) if height else GENESIS


def field(data):
    return compact(len(data)) + data


def integer(number):
    return field(number.to_bytes((number.bit_length() + 7) // 8, "big"))


def coinbase(outputs):
    return b"\x01\0\0\0\x01" + bytes(36) + b"\0" + bytes(4) + compact(len(outputs)) + b"".join(
        struct.pack("<Q", value) + field(script) for value, script in outputs
    )


def envelope(tag, data):
    return b"\x6a" + push(tag) + push(data)


def evidence(lower, gap):
    return b"PGN certified gap V1\0" + integer(lower) + integer(gap)


def gold_proof(request, details, lower, gap):
    return envelope(b"PGNPROOF-UNAPPROVED-1", b"PGN/SCIENCE-BLOCK/1\0" + bytes.fromhex(request)[::-1]
                    + bytes.fromhex(details) + bytes(2 + 4 + 1 + 8) + field(evidence(lower, gap)))


def report(number, *, settled=1, key=None, physical=None, a2=None, owner="51", include=None, details=None):
    key = key or hex_id(10_000 + number)
    genesis_request = physical or key
    a2 = a2 or hex_id(100_000 + number)
    gold = key == genesis_request
    include = include or settled
    start = 1_000_003 + (number - 1) * 1_000_000
    end = start + 1_000_000
    ticket = hex_id(200_000 + number)
    view = dict(request_id=key, gold=gold, ticket=ticket, report_root=a2, height=settled,
                block=numbered_block(settled), deposit_block=numbered_block(include), deposit_height=include,
                miner_script=owner, state="audits_passed", scientific_accepted=True,
                rosette_target_numerator=24, rosette_target_denominator=1)
    lease = dict(request=genesis_request, ticket_number=str(number), start=str(start), end=str(end),
                 state="audits_passed", report_root=a2, miner_script=owner, gold=gold, settlement_height=settled)
    audit = dict(request_id=key, audited=True, details_root=details or hex_id(300_000 + number),
                 jobs=[dict(slot=slot, issued=1, actor=f"5{slot + 3}", passed_height=settled, state="passed")
                       for slot in (0, 1)])
    if not gold:
        view["ticket_request"] = audit["ticket_request"] = genesis_request
    return view, audit, lease


class FixtureRpc:
    def __init__(self, rows=(), height=1, *, outputs=None, due=None):
        self.rows = rows
        self.height = height
        self.outputs = outputs or {}
        self.due = due or {}
        self.calls = []
        self.mutate = None

    def call(self, method, params):
        self.calls.append((method, params))
        if method == "getpgnworkview":
            kind, offset, limit, exact, corpus = params
            assert exact is None and corpus
            rows = self.rows[offset:offset + limit]
            result = dict(kind=kind, offset=offset, limit=limit, corpus=True, schema="PGN_WORK_VIEW_V1",
                          reports=[row[0].copy() for row in rows], audits=[row[1].copy() for row in reversed(rows)],
                          state=dict(genesis=GENESIS, height=self.height, bestblockhash=numbered_block(self.height),
                                     active_lease_count=len(self.rows), lease_offset=offset,
                                     leases=[row[2].copy() for row in reversed(rows)]))
            return self.mutate(result) if self.mutate else result
        if method == "getblockhash":
            return numbered_block(params[0])
        block = params[-1] if method == "getrawtransaction" else params[0]
        height = int(block, 16) - 1_000_000
        if method == "getblock":
            return dict(hash=block, height=height, confirmations=self.height - height + 1,
                        previousblockhash=numbered_block(height - 1), tx=[hex_id(height)],
                        merit_target_q16=24 * 65536, time=1_700_000_000 + height * 86_400)
        if method == "getrawtransaction":
            return coinbase(self.outputs.get(height, [(0, b"\x51")])).hex()
        if method == "getpgnduepayments":
            return self.due.get(height, [])
        if method == "getblockheader":
            return dict(merit_target_q16=24 * 65536)
        raise AssertionError(method)


class ExtraCorpusChainTests(unittest.TestCase):
    def test_inventory_4200(self):
        rpc = FixtureRpc(tuple(report(number) for number in range(1, 4201)))
        started = time.perf_counter()
        inventory = read_inventory(rpc, GENESIS)
        seconds = time.perf_counter() - started
        self.assertEqual(len(inventory.reports), 4200)
        self.assertEqual(len(inventory.events), 4200)
        self.assertEqual([params[1] for method, params in rpc.calls if method == "getpgnworkview"],
                         list(range(0, 4200, 100)))
        print(f"Inventory: {len(inventory.events)} audited rows across 42 pages in {seconds:.3f} s")

    def test_short_page_or_changed_tip_is_incomplete(self):
        rpc = FixtureRpc([report(1), report(2)])
        old = read_inventory(rpc, GENESIS, page_size=1)
        for fault in ("short", "tip", "invalid_audit"):
            with self.subTest(fault=fault):
                def mutate(page):
                    if page["offset"] == 1:
                        if fault == "short":
                            page["reports"].clear()
                        elif fault == "tip":
                            page["state"]["bestblockhash"] = hex_id(900)
                        else:
                            page["audits"].clear()
                    return page
                rpc.mutate = mutate
                with self.assertRaises(ScanIncomplete):
                    read_inventory(rpc, GENESIS, page_size=1, previous=old)
                self.assertEqual(len(old.reports), 2)

    def test_settlement_and_inclusion_are_distinct_and_event_joins_are_exact(self):
        physical = hex_id(70)
        duplicate = report(1, settled=669, include=1, physical=physical, key=hex_id(71), a2=hex_id(73))
        same = report(1, settled=670, include=1, key=physical, a2=hex_id(73))
        rival = report(1, settled=668, include=1, physical=physical, key=hex_id(72), a2=hex_id(74), owner="52")
        lower = 1_000_003
        segment = b"fixture segment"
        other_root = sha256(b"PGN range root V1\0" + bytes.fromhex(rival[0]["ticket"]) + integer(lower)
                            + integer(1_000_000) + compact(100) + sha256(segment).digest()).hexdigest()
        rival[1]["details_root"] = other_root
        rosette_payload = (b"PGN/GOLD-ROSETTE-CLAIMS/1\0" + compact(1) + bytes.fromhex(physical)[::-1]
                           + bytes(4 + 1 + 1) + field(segment) + field(evidence(lower, 322)))
        outputs = {
            1: [(0, b"\x51"), (0, gold_proof(physical, same[1]["details_root"], lower, 340))],
            671: [(0, b"\x51"), (0, envelope(b"PGN-GOLD-ROSETTE-CLAIMS-1", rosette_payload))],
        }
        rpc = FixtureRpc([same, duplicate, rival], 671, outputs=outputs)
        inventory = read_inventory(rpc, GENESIS)
        identities = [identity for identity, _ in inventory.events]
        self.assertEqual(identities[0], identities[1])
        self.assertNotEqual(identities[0], identities[2])
        self.assertEqual(inventory.reports[identities[0]].inclusion_height, 1)
        self.assertEqual(inventory.reports[identities[0]].metadata["audit_date"], "2025-09-14")
        self.assertNotEqual(inventory.reports[identities[0]].metadata["audit_date"],
                            inventory.reports[identities[2]].metadata["audit_date"])
        self.assertEqual(inventory.events[0][1]["golds"][0]["height"], 1)
        self.assertEqual(inventory.events[2][1]["rosettes"][0]["award"], "silver")
        self.assertFalse(inventory.events[1][1]["rosettes"])

    def test_deferred_awards_and_extension(self):
        row = report(1)
        request = row[0]["request_id"]
        lower = 1_000_003
        due = {2: [dict(award=colour, request_id=request, owner="51", lower_prime=str(lower), gap=str(gap))
                   for colour, gap in (("gold", 340), ("red", 300))]}
        proof = DUE_GOLD + bytes.fromhex(request)[::-1] + integer(lower) + integer(340)
        outputs = {2: [(0, b"\x51"), (0, envelope(b"PGNPROOF-UNAPPROVED-1", proof))]}
        with patch("extra_corpus_chain.rules_for", return_value=replace(COLOUR_RULES, payable_gaps_from=1)):
            previous = read_inventory(FixtureRpc([row], 2, outputs=outputs, due=due), GENESIS)
            rpc = FixtureRpc([row], 3, outputs=outputs, due=due)
            next_inventory = read_inventory(rpc, GENESIS, previous=previous)
        event = next_inventory.events[0][1]
        self.assertEqual([award["award"] for award in event["golds"] + event["rosettes"]], ["gold", "red"])
        self.assertEqual(event["audit_date"], "2023-11-15")
        self.assertNotIn(("getblock", [numbered_block(2), 1]), rpc.calls)
        self.assertTrue(previous.is_current(rpc))

    def test_chain_reorganization_after_complete_pages(self):
        class Fork(FixtureRpc):
            def call(self, method, params):
                if method == "getblockhash":
                    return hex_id(999)
                return super().call(method, params)
        with self.assertRaises(ScanIncomplete):
            read_inventory(Fork([report(1)]), GENESIS)
