"""An unavailable backlog, then head change, then recovery on the new head."""
import sqlite3
from contextlib import closing
from threading import Lock
from types import SimpleNamespace
from unittest.mock import patch
from incident_audits_grants import Grants, f, exp
from light_gateway import CoreObservationError, HeadChanged
from light_ticket_cycle import LightTicketCycle
from light_work_client import WorkHeadChanged, WorkServiceUnavailable
from planned_work_gateway import PlannedWorkGateway


class BacklogThenPlan(Grants):
    def test_signed_report_survives_two_delayed_retries(self):
        g = self.gateway(f.OWNER)
        r = self.assigned(g, 318)
        db = self.enterContext(closing(sqlite3.connect(self.pins[f.OWNER])))

        def signed():
            return db.execute('SELECT * FROM compact_gold_reports WHERE request_id=?', (r.request,)).fetchone()

        saved = signed()
        self.assertIn(exp.sign(r.owner, r.challenge(g.tip)), saved)
        rpc = g._call
        g._call = lambda method, args: (exp.PARENT if method == 'getblockhash' and args == [21]
                                        else rpc(method, args))
        work = object.__new__(PlannedWorkGateway)
        work.archive_free_gold, work.audit_queue, work.early_audit_challenges = True, None, None
        work.gold_settlement, work._backlog_cache = g.gold_settlement, None
        work._backlog_refresh = Lock()
        work.status = lambda: dict(g._head(), ready=bool(delays))
        delays, resumed = [], []

        def observe():
            self.assertLessEqual(len(delays), 2)
            try:
                view = work.audit_backlog()
                if len(delays) == 1:
                    g.tip = exp.BLOCK
                work._ready_head(view["head_hash"], "Gold plan")
                return dict(view, ticket_plan=dict(anchor=exp.ANCHOR))
            except HeadChanged as exc:
                raise WorkHeadChanged(str(exc)) from exc
            except CoreObservationError as exc:
                self.assertIn("not ready for Gold audit backlog", str(exc))
                raise WorkServiceUnavailable(str(exc)) from exc

        cycle = LightTicketCycle(SimpleNamespace(genesis=g.genesis, status=observe), actor="fixture",
                                 actor_script=g.signer.script, sign=exp.sign, state=self.folder)

        def next_ticket(anchor, *args, initial_status, **kw):
            resumed.append((anchor, initial_status[0]["head_hash"]))

        with patch("light_ticket_cycle._wait_to_retry", lambda seconds, stop: delays.append(seconds)), \
                patch.object(cycle, 'stream_planned', next_ticket):
            cycle._stream_gold_plans(exp.ANCHOR, 0, None, lambda: bool(resumed), audit_handoff=None,
                                     publish_report=None, observe_plan=None, submit_audit=None)
        self.assertEqual(delays, [1.0, 2.0])
        self.assertEqual(resumed, [(exp.ANCHOR, exp.BLOCK)])
        self.assertEqual(signed(), saved)
