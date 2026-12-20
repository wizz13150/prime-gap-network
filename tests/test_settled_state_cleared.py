"""Plan 81, step 3, phase 8: once a block settles an issuer-free Gold, its retained state is cleared or set aside,
and nothing about it is read again at the next blocks.

1. Full node, open audit service: the opening, the answers, the receipt piece and the miner's own retained row
   (open_gold_audits table) are dropped when Core says the range is audited. Later blocks make no Core call for
   it, and the memory of settled requests is bounded.
2. Full node, self reservations: a piece past its hour E leaves the table at the next write (received or own);
   a claimed range's piece gives way to its owner's next ticket.
3. Light miner: its node names a retained report settled; the active record is set aside (".settled", never
   deleted), and no immediate duplicate is sent on the same head.
"""
from contextlib import ExitStack, closing
from pathlib import Path
import json
import sqlite3
import sys
import tempfile
import unittest
from unittest import mock

sys.dont_write_bytecode = True
TESTS = Path(__file__).resolve().parent
sys.path.insert(0, str(TESTS))
import test_open_audit_handoff as handoff_fakes  # noqa: E402  (FakeCycle)
import test_relay_open_audits as base  # noqa: E402  (fake Core, signer, reports, fake engine)
import test_self_reservations as reservations  # noqa: E402  (signed pieces)
import compact_audit_worker  # noqa: E402
from compact_audit_worker import WorkConnectionError, WorkServiceUnavailable  # noqa: E402
import gold_audit_proof  # noqa: E402
import open_gold_audits  # noqa: E402
import relay_open_audits  # noqa: E402
from compact_audit_worker import CompactAuditHandoff, compact_report_path  # noqa: E402
from gold_chain_rules import SELF_RESERVATION_RULES  # noqa: E402
from pgn_session import atomic_bytes  # noqa: E402
from relay_open_audits import OpeningKind, OpenAuditService, ReceiptKind  # noqa: E402
from report_commitment import canonical_bytes  # noqa: E402
from self_reservations import HOUR, SelfReservations  # noqa: E402

CHAIN, REQUEST = base.CHAIN, base.REQUEST


class RetainedProof(base.FakeCountProof):
    def pending_state(self):
        return {"blind": "00" * 32, "count_root": self.count_root}


def draw_calls(core):
    return sum(1 for method, _ in core.calls if method == "getpgngoldauditdraw")


