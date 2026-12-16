"""A10 — Le même ticket réattribué après son échéance réutilise le résultat déjà fini."""
from threading import Event
from time import perf_counter
from types import SimpleNamespace
import json

from incident_reprise_a import WorkResume, fx


class ReissueAfterComputation(WorkResume):
    def test_same_lane_new_generation_reuses_finished_result_and_takes_one_audit(self):
        # The production runner stops unfinished work at E. Cover a completed result
        # crossing E on return from the runner, never an extension of the signed hour.
        audit, events = self.handoff(), []
        visible, selected = Event(), Event()
        one = SimpleNamespace(expires_at=None)
        before, after, seals = [], [], []
        home = self.harness.home

        def available(head):
            if visible.is_set() and not selected.is_set():
                selected.set()
                return (one,)
            return ()

        def compute(job, *, submit=None):
            self.assertIs(job, one)
            seals.append(self.worker._planned_report_path(before[0].ticket_hex()).read_bytes())
            events.append("audit")

        def engine(job):
            self.assertFalse(before, "the native work of this range has already finished")
            old = home.store.held(self.worker.script, home.now)
            result = self.engine(job)
            events.append("finished")
            before.append(old)
            visible.set()
            audit.request_lookup()
            self.assertTrue(selected.wait(2), "the lone audit must not wait for a second slot")
            self.harness.now = home.now = old.deadline
            new = home.local()
            after.append(new)
            events.append("new lease")
            return result

        def publish(*args, **kwargs):
            events.append("delivered")
            self.publish(*args, **kwargs)

        audit.open_audit_round = available
        audit.compute = compute
        end = perf_counter() + 6
        self.worker.stream_planned(fx.CHAIN, 0, engine, lambda: perf_counter() >= end,
                                   audit_handoff=audit, publish_report=publish, follow_gold_plan=True,
                                   round_limit=2)
        [old], [new] = before, after
        self.assertEqual(new["range"], str(old.range))
        self.assertEqual(new["ticket"], old.ticket_hex())
        self.assertNotEqual(new["assigned_ticket"], old.lease_wire())
        self.assertEqual(events, ["finished", "new lease", "audit", "delivered"])
        self.assertEqual(len(self.computed), 1)
        [(number, work, root, path, raw)] = self.receipts
        self.assertEqual(number, 1)
        self.assertEqual(seals, [raw])
        self.assertEqual(path.read_bytes(), raw)
        self.assertEqual(work["assigned_ticket"], new["assigned_ticket"])
        self.assertEqual(self.worker._retained_report(old.ticket_hex())[0]["report_root"], root)
        self.assertEqual(json.loads(self.cursor.read_bytes())["round"], 2)
