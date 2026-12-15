"""Production Work handoff, peer validators and batch stores with an offline Core.

Only the RPC transcript, keys, native count proof and scientific CPU/GPU are fixtures.
No receipt appears in a simulated block before the production service qualifies it.
"""
from dataclasses import replace
from hashlib import sha256
from pathlib import Path
import json
import sqlite3
import tempfile
import unittest
from unittest.mock import patch

import test_relay_open_audits as f
from test_opening_place import CHAIN
from test_open_audit_handoff import FakeCycle
import compact_audit_worker as worker
from gold_audit_proof import GoldReport, ReportBatch
from open_gold_audits import ticket_subject
from planned_gold_settlement import PlannedGoldSettlement
from relay_gold import PlacedBatchKind
from relay_open_audits import (OpenAuditService, OpeningKind, AnswerKind, ReceiptKind,
                               open_audit_route)
from report_commitment import canonical_bytes


def block(height, branch="main"):
    return sha256(f"M15/{height}/{branch}".encode()).hexdigest()


def report(ticket, *, chain=CHAIN, request=None, owner=f.OWNER):
    return GoldReport(chain, request or f"{ticket:064x}", ticket - 1, 0, owner,
                      f.FakeCountProof.count_root, "5c"*32, f.LEASE)


def subject(r, gold=True):
    return r.request if gold else ticket_subject(r.request, r.owner)


class Core:
    """Accepted tips and audit draws, always keyed by the exact claim or member."""
    def __init__(self):
        self.height = 0
        self.chain = {}
        self.roots = {}
        self.claims = {}
        self.settled = set()
        self.preview = {}
        self.checked = {}
        self.orphans = {}

    def move(self, h):
        self.height = h
        return self.at(h)

    def at(self, height):
        return self.chain.get(height, block(height))

    @property
    def head(self):
        return self.at(self.height)

    def include(self, r, h, gold=True):
        self.claims[r.range_number, gold] = r, h, self.at(h)

    def call(self, method, args):
        if method == "getblockhash":
            return self.at(args[0])
        if method == "getblockheader":
            if args[0] in self.orphans:
                h = self.orphans[args[0]]
                return dict(hash=args[0], height=h, previousblockhash=self.at(h-1), confirmations=-1)
            h = next(i for i in range(self.height + 1) if self.at(i) == args[0])
            return dict(hash=args[0], height=h, previousblockhash=self.at(h-1),
                        confirmations=self.height+1-h)
        if method == "getblock":
            prefix = "6a18"+b"PGN-GOLD-AUDIT-REPORTS-1".hex()+"20"
            return {"tx": [{"vout": [{"scriptPubKey": {"hex": prefix+self.roots[args[0]]}}]}]}
        if method == "getpgngoldauditdraw":
            assert args[1] == self.head
            gold = len(args) < 4
            entry = self.claims.get((args[0], gold))
            if entry is None:
                return None
            r, height, claimed = entry
            if self.height < height or self.at(height) != claimed:
                return None
            rid = r.identity[::-1].hex()
            if not gold:
                assert args[3] == dict(block=claimed, request_id=r.request, report_id=rid, owner=r.owner)
            draw = dict(request_id=r.request, report_id=rid, owner=r.owner, bootstrap=False,
                        solo=False, audited=subject(r, gold) in self.settled,
                        start=str(f.START), end=str(f.END), target_numerator="55",
                        target_denominator="2", entries=3, ranked=[])
            if self.height > height:
                beacon = self.at(height+1)
                draw.update(beacon=beacon, seed=f.open_audit_seed(r.chain, beacon, r.request, rid),
                            ranked=[f.AUDITOR, f.OTHER], window=2)
                if len(args) > 2:
                    draw['drawn'] = args[2] in draw['ranked']
            return draw
        if method == 'pgnpreviewearlyaudit':
            if len(args) == 6:
                return dict(counts_opening_verified=len(bytes.fromhex(args[5])) == 161)
            if args[0] is None:
                return self.checked[args[7]]
            opening = self.preview[args[1]]
            assert args[0] == opening.beacon
            chosen = args[6]
            assert len(chosen) == 2 and {a['actor'] for a in chosen} == {f.AUDITOR, f.OTHER}
            for slot, a in enumerate(chosen):
                indices = opening.partitions[slot]
                msg = opening.audit.answer_challenge(slot, a['actor'], tuple(str(f.COUNTS[i]) for i in indices))
                assert f.verify(a['actor'], a['signature'], msg)
            receipt = sha256(canonical_bytes(args)).hexdigest()*4
            result = dict(answers_verified=True, compact_counts_opening_verified=True,
                          challenge_anchor=opening.beacon, audit_seed=opening.seed,
                          report_id=opening.report_id, receipt_hex=receipt)
            self.checked[receipt] = result
            return result
        raise AssertionError(method)


