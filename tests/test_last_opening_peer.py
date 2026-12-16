"""F11. The last receiving peer exits after relay delivery, before the next worker turn."""
from contextlib import closing
import sqlite3

from incident_audits_dialogue import Dialogue, OpeningKind, f, report
from neighbour_relay import NeighbourRelay
from light_gateway import CoreObservationError
from open_gold_audits import open_audit
from relay_open_audits import _digest, report_wire
from test_work_relay import Sim


class LastOpeningPeer(Dialogue):
    def receive(self, lock, *, conflict=False, check_ack=False):
        self.core.move(362)
        r = report(1209, request="7d11a979".ljust(64, "0"))
        self.core.include(r, 361)
        self.retain(r)
        if not conflict:
            self.miner(self.a, f.OWNER).open_audit_round(self.core.head)
            opening, data = self.a.open_audits.openings[r.request]
        before = self.core.head
        path = self.folder/"receiver.sqlite"
        self.pins[f.AUDITOR] = path
        peer = self.peer(f.AUDITOR)
        service = peer.open_audits
        # The relay performs its usual inventory, request, validation and
        # delivery. Only the transport and the Core use in-process doubles.
        sim = Sim([1, 2], [(1, 2)])
        for n, node in ((1,self.a), (2,peer)):
            relay = NeighbourRelay(None,None,lambda: None)
            relay.add_kind(OpeningKind(node.open_audits))
            sim.relays[n].verify = relay.verify
            sim.relays[n].on_piece = relay.on_piece
        kind = OpeningKind(service).name
        if not conflict:
            expected = opening, data
        else:
            # The receiver has not yet reloaded an earlier valid opening.
            # Force an even smaller digest on disk, never lose that tie-break.
            signed = [open_audit(r,self.core.at(362),f.CHALLENGER,f.sign,f.FakeCountProof(),
                                 nonce=f"{n:064x}") for n in (1,2)]
            options = sorted([(o,OpeningKind.encode(self.genesis,o)) for o in signed],
                             key=lambda pair:_digest(pair[1]))
            expected, (opening,data) = options
            sender = OpeningKind(self.a.open_audits)
            self.assertIs(sender.verify(data),True)
            sender.deliver(data)
            prior = self.peer(f.AUDITOR).open_audits
            self.assertIs(OpeningKind(prior).verify(expected[1]),True)
            OpeningKind(prior).deliver(expected[1])
            prior.stop()
        with closing(sqlite3.connect(path)) as db:
            if lock:
                db.execute(lock)
            sim.relays[1].publish(kind, data)
            sim.run_until(lambda: sim.relays[2].stats["received"]==1, limit=80)
            self.assertEqual(relay.stats[kind+"_in"], 1)
            self.assertEqual(service.openings[r.request], (opening, data))
            self.assertFalse(service.answers)
            if check_ack:
                request = dict(report=report_wire(r),opening=opening.opening,beacon=opening.beacon,
                               nonce=opening.nonce,acknowledgement=opening.acknowledgement)
                with self.assertRaises(CoreObservationError):
                    service.miner_open(f.OWNER,request)
            self.a.open_audits.stop()
            service.stop()
            db.rollback()
        # No retry tick, no further invitation or call to the owner.
        fresh = self.peer(f.AUDITOR)
        fresh.open_audits.step()
        self.assertEqual(before, self.core.head)
        self.assertIn(r.request, fresh.open_audits.openings)
        self.assertEqual(fresh.open_audits.openings[r.request], expected)
        self.assertEqual(OpeningKind(fresh.open_audits).pieces(),[expected[1]])
        self.assertFalse(fresh.open_audits.receipt_pieces)
        self.assertEqual([j.opening.subject for j in self.miner(fresh,f.AUDITOR).open_audit_round(before)],
                         [r.request])

    def test_idle_writer(self):
        self.receive(None)

    def test_writer_holding_reserved_lock(self):
        self.receive("BEGIN IMMEDIATE")

    def test_writer_holding_exclusive_lock(self):
        self.receive("BEGIN EXCLUSIVE")

    def test_locked_receiver_does_not_ack_local_owner_before_rechecking(self):
        self.receive("BEGIN EXCLUSIVE",check_ack=True)

    def test_locked_receiver_keeps_preferred_prior_opening(self):
        self.receive("BEGIN EXCLUSIVE",conflict=True)
