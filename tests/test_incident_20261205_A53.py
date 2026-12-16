"""A53. Real signed epoch draw, HTTP errors and requester journal. Only Core, keys and transport are fixtures."""
from contextlib import closing
import json
import os
from pathlib import Path
import sqlite3
import tempfile
from types import SimpleNamespace
import unittest
from unittest.mock import patch

from incident_gold_refus import assignment, wire
import light_work_client as work
from lease_epoch import LeaseEpoch, epoch_lease_reference
from loopback_http import work_operation_result
from test_expired_self_reports import sign, verify
from test_unreported_ticket_hour import (ChallengeStore, CompactAuditRelay, GENESIS, ISSUER, OTHER,
    OWNER, OpenTicketAssignments, PlannedGoldSettlement, START, TIP)

PIN = "1" * 64
ROUND = 53


class EpochRoute(unittest.TestCase):
    def setUp(self):
        self.root = Path(self.enterContext(tempfile.TemporaryDirectory()))
        self.epoch = e = LeaseEpoch(GENESIS, GENESIS, GENESIS, 2, 100, tuple(sorted((ISSUER, OTHER))),
                                   frozenset(), 100)
        self.head = dict(ready=True, genesis=GENESIS, head_hash=TIP, head_height=90,
                         ticket_plan={"anchor": GENESIS}, early_gold_audits=True, work_issuer_ready=True,
                         work_epoch=dict(identity=e.identity, issuers=list(e.issuers), width=e.width))
        self.journal = self.root / e.identity / f"{ROUND}.json"
        self.now, self.calls, self.responses, self.signatures = 0, [], [], []
        self.enterContext(patch("time.monotonic", lambda: self.now))
        self.enterContext(patch("epoch_issuance.time", lambda: START + int(self.now)))
        self.enterContext(patch.object(work, "HTTPSConnection", self.connection))
        self.enterContext(patch.object(work, "certificate_key_pin", lambda cert: PIN))
        self.wire = work.ROUTED_WORK_ROUND_START + ROUND * work.WORK_REQUEST_ROUNDS_PER_TICKET
        self.first = e.assignment(OWNER, self.wire, TIP)[0]
        self.second, = set(e.issuers) - {self.first}
        self.tickets, self.gates, self.windows = {}, {}, {}
        self.force_unavailable = False
        for ordinal, issuer in enumerate(e.issuers):
            db = self.root / (str(ordinal) + ".sqlite")
            signer = SimpleNamespace(script=issuer, chain=GENESIS, verify=verify, sign=self.issue_signature)
            gate = self.gates[issuer] = SimpleNamespace(genesis=GENESIS, _call=self.core,
                _ready_head=lambda *args: self.head, archive_free_gold=True)
            self.windows[issuer] = {ordinal: str(ordinal)}
            tickets = self.tickets[issuer] = OpenTicketAssignments(
                db, signer, clock=lambda: START + int(self.now), epoch_issuer=signer)
            gate.gold_settlement = PlannedGoldSettlement(gate, db)
            ChallengeStore(db)
            CompactAuditRelay(gate, gate.gold_settlement, db)
            active = SimpleNamespace(epoch=e, authority=signer, scope=SimpleNamespace(head=TIP, mtp=START),
                require_head=lambda: None, window=lambda db, issuer=issuer: self.windows[issuer],
                retry_is_live=lambda db, proof, actor: actor == OWNER and
                    int.from_bytes(bytes.fromhex(proof)[:8], "little") > START + self.now,
                stamp=lambda *args: args, retain=lambda db, grant: None)
            tickets.active_epoch = lambda *args, active=active: active
        self.enterContext(patch.dict(os.environ, PGN_WORK_DRAINED_ISSUER="", PGN_WORK_DRAINED_HEAD=""))
        self.reopen()

    def reopen(self):
        c = self.client = work.LightWorkClient("https://a.invalid", GENESIS, PIN,
                                              fallbacks=(("https://b.invalid", PIN),))
        c._tls_context = object()  # No TLS session or network. Fake connection below.
        self.endpoints = dict(zip(c._gateways, (self.first, self.second)))
        c.status = lambda gateway: dict(self.head, work_issuer=self.endpoints[gateway])
        c._status_observation = lambda **kwargs: (c.status(c._preferred), c._preferred)

    def issue_signature(self, actor, challenge):
        self.signatures.append((actor, challenge))
        return sign(actor, challenge)

    def core(self, method, args):
        if method == "decodescript":
            return dict(address=OWNER)
        if method == "getpgnticketrequest":
            return dict(lease_seconds=86400)
        self.assertEqual(method, "pgnpreviewticketlane")
        self.assertEqual(args["expected_head"], TIP)
        if "assigned_ticket" in args:
            proof = args["assigned_ticket"]
            number = int.from_bytes(bytes.fromhex(proof)[-8:], "little")
            self.assertEqual(epoch_lease_reference(proof), (self.epoch.issuers[number], self.epoch.identity))
        else:
            number = args["lease_ordinal"]
        return dict(assignment(GENESIS, number), verified_head=TIP)

    def connection(self, host, port, **kwargs):
        issuer = self.endpoints[host, port, PIN]
        connection = wire.connection_answering(None)(host, port)

        def request(method, route, body, headers):
            self.assertEqual((method, route), ("POST", "/v1/planned-work"))
            payload = json.loads(body)
            number = payload["round"]
            self.calls.append((issuer, number, payload.get("assigned_ticket")))
            self.assertEqual(self.epoch.assignment(OWNER, number, TIP)[0], issuer)
            self.assertEqual(json.loads(self.journal.read_bytes())["wire_round"], number)
            if self.force_unavailable and issuer == self.first:
                code, answer = 503, {"schema": "PGN_LIGHT_ERROR_V1", "error": "core_observation_unavailable"}
            else:
                code, answer = work_operation_result(self.assign, issuer, payload)
            self.responses.append(int(code))
            connection.getresponse = lambda: wire.Reply(int(code), answer)

        connection.request = request
        return connection

    def assign(self, issuer, payload):
        _, proof = self.tickets[issuer].accept_epoch(
            self.gates[issuer], self.head, self.epoch, OWNER, payload["round"], payload["ticket_authorization"])
        ordinal = int.from_bytes(bytes.fromhex(proof)[-8:], "little")
        quote = dict(assignment(GENESIS, ordinal), assigned_ticket=proof, issued_round=payload["round"])
        if "assigned_ticket" in payload:
            self.assertEqual(proof, payload["assigned_ticket"])
        return dict(self.head, work=quote, schema="PGN_LIGHT_PLANNED_WORK_V1")

    def get_ticket(self, **fields):
        return self.client.observe_planned_work(
            GENESIS, OWNER, ROUND, require_active_gold_plan=True, engine_contract=True,
            route_root=self.root, routed_epoch_scope=(GENESIS, GENESIS, self.epoch.identity),
            ticket_signer=lambda msg: sign(OWNER, msg), **fields)

    def rows(self, issuer):
        with closing(sqlite3.connect(self.tickets[issuer].database)) as db:
            return (db.execute("SELECT client_round,proof FROM work_epoch_leases").fetchall(),
                    db.execute("SELECT client_round FROM work_retired_client_rounds").fetchall())

    def drain(self):
        self.windows[self.first].clear()
        # Existing Beta 53 retirement mode on the exact tip, scoped to this test process.
        os.environ.update(PGN_WORK_DRAINED_ISSUER=self.first, PGN_WORK_DRAINED_HEAD=TIP)

    def test_explicit_retirement_only_for_a_route_that_never_issued(self):
        self.drain()
        quote = self.get_ticket()
        proof, number = quote["assigned_ticket"], quote["issued_round"]
        self.assertEqual(self.responses, [410, 200])
        self.assertEqual(self.calls, [(self.first, self.wire, None), (self.second, number, None)])
        self.assertNotEqual(number, self.wire)
        self.assertEqual(self.rows(self.first), ([], [(self.wire,)]))
        self.assertEqual(self.rows(self.second), ([(number, proof)], []))
        retired = self.journal.with_name(f"{ROUND}.{self.wire}.retired")
        self.assertEqual(json.loads(retired.read_bytes())["issuer"], self.first)
        self.assertEqual(epoch_lease_reference(proof), (self.second, self.epoch.identity))
        self.reopen()
        self.assertEqual(self.get_ticket(), quote)
        self.assertEqual(len(self.signatures), 1)

    def test_signed_lease_survives_exhaustion_and_sustained_unavailability(self):
        quote = self.get_ticket()
        proof = quote["assigned_ticket"]
        self.assertEqual(epoch_lease_reference(proof), (self.first, self.epoch.identity))
        before = self.journal.read_bytes()
        self.drain()
        self.reopen()
        self.assertEqual(self.get_ticket(), quote)
        route = self.client._assigned_work_gateway(TIP, SimpleNamespace(assigned_ticket=proof, owner=OWNER))
        self.assertEqual(self.endpoints[route], self.first)
        self.force_unavailable = True
        for self.now in (0, 90, 180, 270):
            with self.assertRaises(work.WorkServiceUnavailable):
                self.get_ticket(assigned_ticket=proof)
            self.assertEqual(self.journal.read_bytes(), before)
        self.force_unavailable = False
        self.assertEqual(self.get_ticket(assigned_ticket=proof), quote)
        self.assertEqual(self.rows(self.first), ([(self.wire, proof)], []))
        self.assertEqual(self.rows(self.second), ([], []))
        self.assertEqual({(who, number) for who, number, _ in self.calls}, {(self.first, self.wire)})
        self.assertEqual(len(self.signatures), 1)
        self.assertFalse(list(self.journal.parent.glob("*.retired")))

    def test_temporary_capacity_returns_on_same_route(self):
        original = self.windows[self.first]
        self.windows[self.first] = {}
        with self.assertRaises(work.WorkServiceUnavailable):
            self.get_ticket()
        self.assertEqual(self.responses, [503, 503])
        self.assertEqual(self.rows(self.first), ([], []))
        self.windows[self.first] = original
        quote = self.get_ticket()
        self.assertEqual(quote["issued_round"], self.wire)
        self.assertEqual(self.rows(self.second), ([], []))
        self.assertEqual(len(self.signatures), 1)

    def test_sustained_unavailability_without_a_lease_reaches_the_other_issuer(self):
        self.windows[self.first].clear()  # No explicit retirement signal.
        for self.now in (0, 90, 179):
            with self.assertRaises(work.WorkServiceUnavailable):
                self.get_ticket()
        self.assertEqual(self.responses, [503] * 6)
        before = self.journal.read_bytes()
        self.now = 180
        quote = self.get_ticket()
        self.assertEqual(self.responses, [503] * 8 + [200])
        self.assertEqual(self.rows(self.first), ([], []))
        proof = quote["assigned_ticket"]
        self.assertEqual(epoch_lease_reference(proof), (self.second, self.epoch.identity))
        self.assertEqual(self.rows(self.second), ([(quote["issued_round"], proof)], []))
        self.assertEqual(self.journal.with_name(f"{ROUND}.{self.wire}.retired").read_bytes(), before)
        self.assertEqual(len(self.signatures), 1)
