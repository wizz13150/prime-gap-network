"""A signed ordinary member stays openable across loss of its stage reply and a restart."""
from contextlib import closing
from pathlib import Path
import json
import sqlite3
import unittest
from unittest.mock import patch

import incident_audits_dialogue as d
import test_expired_self_reports as exp
import light_ticket_cycle as cycle
from light_work_client import WorkServiceUnavailable
from report_commitment import seal_report, canonical_bytes

f = d.f


class Ordinary(d.Dialogue):
    def exercise(self, after):
        self.enterContext(patch.object(exp, "sign", f.sign))
        self.enterContext(patch.object(exp, "ALICE", f.OWNER))
        now = [exp.ISSUE]
        self.enterContext(patch.object(d.worker, "time", lambda: now[0]))
        self.core.chain.update({21: exp.PARENT, 22: exp.BLOCK})
        self.core.move(21)
        gateway = exp.Gateway(self.pins[f.OWNER], lambda: now[0])
        gateway.gold_settlement.recent_reports.clock = lambda: now[0]
        piece = exp.reservation(26, f.OWNER, issued=now[0])
        self.assertIs(gateway.service.store.receive(piece), True)
        now[0] += 10
        files = Path(exp.__file__).parent / "fixtures/network"
        work = json.loads((files / "issued-work.json").read_bytes())
        work.update(genesis=exp.CHAIN, request_id=piece.request, work_id=piece.request,
                    range="26", assigned_ticket=piece.lease_wire(),
                    target_numerator="99999", target_denominator="1")
        computed = json.loads((files / "computed-report.json").read_bytes())
        sealed = seal_report(computed, work, nonce="11"*32)
        self.enterContext(patch.object(f, "COUNTS", tuple(map(int, sealed["body"]["computed"]["counts"]))))
        root = self.folder / f.OWNER

        def miner(peer):
            peer.status = peer._head
            c = cycle.LightTicketCycle(peer, actor="miner", actor_script=f.OWNER,
                                      sign=lambda msg: f.sign(f.OWNER, msg), state=root,
                                      count_proof_helper=object(), verify=f.verify)
            return c, d.worker.CompactAuditHandoff(c, f.run_jobs, f.verify, self.notes.append)

        c, handoff = miner(self.a)
        source = c._planned_report_path(work["ticket"])
        source.parent.mkdir(parents=True, exist_ok=True)
        sealed_bytes = canonical_bytes(sealed) + b"\n"
        source.write_bytes(sealed_bytes)
        proof = f.FakeCountProof()
        proof.pending_state = lambda: dict(blind="01"*32, count_root=proof.count_root)
        path = d.worker.compact_report_path(root, piece.request)
        saved = source.with_name("network-report-" + sealed["report_root"] + ".json")
        staged = []

        def stage(anchor, parent, report, signature):
            result = gateway.gold_settlement.stage_report(dict(
                anchor=anchor, actor_script=report.owner, round=report.round_index, head_hash=parent,
                count_root=report.count_root, scientific_root=report.scientific_root,
                assigned_ticket=report.assigned_ticket, signature=signature))
            self.assertTrue(result["report_staged"])
            with closing(sqlite3.connect(self.pins[f.OWNER])) as db:
                row = db.execute("SELECT actor_script,count_root,scientific_root "
                                 "FROM compact_gold_reports WHERE request_id=?", (piece.request,)).fetchone()
                self.assertEqual(row, (report.owner, report.count_root, report.scientific_root))
            self.assertEqual(saved.read_bytes(), sealed_bytes)
            staged.append((report, path.read_bytes()))
            raise WorkServiceUnavailable("reply lost after commit")

        self.a.stage_compact_report = stage
        with patch.object(d.worker.EarlyGoldCountProof, "create", return_value=proof), \
                patch.object(cycle, "scientific_commitment", return_value="5c"*32), \
                self.assertRaisesRegex(WorkServiceUnavailable, "reply lost after commit"):
            c.publish_compact(exp.ANCHOR, 0, work, sealed["report_root"], builder=None, audit_handoff=handoff)
        (r, before), = staged
        self.assertNotIn("staged_parent", json.loads(path.read_bytes()))
        self.assertEqual(path.read_bytes(), before)
        self.core.move(22)
        self.batch(self.a, [r], 22)
        gateway.tip = exp.BLOCK
        gateway.roots[exp.BLOCK] = self.core.roots[exp.BLOCK]
        self.a.open_audits.stop()
        source.write_bytes(canonical_bytes(seal_report(computed, work, nonce="22"*32)) + b"\n")
        now[0] = piece.deadline + (1 if after else -1)
        self.assertEqual(bool(gateway.service.store.live()), not after)
        gateway.service.window()
        peer = self.peer(f.OWNER)
        self.core.move(23)
        again, handoff = miner(peer)
        handoff.open_audit_round(self.core.head)
        self.assertEqual(peer.pages, [[r.request]], self.notes)
        self.assertIn("open", peer.actions, self.notes)
        self.assertIn(d.subject(r, False), peer.open_audits.openings)
        self.assertEqual((path.read_bytes(), saved.read_bytes()), (before, sealed_bytes))
        self.assertEqual(self.transfer(d.OpeningKind, peer, self.b), 1)
        self.assertIn(d.subject(r, False), self.b.open_audits.openings)

    def test_before_E(self):
        self.exercise(False)

    def test_after_E(self):
        self.exercise(True)


if __name__ == "__main__":
    unittest.main()