class SettledStateTest(unittest.TestCase):
    def setUp(self):
        stack = ExitStack()
        self.addCleanup(stack.close)
        for module in (open_gold_audits, gold_audit_proof, relay_open_audits, compact_audit_worker):
            stack.enter_context(mock.patch.object(module, "rules_for", base.self_rules))
        self.folder = Path(stack.enter_context(tempfile.TemporaryDirectory()))
        self.core = base.FakeCore()

    def service(self, script, **options):
        service = OpenAuditService(base.HeightGateway(self.core, script), **options)
        self.addCleanup(service.stop)
        return service

    def test_node_drops_a_settled_audit_and_reads_nothing_after(self):
        # An auditor's node: the opening, its own answers (the engine's), a qualified receipt piece.
        auditor = self.service(base.AUDITOR, answer=base.worker(base.AUDITOR))
        opening = base.open_audit(base.report(), base.BEACON, base.CHALLENGER, base.sign, base.FakeCountProof(),
                                  nonce="9a" * 32)
        OpeningKind(auditor).deliver(OpeningKind.encode(CHAIN, opening))
        auditor.step()
        self.assertTrue(base.wait_for(lambda: base.AUDITOR in auditor.answers.get(REQUEST, {})))
        ReceiptKind(auditor).deliver(ReceiptKind.encode(CHAIN, REQUEST, 7, "ab" * 300))
        self.assertEqual(auditor.collect(), "ab" * 300)
        # The miner's node, its own Gold retained in its database. Without a challenger key it never opens it
        # itself: only the settlement of the opening it relays can clear that row.
        database = self.folder / "miner.sqlite"
        miner = self.service(base.OWNER, database=str(database))
        miner.own_gold(base.report(), RetainedProof(), base.COUNTS)
        miner.openings[REQUEST] = (opening, OpeningKind.encode(CHAIN, opening))  # opened as a peer saw it

        def own_rows():
            with closing(sqlite3.connect(database)) as db:
                return db.execute("SELECT COUNT(*) FROM open_gold_own").fetchone()[0]

        self.assertEqual(own_rows(), 1)

        self.core.mine(audited=7)  # a block carried the receipt
        auditor.step()
        miner.step()
        for _ in range(relay_open_audits.SETTLE_DEPTH):
            self.core.mine()
        auditor.step()
        miner.step()
        for service in (auditor, miner):
            self.assertEqual((service.openings, service.answers, service.receipt_pieces, service.own), ({}, {}, {}, {}))
            self.assertIn(REQUEST, service.settled)
        self.assertEqual(own_rows(), 0, "a restart never reloads a settled Gold")
        self.assertIsNone(auditor.collect(), "the receipt is never carried twice")

        before = draw_calls(self.core)
        for _ in range(3):
            self.core.mine()
            auditor.step()
            miner.step()
            auditor.collect()
        self.assertEqual(draw_calls(self.core), before, "nothing about a settled Gold is read at later blocks")

        with mock.patch.object(relay_open_audits, "MAX_SETTLED", 2):
            for request in ("c1" * 32, "c2" * 32):
                auditor._settle(request)
        self.assertEqual(list(auditor.settled), ["c1" * 32, "c2" * 32], "the oldest settled request is forgotten")

    def test_reservations_past_their_hour_leave_the_table(self):
        now = reservations.NOW
        store = SelfReservations(str(self.folder / "reservations.sqlite"), CHAIN, reservations.fake_verify,
                                 rules=SELF_RESERVATION_RULES, clock=lambda: now)

        def stored():
            with closing(sqlite3.connect(store.path)) as db:
                return sorted(db.execute("SELECT owner, range FROM self_reservations").fetchall())

        one, two = reservations.OWNER_ONE, reservations.OWNER_TWO
        self.assertIs(store.receive(reservations.piece(one, 5000, now + HOUR), now), True)
        self.assertIs(store.receive(reservations.piece(two, 5001, now + 60), now), True)
        later = now + 61
        self.assertIs(store.receive(reservations.piece(two, 5002, later + HOUR, "02" * 16), later), True)
        self.assertEqual(stored(), sorted([(one, "5000"), (two, "5002")]), "a piece past its hour left at the next write")
        # The node's own ticket: past E, the next reservation replaces it and the dead row is gone.
        signer = reservations.Signer(reservations.OWNER_ONE)
        later = now + HOUR + 1
        mine = store.reserve(signer, list(range(5000, 5200)), reservations.request_for, later)
        self.assertEqual([row for row in stored() if row[0] == one], [(one, str(mine.range))])
        # A claimed range (it left the chain window): the owner's next piece takes its place.
        claimed_window = {number for number in range(5000, 5200) if number != mine.range}
        nxt = reservations.piece(one, 5100 if mine.range != 5100 else 5101, later + HOUR, "03" * 16)
        self.assertIs(store.receive(nxt, later, open_ranges=claimed_window), True)
        self.assertEqual([row for row in stored() if row[0] == one], [(one, str(nxt.range))])

    def test_light_miner_sets_a_settled_report_aside(self):
        report = base.report()
        root = self.folder / "light"
        cycle = handoff_fakes.FakeCycle(mock.Mock(genesis=CHAIN), self.core, base.OWNER, root)
        handoff = CompactAuditHandoff(cycle, base.run_jobs, base.verify, lambda text: None)
        path = compact_report_path(root, REQUEST)
        path.parent.mkdir(parents=True)
        state = dict(genesis=CHAIN, owner=base.OWNER, request=REQUEST, range=report.range_number,
                     round=report.round_index, count_root=report.count_root, scientific_root=report.scientific_root,
                     assigned_ticket=report.assigned_ticket, ticket="7e" * 32, report_root="7f" * 32,
                     early_proof={"blind": "00" * 32, "count_root": report.count_root})
        atomic_bytes(path, canonical_bytes(state) + b"\n")
        sent = []

        def exchange(head, action, body):
            sent.append((action, [item["request"] for item in body["reports"]]))
            return dict(challenger=base.CHALLENGER, answer=[], open=[], settled=[REQUEST])

        handoff._open_audit_exchange = exchange
        self.assertEqual(handoff.open_audit_round(self.core.head), ())
        self.assertFalse(path.exists(), "the active record no longer exists under its name")
        aside = path.with_name(path.name + ".settled")
        self.assertEqual(json.loads(aside.read_bytes()), state, "set aside, never deleted")
        self.assertEqual(list(handoff._active()), [])
        handoff.open_audit_round(self.core.head)
        self.assertEqual(sent, [("work", [REQUEST]), ("work", [])], "no immediate retry at this head")

    def test_settled_gold_offers_its_rosettes_only_when_idle(self):
        """Since f946026 (8 Dec 2026) the round set settled Golds aside without their rosettes (Q/S/B/R stayed 0).
        Now the round still sets them aside at once, queues the rosettes, and offers them only when idle, a bounded
        number of times; a failing offer never blocks the round."""
        report = base.report()
        root = self.folder / "light"
        cycle = handoff_fakes.FakeCycle(mock.Mock(genesis=CHAIN), self.core, base.OWNER, root)
        cycle._ready_head = lambda: self.core.head
        handoff = CompactAuditHandoff(cycle, base.run_jobs, base.verify, lambda text, **_: None)
        handoff.rosette_builder = root / "builder"
        path = compact_report_path(root, REQUEST)
        path.parent.mkdir(parents=True)
        state = dict(genesis=CHAIN, owner=base.OWNER, request=REQUEST, range=report.range_number,
                     round=report.round_index, count_root=report.count_root, scientific_root=report.scientific_root,
                     assigned_ticket=report.assigned_ticket, ticket="7e" * 32, report_root="7f" * 32,
                     early_proof={"blind": "00" * 32, "count_root": report.count_root})
        atomic_bytes(path, canonical_bytes(state) + b"\n")
        handoff._open_audit_exchange = lambda head, action, body: dict(
            challenger=base.CHALLENGER, answer=[], open=[], settled=[REQUEST])
        offered = []

        def offer(p, st, rp, head, detailed):
            offered.append((p.name, st["request"], head))
            raise OSError("gateway down")

        handoff._offer_rosettes = offer
        self.assertEqual(handoff.open_audit_round(self.core.head), ())
        self.assertEqual(offered, [], "the round itself never offers rosettes")
        self.assertTrue(path.with_name(path.name + ".settled").exists(), "set aside at once, as before")
        for _ in range(10):
            handoff._offer_due_rosettes(lambda: False)
        self.assertEqual(len(offered), compact_audit_worker.ROSETTE_ATTEMPTS, "bounded retries, then given up")
        self.assertEqual(offered[0], (path.name + ".settled", REQUEST, self.core.head))
        self.assertEqual(len(handoff._rosettes_due), 0)

    def test_failed_audit_search_never_spends_rosette_attempts(self):
        """Real round, real errors: an unreachable node (its "work" exchange fails, the round returns nothing) never
        leads to a rosette offer; only a pass whose round got its node's answer does. A network failure of the
        offer itself is not an attempt."""
        report = base.report()
        root = self.folder / "light"
        cycle = handoff_fakes.FakeCycle(mock.Mock(genesis=CHAIN), self.core, base.OWNER, root)
        cycle._ready_head = lambda: self.core.head
        handoff = CompactAuditHandoff(cycle, base.run_jobs, base.verify, lambda text, **_: None)
        answers = iter([WorkServiceUnavailable("down"), WorkConnectionError("down"),
                        dict(challenger=base.CHALLENGER, answer=[], open=[], settled=[])])

        def exchange(head, action, body):
            item = next(answers)
            if isinstance(item, Exception):
                raise item
            return item

        handoff._open_audit_exchange = exchange
        handoff.try_one = lambda cancelled, head: None
        handoff._lookup_found_nothing = lambda asked: None
        offered = []

        def offer(p, st, rp, head, detailed):
            offered.append(1)
            raise WorkConnectionError("gateway down")

        handoff._offer_rosettes = offer
        handoff._rosettes_due["ab" * 32] = [root / "x.json.settled", dict(ticket="7e" * 32), report, 0]
        passes = []
        handoff._sleep_until_requested = lambda remaining, cancelled: passes.append(handoff._round_reached)
        handoff.prepare_audits(lambda: len(passes) >= 3, 1)
        self.assertEqual(passes, [False, False, True], "the real round reports whether its node answered")
        self.assertEqual(offered, [1], "two unreachable passes offer nothing; the answered one offers once")
        self.assertEqual(handoff._rosettes_due["ab" * 32][3], 0, "a network failure is not an attempt")

if __name__ == "__main__":
    unittest.main()
