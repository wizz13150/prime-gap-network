"""Reproduce the ordinary-ticket handoff without a local batch. No socket, signer or Core process."""
from base64 import b64encode
from contextlib import closing
from dataclasses import replace
from hashlib import sha256
from pathlib import Path
import sqlite3
import sys
import tempfile
from types import SimpleNamespace
import unittest
from unittest import mock

SOURCE = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(SOURCE / name) for name in ("src/engine/gold", "src/engine/runtime_host", "src/protocol")]

from compact_gold_batches import CompactGoldBatches
from gold_audit_proof import GoldReport, ReportBatch
from light_gateway import CoreObservationError
from open_gold_audits import OpenGoldAuditOpening, place_from_wire, place_wire, ticket_subject
from planned_gold_settlement import PlannedGoldSettlement
from relay_gold import PlacedBatchKind
from relay_open_audits import OpeningKind, OpenAuditService, report_wire

CHAIN = "61589578f155ffb8dd337592e76a11519a726e7154845296afd6a4e18180b37c"
PARENT, BLOCK, BEACON, TIP = ("11" * 32, "22" * 32, "33" * 32, "44" * 32)
OWNER, OTHER, CHALLENGER = ("0014" + c * 40 for c in "abc")
TICKET = GoldReport(CHAIN, "98" * 32, 8, 0, OWNER, "63" * 32, "64" * 32, "01")
WINNER = replace(TICKET, request="43" * 32, range_number=3, owner=OTHER)
REBLIND = replace(TICKET, count_root="93" * 32)


def stand_in(actor, message):
    return b64encode(sha256((actor + message).encode()).digest()).decode()


def signed_opening(report, place):
    opening = OpenGoldAuditOpening(report, BEACON, CHALLENGER, "bb" * 32, "-", "-", "4b" + "00"*160, place)
    return replace(opening, pledge=stand_in(CHALLENGER, opening.scope.pledge(opening.seal)),
                   acknowledgement=stand_in(report.owner, opening.scope.acknowledgement(opening.seal, opening.report_id)))


class Fixture:
    genesis, archive_free_gold = CHAIN, True
    work_signer = SimpleNamespace(verify=lambda a, s, m: s == stand_in(a, m))

    def __init__(self, path):
        self.chain = {15: PARENT, 16: BLOCK, 17: BEACON, 18: TIP}
        self.roots = {BLOCK: ReportBatch([WINNER, TICKET], True).root}
        self.headers = {block: dict(hash=block, height=h, previousblockhash=self.chain.get(h-1), confirmations=19-h)
                        for h, block in self.chain.items()}
        self.rpc = SimpleNamespace(call=self._call)
        self.calls = []
        self.gold_settlement = PlannedGoldSettlement(self, path)
        self.batches = self.gold_settlement.batches
        self.service = OpenAuditService(self, handoff=True, identity=OWNER, sign=stand_in,
                                        challenger=SimpleNamespace(script=CHALLENGER))
        self.preview = True
        self.ready = True

    def _head(self):
        height = max(self.chain)
        return dict(head_hash=self.chain[height], head_height=height, ready=self.ready)

    def _call(self, method, args):
        self.calls.append(method)
        if method == "getblockheader":
            return self.headers[args[0]]
        if method == "getblockhash":
            return self.chain[args[0]]
        if method == "getblock":
            script = self.batches._ROOT_PREFIX + self.roots.get(args[0], "")
            return {"tx": [{"vout": [{"scriptPubKey": {"hex": script}}]}]}
        if method == "getpgngoldauditdraw":
            if len(args) != 4:
                return None
            member = args[3]
            return dict(request_id=member["request_id"], report_id=member["report_id"], owner=member["owner"],
                        beacon=BEACON, audited=False, solo=False)
        if method == "pgnpreviewearlyaudit":
            return dict(counts_opening_verified=self.preview)
        raise AssertionError(method)

    def work(self, report=TICKET):
        return self.service.miner_work(OWNER, [report_wire(report)])

    def placed(self, parent, block, report):
        self.roots[block] = ReportBatch([WINNER, report], True).root
        kind = PlacedBatchKind(self)
        data = kind.encode(block, parent, self.roots[block],
                           [[r.request, r.owner, r.count_root, r.scientific_root] for r in (WINNER, report)])
        if kind.verify(data) is not True:
            raise AssertionError("invalid test batch")
        kind.deliver(data)

    def rows(self, table="report_places"):
        with closing(sqlite3.connect(self.batches.database)) as db:
            return db.execute("SELECT COUNT(*) FROM compact_gold_" + table).fetchone()[0]


