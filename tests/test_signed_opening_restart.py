"""C02 boundary. A valid signed opening must outlive a restart before the first answer."""
from contextlib import closing
import json
import sqlite3
import unittest
from unittest.mock import patch

from incident_audits_dialogue import OpeningKind, f
from light_gateway import CoreObservationError
from relay_open_audits import SETTLE_DEPTH
from report_commitment import canonical_bytes
import test_incident_20261210_C02 as incident


class SignedOpeningRestart(unittest.TestCase):
    def setUp(self):
        self.case = t = incident.InstallerExit()
        self.addCleanup(t.doCleanups)
        t.setUp()
        self.a, self.b = t.a.open_audits, t.b.open_audits

    def sign(self):
        t = self.case
        t.miner(t.a, f.OWNER).open_audit_round(t.core.head)
        self.assertEqual(self.a.own_openings_pending(), 0)
        self.signed = {k: v[1] for k, v in self.a.openings.items()}
        self.assertEqual(set(self.signed), t.expected)
        self.assertFalse(self.a.answers)

    def send(self):
        t = self.case
        self.sign()
        for _ in range(2):
            self.assertEqual(t.transfer(OpeningKind, t.a, t.b), 2)
        self.assertFalse(self.b.answers)
        self.a.stop()
        self.b.stop()

    def reopen(self, actor=f.AUDITOR):
        peer = self.case.peer(actor)
        self.assertFalse(peer.open_audits.openings)
        peer.open_audits.step()
        self.assertFalse(peer.open_audits.answers)
        self.assertFalse(peer.open_audits.receipt_pieces)
        return peer

    def assert_recovered(self, service):
        self.assertEqual(set(service.openings), set(self.signed))
        self.assertEqual({k:v[1] for k,v in service.openings.items()}, self.signed)
        self.assertCountEqual(OpeningKind(service).pieces(), self.signed.values())

    def test_owner_service_crash_before_any_relay_does_not_require_miner_resigning(self):
        self.sign()
        self.a.stop()
        t = self.case
        owner = self.reopen(f.OWNER)
        self.assert_recovered(owner.open_audits)
        self.assertEqual(t.transfer(OpeningKind, owner, t.b), 2)
        t.finish(t.expected)

    def test_last_peer_restarts_after_duplicate_delivery_then_qualifies_and_retires_once(self):
        self.send()
        t = self.case
        peer = self.reopen()
        service = peer.open_audits
        self.assert_recovered(service)
        t.finish(t.expected, peer=peer)
        start = t.core.height
        with closing(sqlite3.connect(t.pins[f.AUDITOR])) as db:
            for depth in (0, SETTLE_DEPTH - 1, SETTLE_DEPTH):
                t.core.move(start + depth)
                service.step()
                self.assertIsNone(service.collect())
                rows = db.execute("SELECT COUNT(*) FROM open_audit_openings WHERE genesis=?",
                                  (t.genesis,)).fetchone()[0]
                self.assertEqual(rows, 2 if depth < SETTLE_DEPTH else 0)
            # A relay delivery originally verified before retirement cannot resurrect it.
            for data in self.signed.values():
                OpeningKind(service).deliver(data)
            self.assertFalse(OpeningKind(service).pieces())
            self.assertEqual(db.execute("SELECT COUNT(*) FROM open_audit_openings").fetchone()[0], 0)

    def test_only_the_matching_beacon_can_replay_and_a_returning_branch_resumes(self):
        self.send()
        t = self.case
        t.core.chain[4] = "91"*32
        t.core.move(5)
        peer = self.reopen()
        self.assertEqual(set(peer.open_audits.openings), {t.rows[0].request})
        jobs = t.miner(peer, f.AUDITOR).open_audit_round(t.core.head)
        self.assertEqual({job.opening.subject for job in jobs}, {t.rows[0].request})
        del t.core.chain[4]
        t.core.move(6)
        peer.open_audits.step()
        self.assert_recovered(peer.open_audits)
        t.finish(t.expected, peer=peer)

    def test_a_temporary_settlement_during_restart_does_not_lose_the_openings(self):
        self.send()
        t = self.case
        t.core.settled.update(t.expected)
        t.core.move(5)
        peer = self.reopen()
        self.assertFalse(OpeningKind(peer.open_audits).pieces())
        t.core.settled.clear()
        t.core.move(6)
        peer.open_audits.step()
        self.assert_recovered(peer.open_audits)

    def test_an_invalid_signature_in_storage_cannot_be_announced(self):
        self.send()
        t = self.case
        first, second = [r.request for r in t.rows]
        item, other = (json.loads(self.signed[k]) for k in (first, second))
        item['opening']['acknowledgement'] = other['opening']['acknowledgement']
        with closing(sqlite3.connect(t.pins[f.AUDITOR])) as db, db:
            self.assertTrue(db.execute("SELECT 1 FROM sqlite_master WHERE name='open_audit_openings'").fetchone())
            db.execute("UPDATE open_audit_openings SET opening=? WHERE subject=?",
                       (canonical_bytes(item), first))
        peer = self.reopen()
        self.assertEqual(OpeningKind(peer.open_audits).pieces(), [self.signed[second]])

    def test_full_node_opens_before_its_first_answer_then_restarts(self):
        t = self.case
        for row in t.rows:
            self.a.own_gold(row, f.FakeCountProof())
        self.a.step()
        self.signed = {k:v[1] for k,v in self.a.openings.items()}
        self.assertEqual(set(self.signed), t.expected)
        self.a.stop()
        self.assert_recovered(self.reopen(f.OWNER).open_audits)

    def test_same_subject_can_keep_two_verified_beacons_across_restart_and_fork_return(self):
        t = self.case
        self.sign()
        t.transfer(OpeningKind, t.a, t.b)
        t.core.chain[4] = "91"*32
        t.core.move(5)
        self.a.step()
        t.miner(t.a, f.OWNER).open_audit_round(t.core.head)
        replacement = {k:v[1] for k,v in self.a.openings.items()}
        changed = t.rows[1].request
        self.assertNotEqual(self.signed[changed], replacement[changed])
        self.assertEqual(t.transfer(OpeningKind, t.a, t.b), 2)
        self.a.stop()
        self.b.stop()
        peer = self.reopen()
        self.assertCountEqual(OpeningKind(peer.open_audits).pieces(), replacement.values())
        with patch.object(peer.open_audits, "_recover_answers", wraps=peer.open_audits._recover_answers) as replay:
            peer.open_audits.step()
            replay.assert_not_called()
        del t.core.chain[4]
        t.core.move(6)
        peer.open_audits.step()
        self.assert_recovered(peer.open_audits)
        peer.open_audits.stop()
        again = self.reopen()
        self.assert_recovered(again.open_audits)
        t.finish(t.expected, peer=again)

    def test_busy_relay_retries_while_an_owner_ack_waits_for_durable_storage(self):
        t = self.case
        with patch.object(self.a, 'miner_open', wraps=self.a.miner_open) as calls:
            self.sign()
        actor, wire = calls.call_args_list[0].args
        other = t.peer(f.OTHER)
        with patch.object(sqlite3, 'connect', side_effect=sqlite3.OperationalError("busy")):
            with self.assertRaises(CoreObservationError):
                other.open_audits.miner_open(actor, wire)
            self.assertFalse(other.open_audits.openings)
            self.assertEqual(t.transfer(OpeningKind, t.a, t.b), 2)
            with self.assertRaises(CoreObservationError):
                self.b.miner_open(actor, wire)
        self.assertTrue(other.open_audits.miner_open(actor, wire)['opened'])
        self.b.step()
        self.a.stop()
        self.b.stop()
        self.assert_recovered(self.reopen().open_audits)

    def test_journal_pressure_never_replaces_an_unsettled_opening_with_another_subject(self):
        t = self.case
        with patch.object(self.a, 'miner_open', wraps=self.a.miner_open) as calls:
            self.sign()
        actor, one = calls.call_args_list[0].args
        _, two = calls.call_args_list[1].args
        with patch("relay_open_audits.MAX_OPEN_AUDITS", 1), patch("relay_open_audits.MAX_ASIDE_BEACONS", 0):
            self.assertTrue(self.b.miner_open(actor, one)['opened'])
            self.assertFalse(self.b.miner_open(actor, one)['opened'])
            with self.assertRaises(CoreObservationError):
                self.b.miner_open(actor, two)
        kept = OpeningKind(self.b).pieces()
        self.assertEqual(len(kept), 1)
        self.b.stop()
        peer = self.reopen()
        self.assertEqual(OpeningKind(peer.open_audits).pieces(), kept)
        self.assertTrue(peer.open_audits.miner_open(actor, two)['opened'])
        self.assert_recovered(peer.open_audits)
