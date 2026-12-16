"""Retained legacy audit dialogue. Fake key material, native results, Core view and transport."""
from contextlib import contextmanager
from pathlib import Path
from types import SimpleNamespace
from unittest.mock import patch

import test_compact_audit_take as fx
from test_light_audit_handoff import report_for
from test_light_miner_door_client import sign
import compact_audit_worker as worker
import early_gold_challenges as early
from compact_audit_dialogue import AUDIT_SLOTS_PER_TICKET, dialogue_challenge
from gold_audit_proof import EarlyAuditScope, GoldReport
from light_ticket_cycle import LightTicketCycle
from self_reservations import lane_request
from ticket_intent import _id, _tagged_hash


class LegacyRelay(fx.RelayTest):
    endpoint = ("offline.invalid", 443, "a" * 64)

    def setUp(self):
        super().setUp()
        self.enterContext(patch.object(worker, "time", lambda: self.now))
        self.enterContext(patch.object(early, "time", lambda: self.now))
        self.store = early.ChallengeStore(self.database)
        self.calculated, self.replies, self.messages = [], [], []
        self.rows = {}
        self.native_actors.append(fx.AUDITOR)

    def core(self, method, arguments=None):
        if method == "verifymessage":
            address, signature, message = arguments
            return signature == sign(address.removeprefix("address-"), message)
        return super().core(method, arguments)

    def issue(self, number):
        request = lane_request(fx.GENESIS, fx.ANCHOR, number)
        ticket = _id(_tagged_hash("PGN/TICKET-LANE-TICKET/1", _id(request))).hex()
        report = GoldReport(fx.GENESIS, request, number, number, fx.OWNER, "11"*32, "22"*32, "01")
        rid = report.identity[::-1].hex()
        scope = EarlyAuditScope(report.chain, fx.SEED, request, report.owner, fx.OTHER)
        nonce = f"{number+1:064x}"
        seal = scope.digest("SEAL", nonce)
        pledge = sign(fx.OTHER, scope.pledge(seal))
        self.store.retain_pledge(scope, nonce, pledge, lambda s, m: s == sign(fx.OTHER, m),
                                 deadline=self.now + early.TICKET_HOUR_SECONDS)
        ack = sign(report.owner, scope.acknowledgement(seal, rid))
        self.assertEqual(self.store.reveal(scope, rid, ack, lambda s, m: s == sign(report.owner, m)), nonce)
        width = 250_000_000_000_000
        start = 150_000_000_000_000_000_000 + number*width
        work = dict(anchor=fx.ANCHOR, request_id=request, start=str(start), end=str(start + width),
                    assigned_ticket=report.assigned_ticket, range=str(number), genesis=report.chain,
                    ticket=ticket, target_numerator="55", target_denominator="2")
        self.rows[request] = dict(owner=report.owner, height=fx.HEIGHT, round=number, range=str(number),
                                  count_root=report.count_root, scientific_root=report.scientific_root, work=work,
                                  pledge=dict(anchor=scope.head, challenger=scope.challenger, seal=seal, pledge=pledge),
                                  opening=dict(anchor=scope.head, challenger=scope.challenger, nonce=nonce, report=rid))
        return report

    def early_inclusion(self, head, job):
        return self.rows[job["request_id"]]

    def offer_slot(self, report, slot):
        work = self.rows[report.request]["work"]
        job = dict(self.job(slot, early=True, open_slot=True), request_id=report.request,
                   report_block=report.identity[::-1].hex(), start=work["start"], end=work["end"])
        signature = sign(report.owner, dialogue_challenge(report.chain, fx.SEED, report.owner, "offer", job))
        return self.relay.offer(dict(head_hash=fx.TIP, job=job, signature=signature))

    def restart(self):
        self.store = early.ChallengeStore(self.database)
        self.relay = fx.CompactAuditRelay(self.gateway, self.relay.settlement, self.database)

    def miner(self, actor=fx.OWNER, device="gpu"):
        def exchange(head, action, payload, *, gateway, include_gateway=False):
            self.assertEqual((head, gateway), (fx.TIP, self.endpoint))
            if action == "take":
                self.assertTrue(include_gateway)
                return self.relay.take(dict(head_hash=head, **payload)), gateway
            self.assertEqual(action, "reply")
            reply = self.relay.reply(dict(head_hash=head, **payload))
            self.replies.append(dict(payload))
            return reply

        @contextmanager
        def observe(assignment, jobs):
            self.calculated.append((assignment["request_id"], assignment["slot"]))
            yield

        client = SimpleNamespace(genesis=fx.GENESIS, status=lambda **kw: self.head,
                                 preferred_gateway=self.endpoint, _gateways=(self.endpoint,),
                                 compact_audit_take_target=lambda gateway: (gateway, True),
                                 compact_audit_retry_head=lambda h, gateway: h, exchange_compact_audit=exchange)
        path = Path(self.database).parent / actor
        path.mkdir(exist_ok=True)
        cycle = LightTicketCycle(client, actor="offline", actor_script=actor, state=path,
                                 sign=lambda msg: sign(actor, msg))
        return worker.CompactAuditHandoff(cycle, lambda jobs: [report_for(job) for job in jobs],
                                          lambda who, msg, sig: sig == sign(who, msg), self.messages.append,
                                          observe=observe, worker_device=device)

    def batch(self, audit):
        before = len(self.messages)
        result = audit.take_gold_batch(lambda: False, AUDIT_SLOTS_PER_TICKET, None, expected_head=fx.TIP)
        self.assertEqual(self.messages[before:], [])
        return result

    @staticmethod
    def key(grant):
        return grant.audit.report.request, grant.slot

    @staticmethod
    def lease(grant):
        return grant.identity, grant.lease, grant.expires_at
