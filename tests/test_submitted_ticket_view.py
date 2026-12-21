"""An assignment, a submitted report and an audit are three different observations."""
from types import SimpleNamespace
import unittest
from unittest.mock import patch

import test_expired_self_reports as fixture
from planned_work_gateway import PlannedWorkGateway


class SubmittedTicketView(unittest.TestCase):
    def setUp(self):
        self.fixture = fx = fixture.Expiry()
        fx.setUp()
        self.addCleanup(fx.doCleanups)
        self.enterContext(patch("planned_work_gateway.time", lambda: fx.now))
        self.placed = {}
        self.admitted = set()
        self.connect()

    def connect(self):
        fx = self.fixture
        g = fx.g
        rpc = g._call
        def with_admission(method, params):
            if method == 'getpgngoldticketplan' and len(params) == 6:
                return dict(head_hash=g.tip, self_admitted=[n for n in params[5] if n in self.admitted])
            return rpc(method, params)
        g._call = with_admission
        v = object.__new__(PlannedWorkGateway)
        v.genesis, v.audit_queue = g.genesis, None
        v.ticket_assignments, v.self_reservations = g.ticket_assignments, fx.service
        v.archive_free_gold, v.early_audit_challenges = True, None
        v._ready_head, v._call = g._ready_head, self.read_core
        v.gold_settlement = g.gold_settlement
        v.gold_settlement.recent_reports.clock = lambda: fx.now
        v._chain_claims = SimpleNamespace(pending=lambda head, exclude: [])
        v.open_audits = SimpleNamespace(own_members_for_display=lambda tip: self.placed)
        v._scientific_coverage_at = v._next_unissued_tickets = lambda head: None
        self.v = v

    def read_core(self, method, args):
        g = self.fixture.g
        if method != 'getpgnworkview' or len(args) != 4:
            return g._call(method, args)
        kind, offset, limit, key = args
        state = dict(genesis=g.genesis, bestblockhash=g.tip, height=g._head()['head_height'],
                     leases=[], active_lease_count=0, lease_offset=offset, range_origin='100',
                     range_limit='100000', ticket_width='10')
        result = dict(schema='PGN_WORK_VIEW_V1', kind=kind, offset=offset, limit=limit,
                      state=state, reports=[], audits=[])
        if key:
            result.update(request_id=key)
        return result

    def view(self, request=None, *, offset=0, kind='tickets', limit=100):
        payload = dict(kind=kind, offset=offset, limit=limit, head_hash=self.fixture.g.tip)
        if request:
            payload.update(request_id=request, limit=1)
        return self.v.work_view(payload)['view']

    def stage(self, number=26, seconds=17):
        fx = self.fixture
        piece = fixture.reservation(number, fixture.ALICE, issued=fx.now)
        fx.now += seconds
        return fx.stage(piece)

    def test_accepted_neighbour_ahead_keeps_both_clocks_until_signed_expiry(self):
        from self_reservations import SKEW
        fx = self.fixture
        piece = fixture.reservation(26, fixture.BOB, issued=fx.now+SKEW)
        self.assertIs(fx.store.receive(piece), True)
        received = fx.now
        fx.stage(piece)
        for now in (received, piece.issued+30, piece.deadline-1):
            fx.now = now
            for key in (None, piece.request):
                with self.subTest(now=now, key=key):
                    rows = self.view(key)['state']['leases']
                    self.assertEqual(len(rows), 1)
                    row = rows[0]
                    self.assertEqual(row['reported_time'], received)
                    self.assertEqual((row['issued_time'], row['deadline_time']), (piece.issued, piece.deadline))
                    self.assertNotIn('ticket_in_block', row)
        fx.now = piece.deadline
        self.assertFalse(self.view()['state']['leases'])
        row = dict(fx.db.execute('SELECT request_id,report_root FROM compact_gold_report_display_times'))
        fx.restart()
        self.connect()
        fx.g.tip = fixture.BLOCK
        self.placed[piece.request] = (26, piece.owner, row[piece.request], fixture.BLOCK, 22,
                                      dict(start='360', end='370'))
        located, = self.view()['state']['leases']
        self.assertTrue(located['ticket_in_block'])
        self.assertEqual((located['issued_time'], located['deadline_time']), (piece.issued, piece.deadline))

    def test_clock_outside_accepted_skew_cannot_supply_dates(self):
        from self_reservations import SKEW
        piece = self.stage()
        with self.fixture.db as db:
            db.execute("UPDATE compact_gold_report_display_times SET received=?", (piece.issued-SKEW-1,))
        self.assertFalse(self.view()['state']['leases'])

    def test_transition_between_pages_identifies_new_order_on_unchanged_head(self):
        fx = self.fixture
        fx.g.window = list(range(101))
        for n in range(101):
            piece = fixture.reservation(n, '0014'+f'{n+1:040x}', issued=fx.now)
            self.assertIs(fx.store.receive(piece), True)
            fx.now += 1
        def page(offset):
            out = self.view(offset=offset, limit=100)['state']
            self.assertEqual(out['active_lease_count'], 101)
            self.assertEqual(out['bestblockhash'], fx.g.tip)
            self.assertRegex(out.get('ticket_page_revision',''), '^[0-9a-f]{64}$')
            return out['ticket_page_revision'], [r['ticket_number'] for r in out['leases']]
        initial, first = page(0)
        self.assertEqual(first[0], '101')
        self.assertEqual(page(100), (initial, ['1']))
        fx.stage(piece)
        changed, last = page(100)
        self.assertNotEqual(initial, changed)
        self.assertEqual(last, ['101'])
        final, first = page(0)
        self.assertEqual(changed, final)
        self.assertEqual(first[0], '100')
        self.assertCountEqual(first+last, [str(i+1) for i in range(101)])

    def test_placed_member_keeps_one_revision_on_every_page(self):
        """Alex, 21 Dec 2026: page 4 never showed. The page holding a placed Gold member renamed its
        row to the audit key before the revision was taken, so that page and the others disagreed."""
        fx = self.fixture
        fx.g.window = list(range(101))
        for n in range(101):
            piece = fixture.reservation(n, '0014'+f'{n+1:040x}', issued=fx.now)
            self.assertIs(fx.store.receive(piece), True)
            fx.now += 1
        request, key, root, owner = 'a'*64, 'b'*64, 'c'*64, '0014'+'d'*40
        def placed(head, shown, request_id):
            lease = dict(request=request, ticket_number='500', start='100', end='200', miner_script=owner,
                         report_root=root, state='submitted_pending_audits', ticket_in_block=True,
                         source='gateway_pending')
            report = dict(request_id=key, ticket_request=request, report_root=root, miner_script=owner,
                          scientific_accepted=False, source='gateway_pending', commitment_height=1,
                          commitment_block='e'*64)
            return [(lease, report, dict(request_id=key, audited=False, jobs=[]))]
        self.v._own_placed_rows = placed
        first = self.view(offset=0, limit=100)['state']
        second = self.view(offset=100, limit=100)['state']
        self.assertIn(key, [lease['request'] for lease in second['leases']])
        self.assertEqual(first['ticket_page_revision'], second['ticket_page_revision'])

    def test_receipt_without_block_is_not_an_audit_or_a_search(self):
        piece = self.stage()
        for request in (None, piece.request):
            view = self.view(request)
            lease, = view['state']['leases']
            report, = view['reports']
            self.assertTrue(lease['report_staged'])
            self.assertNotIn('ticket_in_block', lease)
            self.assertEqual((lease['state'], lease['source']), ('report_submitted', 'gateway_pending'))
            self.assertEqual((lease['ticket_number'], lease['start'], lease['end']), ('27', '360', '370'))
            self.assertEqual((lease['issued_time'], lease['deadline_time']), (piece.issued, piece.deadline))
            self.assertEqual(lease['reported_time'], self.fixture.now)
            self.assertEqual(report['request_id'], lease['request'])
            self.assertEqual(report['report_root'], lease['report_root'])
            self.assertEqual(report['miner_script'], piece.owner)
            self.assertFalse(report['scientific_accepted'])
            self.assertFalse({'height', 'block', 'commitment_height', 'commitment_block',
                              'signature', 'proof', 'assigned_ticket'}.intersection(report.keys() | lease.keys()))
            self.assertEqual(view['audits'], [])
        self.assertEqual(self.view(kind='audits')['state']['active_lease_count'], 0)
        self.assertEqual(self.fixture.settlement.batches.pending_work(self.fixture.g._head()), (0, []))

    def test_page_boundary_restart_and_exact_expiry(self):
        older = self.stage()
        newer = self.stage(59)
        fx = self.fixture
        fx.restart()
        self.connect()
        for offset, piece in enumerate((newer, older)):
            page = self.view(offset=offset, limit=1)
            self.assertEqual(page['state']['active_lease_count'], 2)
            lease, = page['state']['leases']
            self.assertEqual(lease['reported_time'], piece.issued + 17)
            self.assertEqual(self.view(lease['request'])['state']['leases'][0]['request'], lease['request'])
        self.assertFalse(self.view(offset=2, limit=1)['state']['leases'])
        fx.now = older.deadline
        self.assertFalse(self.view(older.request)['state']['leases'])
        self.assertEqual(self.view()['state']['active_lease_count'], 1)
        self.assertEqual(fx.db.execute('SELECT COUNT(*) FROM compact_gold_reports').fetchone()[0], 2)

    def test_new_parent_still_free_then_verified_placement_replaces_row(self):
        piece = self.stage()
        self.fixture.g.tip = fixture.BLOCK
        row, = self.view()['state']['leases']
        self.assertTrue(row['report_staged'])
        self.placed[piece.request] = (26, piece.owner, row['report_root'], fixture.BLOCK,
                                      22, dict(start='360', end='370'))
        page = self.view()
        self.assertEqual(page['state']['active_lease_count'], 1)
        placed, = page['state']['leases']
        self.assertTrue(placed['ticket_in_block'])
        self.assertNotIn('report_staged', placed)
        self.assertEqual(placed['request'], row['request'])
        self.assertEqual(len(page['audits']), 1)
        self.assertEqual((placed['issued_time'], placed['deadline_time']), (piece.issued, piece.deadline))
        self.fixture.now = piece.deadline + 1
        expired, = self.view()['state']['leases']
        self.assertEqual((expired['issued_time'], expired['deadline_time']), (piece.issued, piece.deadline))
        with self.fixture.db as db:
            db.execute("UPDATE compact_gold_reports SET count_root=?", ('de'*32,))
        changed, = self.view()['state']['leases']
        self.assertNotIn('issued_time', changed)
        self.assertNotIn('deadline_time', changed)

    def test_no_phantom_if_range_closed_or_receipt_no_longer_matches(self):
        self.stage()
        fx = self.fixture
        fx.g.window.remove(26)
        fx.g.tip = fixture.BLOCK
        self.assertFalse(self.view()['state']['leases'])
        fx.g.tip = fixture.PARENT
        fx.g.window.append(26)
        with fx.db:
            fx.db.execute('UPDATE compact_gold_report_display_times SET report_root=?', ('ba' * 32,))
        self.assertFalse(self.view()['state']['leases'])
        with fx.db:
            fx.db.execute('DELETE FROM compact_gold_reports')
        self.assertFalse(self.view()['state']['leases'])

    def test_corrupt_assignment_does_not_hide_other_ticket(self):
        old = self.stage()
        new = self.stage(59)
        with self.fixture.db as db:
            db.execute('UPDATE compact_gold_assignments SET proof=? WHERE request_id=?', ('00', new.request))
        row, = self.view()['state']['leases']
        self.assertEqual(row['ticket_number'], str(old.range + 1))

    def test_outside_moving_window_is_not_proof_of_settlement(self):
        self.stage()
        self.fixture.g.window.remove(26)
        self.admitted.add("26")
        self.fixture.g.tip = fixture.BLOCK
        row, = self.view()['state']['leases']
        self.assertTrue(row['report_staged'])
        self.assertEqual(row['ticket_number'], '27')

    def test_view_cannot_suppress_another_owners_claim(self):
        piece = self.stage()
        req = piece.request
        foreign = dict(request=req, report_root='cd'*32, miner_script=fixture.BOB, source='chain_claim',
                       ticket_in_block=True, state='submitted_pending_audits')
        report = dict(request_id=req, miner_script=fixture.BOB, report_root='cd'*32, source='chain_claim')
        audit = dict(request_id=req, audited=False, jobs=[])
        self.v._chain_claim_rows = lambda head, exclude: [(foreign, report, audit)]
        view = self.view()
        submitted, claimed = view['state']['leases']
        self.assertEqual(submitted['ticket_request'], claimed['request'])
        self.assertNotEqual(submitted['request'], claimed['request'])
        self.assertEqual(view['audits'], [audit])
        self.assertEqual(self.view(submitted['request'])['state']['leases'], [submitted])
        self.assertEqual(self.view(req)['state']['leases'], [claimed])


if __name__ == '__main__':
    unittest.main()