class OpeningPlace(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.base = Path(tmp.name)
        self.a, self.b = self.node("A"), self.node("B")
        # A actually constructs and accepts its own batch. Only its opening goes to B.
        with closing(sqlite3.connect(self.a.batches.database)) as db, db:
            for r in (WINNER, TICKET):
                db.execute("INSERT INTO compact_gold_reports VALUES (?,?,?,?,?,?,?,?,?,?)",
                           (CHAIN, r.request, PARENT, str(r.range_number), r.round_index, r.owner,
                            r.count_root, r.scientific_root, PARENT, "test"))
            key = CHAIN, PARENT, WINNER.request
            root = self.a.batches._create(db, key)
            self.assertEqual(root, self.a.roots[BLOCK])
            self.a.batches.accept(db, key, root, BLOCK, 16)
        self.expected = self.a.work()
        self.place = place_from_wire(self.expected["open"][0]["place"])
        self.opening = signed_opening(TICKET, self.place)

    def node(self, name):
        node = Fixture(self.base / (name + ".sqlite"))
        self.addCleanup(node.service.stop)
        return node

    def receive(self, opening=None, *, before_delivery=None):
        kind = OpeningKind(self.b.service)
        piece = kind.encode(CHAIN, opening or self.opening)
        self.assertIs(kind.verify(piece), True)
        if before_delivery is not None:
            before_delivery()
        kind.deliver(piece)

    def test_own_ticket_in_a_block_holds_the_close_until_opened(self):
        # 14 Dec 2026: miner 7c9af504 closed right after blocks 201 and 296; nobody could audit its tickets.
        # Horizon closes only when its node says no own ticket in a block waits for its opening.
        self.assertEqual(self.a.service.own_openings_pending(), 1, "the ticket of block BLOCK waits for its opening")
        kind = OpeningKind(self.a.service)
        piece = kind.encode(CHAIN, self.opening)
        self.assertIs(kind.verify(piece), True)
        kind.deliver(piece)
        self.assertEqual(self.a.service.own_openings_pending(), 0, "opened: Horizon may close")
        self.assertIsNone(self.b.service.own_openings_pending(), "a node whose miner never asked has no answer")
        self.assertIsNone(self.a.service.own_openings_pending(fresh=-1), "an old answer is no answer")

    def test_restart_after_delivery_before_any_work_query(self):
        self.receive()
        self.b.service.stop()
        restarted = self.node("B")
        # B never received a placed batch nor a work query before this clean restart.
        self.assertEqual(restarted.work(), self.expected)
        self.assertEqual(restarted.rows(), 1)
        for table in ("batches", "batch_members", "reports", "placed_batches"):
            self.assertEqual(restarted.rows(table), 0)
        self.assertFalse(restarted.service.openings)
        self.assertFalse(restarted.service.answers)
        self.assertFalse(restarted.service.receipt_pieces)
        self.assertFalse(restarted.service.settled)

    def test_restart_after_miner_open_without_relay_delivery(self):
        # A light miner presents its own opening to a different full node. Only the
        # challenger of this node adds the pledge, as on the open-audit-open route.
        self.b.service.challenger.sign = stand_in
        o = self.opening
        payload = dict(report=report_wire(o.report), beacon=o.beacon, nonce=o.nonce,
                       acknowledgement=o.acknowledgement, opening=o.opening, place=place_wire(o.place))
        with mock.patch.object(OpeningKind, "deliver", side_effect=AssertionError("unexpected relay")):
            result = self.b.service.miner_open(OWNER, payload)
            self.assertEqual(result, dict(request=o.subject, opened=True))
            self.assertEqual(self.b.service.openings[o.subject][0], o)
            self.assertEqual(self.b.calls.count("pgnpreviewearlyaudit"), 1)
            self.b.service.stop()
        restarted = self.node("B")
        self.assertEqual(restarted.work(), self.expected)
        self.assertEqual(restarted.rows(), 1)
        self.assertEqual(restarted.rows("batches"), 0)
        self.assertFalse(restarted.service.receipt_pieces)

    def test_duplicate_delivery_keeps_only_one_path(self):
        self.receive()
        self.receive()
        self.assertEqual(self.b.rows(), 1)
        self.assertEqual(len(self.b.service.openings), 1)
        self.assertEqual(self.b.work()["open"], [])

    def test_recover_on_demand_after_busy_database(self):
        with closing(sqlite3.connect(self.b.batches.database)) as db:
            db.execute("BEGIN IMMEDIATE")
            self.receive()
            self.assertIn(self.opening.subject, self.b.service.openings)
            self.assertEqual(self.b.rows(), 0)
            db.rollback()
        self.assertEqual(self.b.work()["open"], [])
        self.assertEqual(self.b.rows(), 1)
        self.assertEqual(self.node("B").work(), self.expected)

    def test_delivery_on_fork_does_not_save_path(self):
        def reorg():
            self.b.chain[16] = "55"*32
        self.receive(before_delivery=reorg)
        self.assertEqual(self.b.rows(), 0)
        self.assertEqual(self.node("B").work()["open"], [])

    def test_core_unavailable_at_delivery(self):
        with mock.patch.object(self.b, "_call", side_effect=CoreObservationError("not ready")):
            self.receive()
        self.assertEqual(self.b.rows(), 0)
        self.assertIn(self.opening.subject, self.b.service.openings)
        self.assertEqual(self.b.work()["open"], [])
        self.assertEqual(self.b.rows(), 1)

    def test_receive_opening_then_restart(self):
        self.assertEqual(self.b.work()["open"], [])
        self.receive()
        self.assertEqual(self.b.work()["open"], [])  # already opened, no duplicate
        self.assertEqual(self.b.rows(), 1)
        self.assertEqual(self.b.service._report_place(TICKET, 18), self.a.service._report_place(TICKET, 18))
        self.receive()
        self.assertEqual(self.b.work()["settled"], [])
        self.assertEqual(self.b.rows(), 1)
        for table in ("batches", "batch_members", "reports", "placed_batches"):
            self.assertEqual(self.b.rows(table), 0)
        self.assertEqual(self.node("B").work(), self.expected)

    def test_two_carriers_same_owner(self):
        self.b.placed(PARENT, BLOCK, TICKET)
        self.b.placed(BEACON, TIP, REBLIND)
        # A competing leaf sorts first. The exact leaf must still be found.
        self.assertEqual(self.b.work(), self.expected)
        self.assertEqual(self.b.work(REBLIND)["open"][0]["place"]["block"], TIP)

    def test_wrong_roots_owner_and_position(self):
        self.b.placed(PARENT, BLOCK, TICKET)
        for r in (REBLIND, replace(TICKET, scientific_root="94"*32), replace(TICKET, owner=OTHER)):
            self.assertIsNone(self.b.service._report_place(r, 18))
        with closing(sqlite3.connect(self.b.batches.database)) as db, db:
            db.execute("UPDATE compact_gold_report_places SET position=1-position")
        self.assertEqual(self.b.work()["open"], [])

    def test_lag_and_fork_then_return(self):
        def inactive():
            self.b.headers[BLOCK]["confirmations"] = -1
        self.receive(before_delivery=inactive)
        self.assertEqual(self.b.rows(), 0)
        self.assertIsNone(self.b.service._report_place(TICKET, 15))
        self.assertIsNone(self.b.service._report_place(TICKET, 18))
        self.assertEqual(self.b.rows(), 0)
        self.b.headers[BLOCK]["confirmations"] = 3
        self.b.chain[16] = "55"*32
        self.assertIsNone(self.b.service._report_place(TICKET, 18))
        self.assertEqual(self.b.rows(), 0)
        self.b.chain[16] = BLOCK
        self.b.work()
        restarted = self.node("B")
        restarted.chain[16] = "55"*32
        self.assertEqual(restarted.work()["open"], [])
        restarted.chain[16] = BLOCK
        self.assertEqual(restarted.work(), self.expected)

    def test_opening_alone_never_proves_the_wrong_leaf(self):
        block, pos, path = self.place
        for r, place in ((TICKET, (block, pos ^ 1, path)), (TICKET, (block, pos, ("aa"*32,))),
                         (TICKET, (TIP, pos, path)), (REBLIND, self.place), (replace(TICKET, owner=OTHER), self.place)):
            self.b.service.openings.clear()
            # Even a permissive preview double cannot replace the local Merkle check.
            self.receive(signed_opening(r, place))
            self.assertIsNone(self.b.service._report_place(TICKET, 18))
            self.assertEqual(self.b.rows(), 0)

    def test_no_preview_or_no_signature_no_recovery(self):
        kind = OpeningKind(self.b.service)
        self.assertIs(kind.verify(kind.encode(CHAIN, replace(self.opening, acknowledgement="QUJD"))), False)
        self.b.preview = False
        self.assertIs(kind.verify(kind.encode(CHAIN, self.opening)), False)
        self.assertEqual(self.b.work()["open"], [])
        self.assertEqual(self.b.rows(), 0)

    def test_no_implicit_gold_or_extra_slot(self):
        self.receive()
        self.b.work()
        self.assertEqual(len(self.opening.partitions), 2)
        self.assertEqual(len(set().union(*self.opening.partitions)), 8)
        self.assertEqual(self.opening.subject, ticket_subject(TICKET.request, TICKET.owner))
        self.assertNotEqual(self.opening.subject, TICKET.request)
        self.assertEqual(self.b.service.receipt_pieces, {})
        self.assertEqual(self.b.service.answers, {})
        self.assertEqual(self.b.service.settled, {})
        self.assertEqual(self.b.rows("batches"), 0)


if __name__ == "__main__":
    unittest.main()
