"""Close signal exposed to Horizon. The Qt window itself is outside Python."""
from types import SimpleNamespace
from unittest.mock import patch
from incident_audits_dialogue import Dialogue, f, report, OpeningKind, subject
from planned_work_gateway import PlannedWorkGateway
from relay_open_audits import OWN_PENDING_FRESH, report_wire


class CloseGuard(Dialogue):
    def close_status(self):
        # Exercise the actual /v1/status projection without a running Core.
        def call(method, args):
            self.assertEqual((method, args), ("getblockhash", [0]))
            return self.genesis

        gateway = PlannedWorkGateway.__new__(PlannedWorkGateway)
        gateway.genesis = self.genesis
        gateway._gold_plan_cache = None
        gateway._call = call
        gateway._head = self.a._head
        gateway.archive_free_gold = True
        gateway.early_audit_challenges = gateway.plan_approvals = None
        gateway.gold_plan_at = lambda head: ({}, SimpleNamespace(rounds=1))
        gateway.gold_ticket_round_limit_at = gateway.gold_audit_centiles_at = lambda head: 1
        gateway.gold_followups_at = lambda head: False
        gateway.open_audits = self.a.open_audits
        gateway.gold_settlement = self.a.gold_settlement
        return gateway.status()["open_audits_pending"]

    def test_long_round_does_not_authorize_close_before_last_page(self):
        rows = [report(1200 + i) for i in range(32)]
        due = rows[-1]
        self.core.include(due, 361)
        with patch("relay_open_audits.time") as clock:
            clock.monotonic.return_value = 0
            self.start(rows, 361)
            self.assertEqual(self.close_status(), 1)
            clock.monotonic.return_value = 300
            self.assertIsNone(self.close_status())
            statuses = []
            exchange = self.a.exchange_open_audit

            def observe(head, action, payload):
                reply = exchange(head, action, payload)
                statuses.append((action, self.close_status()))
                return reply

            with patch.object(self.a, "exchange_open_audit", observe):
                self.owner.open_audit_round(self.core.move(362))
            self.assertEqual([len(page) for page in self.a.pages], [8] * 8)
            self.assertIn(due.request, self.a.pages[-1])
            self.assertEqual(statuses, [("work", None)] * 3 + [("work", 1), ("open", 0)])

    def test_slow_pages_age_a_batch_member_without_refreshing_or_erasing_it(self):
        member, other = report(1300), report(1301)
        service = self.a.open_audits
        self.core.move(361)
        self.batch(self.a, [member], 361)
        with patch("relay_open_audits.time") as clock:
            clock.monotonic.return_value = 0
            service.miner_work(f.OWNER, [report_wire(member)])
            self.assertEqual(self.close_status(), 1)
            clock.monotonic.return_value = OWN_PENDING_FRESH
            service.miner_work(f.OWNER, [report_wire(other)])
            self.assertEqual(self.close_status(), 1)
            clock.monotonic.return_value += 1
            self.assertIsNone(self.close_status())
            service.miner_work(f.OWNER, [report_wire(other)])
            self.assertIsNone(self.close_status())
            self.core.settled.add(subject(member, False))
            self.core.move(363)
            service.miner_work(f.OWNER, [report_wire(member)])
            self.assertEqual(self.close_status(), 0)

    def test_served_miner_cannot_clear_or_create_a_local_wait(self):
        service = self.a.open_audits
        own, remote = report(1501), report(1502, owner=f.AUDITOR)
        self.core.move(361)
        for r in (own, remote):
            self.core.include(r, 361)
        with patch("relay_open_audits.time") as clock:
            clock.monotonic.return_value = 0
            service.miner_work(f.AUDITOR, [report_wire(remote)])
            self.assertIsNone(self.close_status())
            service.miner_work(f.OWNER, [report_wire(own)])
            clock.monotonic.return_value = 300
            service.miner_work(f.AUDITOR, [])
            service.miner_work(f.OWNER, [report_wire(report(1503))])
            self.assertIsNone(self.close_status())
            service.miner_work(f.OWNER, [])
            self.assertEqual(self.close_status(), 0)

    def test_evicted_subject_does_not_authorize_an_immediate_close(self):
        service = self.a.open_audits
        older, due = report(1601), report(1602)
        self.core.include(older, 360)
        self.core.include(due, 361)
        self.core.move(360)
        with patch("relay_open_audits.MAX_DRAWS_PER_HEAD", 1), patch("relay_open_audits.time") as clock:
            clock.monotonic.return_value = 0
            service.miner_work(f.OWNER, [report_wire(older)])
            clock.monotonic.return_value = 300
            self.start([due], 361)
            self.assertEqual(set(service._own_pending), {due.request})
            self.assertEqual(self.close_status(), 1)
            self.owner.open_audit_round(self.core.move(362))
            self.assertIn(due.request, service.openings)
            self.assertIsNone(self.close_status())
            service.miner_work(f.OWNER, [])
            self.assertEqual(self.close_status(), 0)

    def test_unknown_stale_busy_opened_and_second_identity(self):
        r = report(1209)
        self.core.include(r, 361)
        self.core.move(361)
        service = self.a.open_audits
        self.assertIsNone(service.own_openings_pending())
        self.assertEqual(service.miner_work(f.OWNER, [report_wire(r)])['open'], [])
        self.assertEqual(service.own_openings_pending(), 1)
        with patch("relay_open_audits.time.monotonic", return_value=service._own_seen + 10_000):
            self.assertIsNone(service.own_openings_pending())
        self.assertIsNone(self.b.open_audits.own_openings_pending())
        self.start([r], 362)
        self.assertEqual(service.own_openings_pending(), 0)
        self.assertEqual(self.transfer(OpeningKind, self.a, self.b), 1)
        self.a.open_audits.stop()
        self.finish({r.request})
