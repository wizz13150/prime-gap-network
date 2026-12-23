"""A503 — Un état prêt ne vaut pas attribution quand la promesse appartient à une autre branche."""
from time import perf_counter
from unittest.mock import patch
import json

import incident_gold_routes as fork
from incident_gold_refus import assignment, empty_audits, engine, plan


class FunctionalAvailability(fork.ForkRoute):
    def test_wait_at_wrong_anchor_until_admitted_replacement_starts_calculation(self):
        state = self.root
        self.root = state / "work-request-rounds"
        journal, initial, old_wire = self.retain(201)
        self.reopen()
        c = self.client
        self.head["ticket_work_rounds"] = 202
        view = c.status
        c.status = lambda gateway=c._preferred, **kw: view(gateway)
        events, delivered = [], []

        def exchange(anchor, actor, number, head, *, gateway, **options):
            self.assertTrue(c.status()["ready"] and c.status()["work_issuer_ready"])
            if (gateway, number) in self.pending:
                # The real challenge authority rejects the anchor at the new head.
                return self.exchange(anchor, actor, number, head, gateway=gateway, **options)
            self.assertNotEqual(gateway, c._preferred)
            self.assertEqual(head, fork.CANON)
            quote = assignment(fork.f.GENESIS, 338)
            grant = self.brokers[gateway].offer(dict(self.head, genesis=fork.f.GENESIS),
                                               quote["request_id"], actor)
            self.assertEqual(grant["anchor"], head)
            scope = self.stores[gateway].pending_scope(fork.f.GENESIS, quote["request_id"])
            self.assertTrue(self.authority.authorize(scope, self.head))
            events.append("admitted")
            return dict(quote, early_audit=grant, issued_round=number)

        def pause(seconds, stopping, woken=None):
            self.assertEqual(journal.read_bytes(), initial)
            self.now += seconds

        c.planned_work = exchange
        cycle = plan.cycle.LightTicketCycle(c, actor="offline", actor_script=fork.f.OWNER,
                                             sign=lambda _: "test-only", state=state,
                                             on_unassigned=events.append,
                                             observe=lambda phase, work, root: events.append(phase))
        end = perf_counter() + 5
        with patch.object(plan.cycle, "_wait_to_retry", pause):
            cycle.stream_gold_plans(fork.f.GENESIS, 201, engine,
                                    lambda: bool(delivered) or self.now > 500 or perf_counter() >= end,
                                    audit_handoff=empty_audits(),
                                    publish_report=lambda a, n, work, root, **kw: delivered.append((n, work["range"])))
        self.assertEqual(events, ["HTTP 503", "admitted", "computing", "computed"])
        self.assertEqual(delivered, [(201, "338")])
        self.assertEqual(json.loads((state / "planned-work-cursor.json").read_bytes())["round"], 202)
        self.assertEqual(journal.with_name(f"201.{old_wire}.retired").read_bytes(), initial)
        self.assertNotEqual(json.loads(journal.read_bytes())["wire_round"], old_wire)
