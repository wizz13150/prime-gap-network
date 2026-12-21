"""Restore a retained work route. No external gateway, all RPC replies live in this fixture."""
import json
from pathlib import Path
from types import SimpleNamespace
import sqlite3
import tempfile
from threading import Condition, Lock
import unittest
from unittest.mock import patch

import test_gold_survives_expiry as f
import early_gold_challenges as early
from gold_ticket_plan import PLAN_HEADER
from epoch_issuance import EpochIssuance

client = f.client
ORPHAN = "78" * 32
CANON = "80" * 32
WIZZ, ALEX = ("0014" + x * 20 for x in ("11", "33"))


class ForkRoute(unittest.TestCase):
    def setUp(self):
        self.root = Path(self.enterContext(tempfile.TemporaryDirectory()))
        self.now = 100.0
        self.enterContext(patch("time.monotonic", lambda: self.now))
        self.epoch = dict(identity="ea" * 32, issuers=[WIZZ, ALEX], width=100)
        self.head = dict(ready=True, head_hash=CANON, work_epoch=self.epoch,
                         ticket_plan={"anchor": f.GENESIS}, early_gold_audits=True)
        self.calls = []
        self.pending = {}
        self.stores, self.brokers = {}, {}
        connect = sqlite3.connect
        self.enterContext(patch.object(sqlite3, "connect",
                                       lambda path, **kw: connect(path, uri=True, **kw)))
        self.authority = object.__new__(early.CoreEarlyAuditIssuer)
        self.authority.chain = f.GENESIS
        self.authority.rpc = SimpleNamespace(call=self.core)
        self.copies = {}
        for n, issuer in enumerate((WIZZ, ALEX)):
            uri = f"file:m15-ab-{n}?mode=memory&cache=shared"
            keeper = sqlite3.connect(uri)
            self.addCleanup(keeper.close)
            self.copies[issuer] = keeper
            self.assertEqual(keeper.execute("pragma database_list").fetchone()[2], "")
            EpochIssuance.initialize(keeper)
            store = self.stores[issuer] = early.ChallengeStore(uri)
            self.brokers[issuer] = early.EarlyGoldChallengeBroker(
                store, issuer, lambda actor, message: "offline-pledge", None, self.authority.authorize,
                mirror_pledge=self.mirror if issuer == WIZZ else None)
        self.reopen()

    def core(self, method, args):
        self.assertEqual(method, "getpgngoldticketplan")
        head, anchor = args
        if head == CANON and anchor == ORPHAN:
            raise early.CoreRpcError(-25, "Audit challenge is outside the accepted chain")
        actors = sorted([WIZZ, ALEX, f.OWNER])
        data = b"".join(bytes([22]) + bytes.fromhex(script) for script in actors)
        plan = PLAN_HEADER.pack(0, 100, 200) + bytes([len(actors)]) + data
        return dict(head_hash=head, challenge_anchor=anchor, plan=plan.hex())

    def mirror(self, scope, nonce, pledge, *, deadline):
        self.stores[ALEX].retain_pledge(scope, nonce, pledge,
            lambda value, message: value == "offline-pledge", deadline=deadline)

    def reopen(self):
        c = self.client = object.__new__(client.LightWorkClient)
        c.genesis = f.GENESIS
        c._owned_work = None
        c._work_route_lock = Lock()
        c._moves, c._moved = 0, Condition(Lock())
        c._gateways, c._preferred = (WIZZ, ALEX), WIZZ
        c.status = lambda gateway: dict(self.head, work_issuer_ready=True, work_issuer=gateway)
        c._status_observation = lambda **kwargs: (c.status(WIZZ), WIZZ)
        c.planned_work = self.exchange

    def exchange(self, anchor, actor, wire, head, *, gateway, **kwargs):
        self.assertEqual(head, CANON)
        self.calls.append((gateway, wire))
        if (gateway, wire) in self.pending:
            request = self.pending[gateway, wire]
            for peer, store in self.stores.items():
                row = self.copies[peer].execute(
                    "SELECT request_id FROM work_epoch_leases WHERE client_round=?", (wire,)).fetchone()
                self.assertEqual(row, (request,))
                scope = store.pending_scope(f.GENESIS, request)
                self.assertEqual(scope.head, ORPHAN)
                self.assertFalse(self.authority.authorize(scope, self.head))
            # The old peer replies HTTP 503 when it cannot honor the old pledge.
            raise client.WorkServiceUnavailable("stale issue anchor", http_status=503)
        self.assertEqual(gateway, ALEX)
        number = (wire - client.ROUTED_WORK_ROUND_START) // client.WORK_REQUEST_ROUNDS_PER_TICKET
        grant = self.brokers[ALEX].offer(dict(self.head, genesis=f.GENESIS), f"{wire:064x}", actor)
        return dict(range=str(338 + number - 201), verified_head=grant["anchor"], issued_round=wire)

    def retain(self, number):
        c = self.client
        c._gateways = (WIZZ,)
        self.head["head_hash"] = ORPHAN
        wire, issuer, _ = c._route_work_request(self.root, ORPHAN, self.epoch, f.OWNER, number,
                                                reissuing=False)
        self.assertEqual(issuer, WIZZ)
        request = self.pending[issuer, wire] = f"{wire:064x}"
        for keeper in self.copies.values():
            with keeper:
                keeper.execute("INSERT INTO work_epoch_leases VALUES (?,?,?,?,?,?,?,?,?,?,?,?)",
                               (self.epoch["identity"], f.OWNER, wire, number.to_bytes(8, "little"),
                                f.PROOF[:-16] + number.to_bytes(8, "little").hex(), f.GENESIS, f.GENESIS, WIZZ, request, f.START + f.HOUR, 0, f.START))
        old = self.brokers[issuer].offer(dict(self.head, genesis=f.GENESIS), request, f.OWNER)
        self.assertEqual(old["anchor"], ORPHAN)
        self.head["head_hash"] = CANON
        journal = self.root / self.epoch["identity"] / f"{number}.json"
        return journal, journal.read_bytes(), wire

    def resume(self, number):
        return self.client.observe_planned_work(
            f.GENESIS, f.OWNER, number, require_active_gold_plan=True,
            route_root=self.root, ticket_signer=lambda _: "test-only", include_head=True)

    def check_recovery(self, number, saved):
        path, before, wire = saved
        start = self.now
        for elapsed in (0, 90, 179):
            self.now = start + elapsed
            with self.assertRaises(client.WorkServiceUnavailable):
                self.resume(number)
            self.assertEqual(path.read_bytes(), before)
        self.now = start + 180
        head, work = self.resume(number)
        self.assertEqual((head, work["verified_head"]), (CANON, CANON))
        self.assertEqual(path.with_name(f"{number}.{wire}.retired").read_bytes(), before)
        chosen = json.loads(path.read_bytes())
        self.assertEqual(chosen["issuer"], ALEX)
        self.assertNotEqual(wire, chosen["wire_round"])
        for store in self.stores.values():
            self.assertEqual(store.pending_scope(f.GENESIS, self.pending[WIZZ, wire]).head, ORPHAN)
        return work