class Peer(f.HeightGateway):
    archive_free_gold = True
    light_door = True
    early_audit_challenges = None

    def __init__(self, core, script, genesis, db):
        super().__init__(core, script, genesis=genesis)
        self._call = core.call
        self.gold_settlement = PlannedGoldSettlement(self, db)
        self.batches = self.gold_settlement.batches
        self.open_audits = OpenAuditService(self, identity=script, challenger=f.FakeChallenger(), handoff=True)
        self.pages = []
        self.actions = []

    def _ready_head(self, expected, operation):
        assert self.rpc.head == expected
        return self._head()

    def exchange_open_audit(self, head, action, payload):
        self.actions.append(action)
        if action == 'work':
            self.pages.append([r['request'] for r in payload['reports']])
        return open_audit_route(self, action, dict(payload, head_hash=head))


class Dialogue(unittest.TestCase):
    genesis = CHAIN

    def setUp(self):
        self.core = Core()
        self.pins = {}
        self.notes = []
        connect = sqlite3.connect
        self.enterContext(patch.object(sqlite3, 'connect', lambda path, **kw: connect(path, uri=True, **kw)))
        def synthetic_proof(helper, counts, *, retained):
            self.assertEqual(list(map(int, counts)), list(f.COUNTS))
            result = f.FakeCountProof()
            result.count_root = retained['count_root']
            return result
        self.enterContext(patch.object(worker.EarlyGoldCountProof, 'create', synthetic_proof))
        self.folder = Path(self.enterContext(tempfile.TemporaryDirectory()))
        self.a = self.peer(f.OWNER)
        self.b = self.peer(f.AUDITOR)

    def peer(self, actor):
        if actor not in self.pins:
            path = f'file:m15-{id(self)}-{actor}?mode=memory&cache=shared'
            db = sqlite3.connect(path)
            self.addCleanup(db.close)
            self.assertEqual(db.execute("PRAGMA database_list").fetchone()[2], "")
            self.pins[actor] = path
        peer = Peer(self.core, actor, self.genesis, self.pins[actor])
        self.addCleanup(peer.open_audits.stop)
        return peer

    def miner(self, peer, actor):
        directory = self.folder / actor
        directory.mkdir(exist_ok=True)
        cycle = FakeCycle(peer, self.core, actor, directory)
        return worker.CompactAuditHandoff(cycle, f.run_jobs, f.verify, self.notes.append)

    def retain(self, r):
        path = worker.compact_report_path(self.folder / r.owner, r.request)
        path.parent.mkdir(parents=True, exist_ok=True)
        state = dict(genesis=r.chain, owner=r.owner, request=r.request, range=r.range_number, round=0,
                     count_root=r.count_root, scientific_root=r.scientific_root,
                     ticket=r.request, assigned_ticket=r.assigned_ticket,
                     report_root="fa"*32, staged_parent=self.core.head,
                     early_proof=dict(blind="01"*32, count_root=r.count_root))
        path.write_bytes(canonical_bytes(state)+b"\n")
        return path

    def batch(self, peer, reports, height, winner=None):
        """Create a real owned Merkle batch and send the public proof to the peer."""
        winner = winner or report(100000+height, owner=f.OUTSIDER)
        included = [winner, *reports]
        batch = ReportBatch(included, True)
        h = self.core.at(height)
        self.core.roots[h] = batch.root
        self.core.include(winner, height)
        for r in reports:
            self.core.include(r, height, gold=False)
        rows = [[r.request, r.owner, r.count_root, r.scientific_root] for r in
                sorted(included, key=lambda x: batch.positions[x.request])]
        kind = PlacedBatchKind(peer)
        piece = kind.encode(h, self.core.at(height-1), batch.root, rows)
        self.assertIs(kind.verify(piece), True)
        kind.deliver(piece)
        return piece

    def start(self, reports, head):
        self.core.move(head)
        for r in reports:
            self.retain(r)
        self.owner = self.miner(self.a, reports[0].owner)
        self.owner.open_audit_round(self.core.head)

    def transfer(self, kind, src, dst):
        sender, receiver = kind(src.open_audits), kind(dst.open_audits)
        pieces = list(sender.pieces())
        for data in pieces:
            self.assertIs(receiver.verify(data), True)
            receiver.deliver(data)
        return len(pieces)

    def respond(self, peer, actor, expected):
        miner = self.miner(peer, actor)
        found = set()
        for _ in range(len(expected)+1):
            jobs = miner.open_audit_round(self.core.head)
            if not jobs:
                break
            for job in jobs:
                self.assertNotIn(job.opening.subject, found)
                self.assertTrue(miner._compute_open(job), self.notes)
                found.add(job.opening.subject)
        self.assertEqual(found, expected)
        self.assertEqual(miner.cycle.computations, len(expected))

    def qualify(self, peer, expected):
        service = peer.open_audits
        for key in expected:
            opening = service.openings[key][0]
            self.core.preview[opening.claim] = opening
        service.step()
        self.assertEqual(set(service.receipt_pieces) - self.core.settled, expected)
        return service.collect(expected_head=self.core.head)

    def finish(self, expected, *, peer=None):
        """Require two independent answers, one witness and no replay after inclusion."""
        peer = peer or self.b
        self.assertEqual(set(peer.open_audits.openings) - self.core.settled, expected)
        self.respond(peer, f.AUDITOR, expected)
        self.assertIsNone(self.qualify(peer, set()))
        self.respond(peer, f.OTHER, expected)
        witness = self.qualify(peer, expected)
        self.assertIsNotNone(witness)
        receipts = {json.loads(data)['receipt'] for key, data in peer.open_audits.receipt_pieces.items()
                    if key in expected}
        self.assertEqual(len(receipts), len(expected))
        for receipt in receipts:
            self.assertIn(receipt, self.core.checked)
            self.assertEqual(witness.count(receipt), 1)
        self.core.settled.update(expected)
        self.core.move(self.core.height+1)
        self.assertIsNone(peer.open_audits.collect())


    def send_batch(self, piece, peer):
        kind = PlacedBatchKind(peer)
        self.assertIs(kind.verify(piece), True)
        kind.deliver(piece)
        return kind

    def archived(self, opening):
        return dict(zip(sum((tuple(p) for p in opening.partitions), ()), opening.sampled_counts(), strict=True))

    def verify_answers(self, opening, counts):
        from open_gold_audits import answer
        kind = AnswerKind(self.a.open_audits)
        for actor in (f.AUDITOR, f.OTHER):
            answers = answer(opening, actor, counts.__getitem__, f.sign)
            data = kind.encode(self.genesis, opening, actor, answers)
            if kind.verify(data) is not True:
                return False
            kind.deliver(data)
        return self.qualify(self.a, {opening.subject}) is not None
