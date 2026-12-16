"""F20. A fresh dispatch decision must not displace a sealed result awaiting publication.

Use actual reservation SQLite stores, route selection, assignment checks, ticket
sealing and restart. Only Core replies, the engine and publication transport are
fixtures. No client opens a connection. No publication is sent.
"""
import json
import sqlite3
import unittest
from unittest.mock import patch

import test_reservation_dispatch as probe
from test_reservation_dispatch import CHAIN, NOW, RANGE, door, exp, gw
import light_ticket_cycle as cycle
import light_work_client as client
from report_commitment import digest
from light_gateway import RoundAlreadyAudited


class Interrupted(Exception):
    """Stop after sealing, before the first publication acknowledgement."""


class DispatchRecovery(unittest.TestCase):
    def setUp(self):
        self.home = probe.Dispatch()
        self.addCleanup(self.home.doCleanups)
        self.home.setUp()
        self.other = probe.Dispatch()
        self.addCleanup(self.other.doCleanups)

        # The first fixture already opens SQLite URIs in memory. Give the
        # second node its own database instead of reopening the first one.
        def second_node(node):
            node.now = NOW
            node.path = f"file:f20-second-{id(node)}?mode=memory&cache=shared"
            node.db = sqlite3.connect(node.path)
            node.addCleanup(node.db.close)
            self.assertEqual(node.db.execute("PRAGMA database_list").fetchone()[2], "")
            node.restart()

        with patch.object(exp.Expiry, "setUp", second_node):
            self.other.setUp()
        for node in (self.home, self.other):
            self.install_contract(node)
        self.node = self.home
        self.now = NOW
        self.folder = self.home.temp
        self.enterContext(patch.object(client, "HTTPSConnection", side_effect=AssertionError("offline only")))
        self.enterContext(patch.object(cycle, "time", lambda: self.now))
        self.enterContext(patch.object(cycle, "monotonic", lambda: float(self.now - NOW)))
        self.enterContext(patch.object(cycle, "uniform", lambda *_: 0.001))

    @staticmethod
    def install_contract(node):
        # The dispatch fixture only needs range identity. For compute_planned
        # also supply a valid native threshold and the five-centile profile.
        node.g.gold_audit_centiles_at = lambda head: 5
        rpc = node.g._call

        def call(method, args):
            reply = rpc(method, args)
            if method == "pgnpreviewticketlane":
                reply.update(target_numerator="55", target_denominator="2")
            return reply
        node.g._call = call

    def miner(self, full):
        owner = exp.ALICE if full else door.MINER
        # The owned mode validates a loopback label at construction. All IO is replaced.
        label = "https://127.0.0.1:1" if full else "https://offline.invalid"
        worker = client.LightWorkClient(label, CHAIN, door.PIN, owned_work=full)
        self.assertEqual(worker.door_dialogue, not full)
        worker._status_observation = lambda **kw: (
            dict(self.node.g._head(), ready=True, light_door=True, early_gold_audits=True,
                 ticket_plan=dict(anchor=CHAIN)), None)

        def exchange(gateway, route, payload, head, key):
            self.assertFalse(full)
            action = self.node.service.deposit if key == "reservation" else self.node.service.offer
            return action(payload), gateway

        def post(method, route, schema, payload):
            self.assertEqual((method, route, schema), ("POST", "/v1/planned-work", "PGN_LIGHT_PLANNED_WORK_V1"))
            try:
                return gw.PlannedWorkGateway.planned_work(self.node.g, payload), None
            except RoundAlreadyAudited as error:
                self.assertIn('ticket_authorization', payload)
                raise cycle.WorkRoundAlreadyAudited() from error

        worker._door_exchange = exchange
        worker._exchange_with_gateway = post
        return cycle.LightTicketCycle(worker, actor="miner", actor_script=owner,
                                      sign=lambda challenge: door.sign(owner, challenge),
                                      state=self.folder)

    def exercise(self, *, age, issued, full=False, crash=False, gold_wait=False,
                 settled=False, crosses_e=False):
        first = self.miner(full)
        if not full:
            piece = self.home.piece(door.MINER, NOW)
            first.client._door_state(self.folder, door.MINER).keep(piece, CHAIN)
        attempts, runs, faults = [], [], []

        def engine(job):
            runs.append(job["ticket_id"])
            body = dict(schema="PGN_HORIZON_COMPUTED_REPORT_V1", start=job["start"], end=job["end"],
                        positions=str(int(job["end"]) - int(job["start"])), ticket_id=job["ticket_id"],
                        policy_sha256=job["threshold_policy"]["sha256"], counts=["1"] + ["0"]*99, best=[])
            return dict(body=body, sha256=digest(body), network_accepted=False)

        def publish(anchor, number, work, root, **kwargs):
            path = first._planned_report_path(work["ticket"])
            sealed = path.read_bytes()
            self.assertEqual(json.loads(sealed)["report_root"], root)
            attempts.append((work["range"], root, work["assigned_ticket"], work["ticket"], sealed))
            if len(attempts) != 1:
                return
            self.assertEqual(work["range"], str(RANGE))
            original = self.home.store.held(first.script, NOW)
            self.assertIsNotNone(original)
            self.assertEqual(original.lease_wire(), work["assigned_ticket"])
            self.node = self.home if full else self.other
            self.node.now = max(NOW, issued)
            self.node.arrive(issued)
            self.now = self.other.now = self.home.now = NOW + age
            self.assertLess(self.now, original.deadline)
            if not full:
                self.assertEqual(self.home.store.held(first.script, self.now), original)
                self.assertEqual(self.other.store.held(exp.BOB, self.now).range, RANGE)
            elif issued < NOW:
                self.assertEqual(self.home.store.held(exp.BOB, self.now).range, RANGE)
            else:
                self.assertEqual(self.home.store.held(first.script, self.now), original)
            if crash:
                if settled:
                    self.node.g.tip = exp.BLOCK
                    self.node.settled = [RANGE]
                if crosses_e:
                    def delayed():
                        self.now = self.node.now = original.deadline + 1
                    self.node.arrival = delayed
                raise Interrupted()
            if gold_wait:
                raise cycle.GoldProofPending("proof temporarily unavailable")
            raise cycle.WorkConnectionError("publication temporarily unavailable")

        def stream(miner):
            miner.stream_planned(CHAIN, 0, engine, lambda: False, follow_gold_plan=True,
                                 round_limit=1, publish_report=publish)

        cursor = self.folder/"planned-work-cursor.json"
        try:
            stream(first)
        except (Interrupted, cycle.WorkPlanChanged) as exc:
            faults.append(type(exc).__name__)
            self.assertFalse(cursor.exists())
            stream(self.miner(full))

        if settled or crosses_e:
            self.assertEqual((len(runs), len(attempts)), (1, 1))
            self.assertEqual(first._planned_report_path(attempts[0][3]).read_bytes(), attempts[0][4])
            self.assertEqual(json.loads(cursor.read_bytes())["round"], 1)
            return
        self.assertEqual(len(attempts), 2)
        old, retried = attempts
        self.assertEqual(first._planned_report_path(old[3]).read_bytes(), old[4])
        self.assertEqual((old[0], retried[0], old[1] == retried[1], len(runs), faults),
                         (str(RANGE), str(RANGE), True, 1, ["Interrupted"] if crash else []))
        self.assertEqual(retried, old, "The same ticket, signed lease, commitment and bytes must be retried")
        self.assertEqual(json.loads(cursor.read_bytes())["round"], 1)

    def test_change_door_after_sealing_retries_the_original_root(self):
        self.exercise(age=90, issued=NOW-1)

    def test_restart_after_sealing_with_an_old_lease_keeps_the_result(self):
        self.exercise(age=900, issued=NOW-1, crash=True)

    def test_pending_gold_proof_does_not_send_the_miner_to_a_new_ticket(self):
        self.exercise(age=900, issued=NOW-1, gold_wait=True)

    def test_later_competitor_at_another_door_does_not_cancel_sealed_work(self):
        self.exercise(age=90, issued=NOW+1)

    def test_full_node_later_competitor_keeps_the_same_lease(self):
        self.exercise(age=90, issued=NOW+1, full=True)

    def test_full_node_earlier_competitor_must_not_displace_sealed_work(self):
        self.exercise(age=90, issued=NOW-1, full=True)

    def test_full_node_restart_with_earlier_competitor_must_preserve_sealed_work(self):
        self.exercise(age=900, issued=NOW-1, full=True, crash=True)

    def test_tolerated_clock_step_does_not_forget_a_completed_ticket(self):
        self.exercise(age=-3, issued=NOW-10, full=True, crash=True)

    def test_old_proof_is_not_submitted_after_preview_crosses_e(self):
        self.exercise(age=3599, issued=NOW+1, full=True, crash=True, crosses_e=True)

    def test_light_replay_cannot_submit_after_its_signed_hour(self):
        self.exercise(age=3599, issued=NOW+1, full=False, crash=True, crosses_e=True)

    def test_no_second_settlement_on_restart_after_confirmation(self):
        self.exercise(age=180, issued=NOW-10, full=True, crash=True, settled=True)
