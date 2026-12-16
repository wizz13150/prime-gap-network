"""An idle thread must not use a regular audit as an extra before its peer starts."""
import threading
from types import SimpleNamespace
import unittest
from unittest.mock import patch

import test_mining_flow_cycle as fixture
from horizon_mining_flow import MiningFlow


class RegularAuditPriority(unittest.TestCase):
    def test_slow_second_lane_receives_second_regular_audit(self):
        self.delayed_lane('test_controller_sends_two_complete_audits_then_computes_its_range')

    def test_slow_distinct_lab_actor_receives_second_regular_audit(self):
        self.delayed_lane('test_lab_actors_keep_legacy_computation_before_native_service')

    def delayed_lane(self, case):
        # Only the start order changes. Once a second assignment has happened
        # or the first lane has yielded once, let the other lane enter.
        release, prepared, timed_out = threading.Event(), threading.Event(), threading.Event()
        prepare = MiningFlow.prepared
        def ready(flow, work):
            prepare(flow, work)
            prepared.set()
        begin = MiningFlow.audit_work
        choose = MiningFlow.bind_audit_cycle
        original = getattr(MiningFlow, 'regular_audit_pending_elsewhere', None)
        def start(flow, audit, pos):
            if not prepared.wait(5) or (pos == 1 and not release.wait(5)):
                timed_out.set()
            return begin(flow, audit, pos)
        def after(flow, pos, audit):
            choose(flow, pos, audit)
            if flow.worker.rpc.assigned == 2:
                release.set()
        def priority(flow, pos):
            defer = original(flow, pos)
            if defer:
                release.set()
            return defer
        with patch.object(MiningFlow,'prepared',ready), patch.object(MiningFlow,'audit_work',start), patch.object(
                MiningFlow,'bind_audit_cycle',after), patch.object(
                MiningFlow,'regular_audit_pending_elsewhere',priority,create=True):
            fixture.MiningFlowCycleTests(case).debug()
        self.assertFalse(timed_out.is_set())
        self.assertTrue(release.is_set())

    def test_existing_assignment_or_native_service_is_never_delayed(self):
        import tempfile
        from pathlib import Path
        state = dict(stage='prepared', hold=None, audits=[dict(stage='committed'), None])
        flow = object.__new__(MiningFlow)
        flow.cycles = SimpleNamespace(pending=lambda pos, **k: 'cycle' if pos==1 else None,
                                      snapshot=lambda key: state)
        with tempfile.TemporaryDirectory() as tmp:
            audit = SimpleNamespace(folder=Path(tmp))
            flow.audit_lanes=[SimpleNamespace(folder=Path(tmp)/'0'),audit]
            self.assertTrue(flow.regular_audit_pending_elsewhere(0))
            (audit.folder / 'current.json').touch()
            self.assertFalse(flow.regular_audit_pending_elsewhere(0))
            (audit.folder / 'current.json').unlink()
            state['native_service']={}
            self.assertFalse(flow.regular_audit_pending_elsewhere(0))
            del state['native_service']
            state['audits'][1]=dict(stage='unavailable')
            self.assertFalse(flow.regular_audit_pending_elsewhere(0))

    def test_unavailable_second_signer_releases_first_without_claiming_another_duty(self):
        import json
        import tempfile
        from pathlib import Path
        from horizon_audit_batch import reserve_assignments
        from horizon_work_cycle import WorkCycleJournal

        work = json.loads((fixture.ROOT / 'tests/fixtures/network/issued-work.json').read_bytes())
        work['ticket_number'] = str((int(work['start']) - 150000000000000000000) // 200000000000000 + 1)
        request = work['request_id']
        root = Path(self.enterContext(tempfile.TemporaryDirectory()))
        flow = object.__new__(MiningFlow)
        flow.cycles = WorkCycleJournal(root / 'cycles', work['genesis'])
        self.addCleanup(flow.cycles.close)
        flow.cycles.prepare(work)
        flow.cycles.attach(request, 0, dict(stage='assigned', request='b'*64, slot=0, attempt=0))
        flow.cycles.published(request, 0, 'b'*64, 0, 0, 'c'*64)
        lock = threading.RLock()
        flow.audit_lanes = []
        for pos in (0, 1):
            worker = SimpleNamespace(network_lock=lock, audit_prefix_supported=False,
                audit_group_journal=root/'group.json', audit_publishers=flow.audit_lanes,
                defer_extra=lambda i=pos: flow.regular_audit_pending_elsewhere(i))
            flow.audit_lanes.append(SimpleNamespace(worker=worker, folder=root/str(pos)))
        first, second = flow.audit_lanes
        self.assertIsNone(reserve_assignments(first))
        self.assertIs(reserve_assignments(second), NotImplemented)  # Core uses the single RPC.
        self.assertFalse(flow.cycles.may_search(request))
        flow.cycles.attach(request, 1, dict(stage='unavailable', anchor='d'*64,
                           reason='no_eligible_independent_work'), permission_verified=True)
        self.assertTrue(flow.cycles.may_search(request))
        self.assertIs(reserve_assignments(first), NotImplemented)
        self.assertEqual([task['stage'] for task in flow.cycles.snapshot(request)['audits']],
                         ['committed', 'unavailable'])

    def test_two_recovered_cycles_with_opposite_vacancies_must_not_wait_for_each_other(self):
        import tempfile
        from pathlib import Path
        from horizon_audit_batch import reserve_assignments
        from test_work_cycle import WorkCycleJournal, work, task

        root = Path(self.enterContext(tempfile.TemporaryDirectory()))
        one, two = work(1), work(2)
        requests = [item['request_id'] for item in (one, two)]
        def publish(cycles, req, pos, num):
            self.assertTrue(cycles.may_audit(req, pos))
            cycles.published(req, pos, task(num)['request'], pos, 0, f'{num+300:064x}')
        cycles = WorkCycleJournal(root / 'cycles', one['genesis'])
        try:
            # First finish both services of one prepared ticket. The search
            # has not started yet and an audit of the next one is committed.
            cycles.prepare(one)
            for pos in (0,1):
                cycles.attach(requests[0], pos, task(200+pos, pos))
                publish(cycles, requests[0], pos, 200+pos)
            cycles.prepare(two)
            cycles.attach(requests[1], 0, task(210, 0))
            publish(cycles, requests[1], 0, 210)
            cycles.reopen_audit(requests[0], 0, task(200)['request'], 0, 0, f'{500:064x}')
            self.assertTrue(cycles.retire_assignment(requests[0], 0, task(200)['request'], 0, 0))
        finally:
            cycles.close()
        flow = object.__new__(MiningFlow)
        flow.cycles = WorkCycleJournal(root / 'cycles', one['genesis'])
        self.addCleanup(flow.cycles.close)
        lock = threading.RLock()
        flow.audit_lanes = []
        for pos in (0, 1):
            worker = SimpleNamespace(network_lock=lock, audit_prefix_supported=False,
                audit_group_journal=root/'group.json', audit_publishers=flow.audit_lanes,
                defer_extra=lambda i=pos: flow.regular_audit_pending_elsewhere(i))
            flow.audit_lanes.append(SimpleNamespace(worker=worker, folder=root/str(pos)))
        self.assertEqual([flow.pending_audit(i) for i in (0,1)], requests)
        self.assertEqual([reserve_assignments(a) for a in flow.audit_lanes], [NotImplemented]*2)
        for pos, req in enumerate(requests):
            flow.cycles.attach(req, pos, task(220+pos, pos))
            publish(flow.cycles, req, pos, 220+pos)
            self.assertTrue(flow.cycles.may_search(req))

    def test_group_recovery_precedes_priority_and_new_offers_go_to_regular_lane(self):
        from pathlib import Path
        import tempfile
        from horizon_audit_batch import reserve_assignments
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            lock = threading.RLock()
            peers = []
            for position in range(2):
                folder = root / str(position)
                folder.mkdir()
                worker = SimpleNamespace(network_lock=lock, audit_prefix_supported=True,
                                         audit_group_journal=root/'group.json', audit_publishers=peers,
                                         defer_extra=lambda i=position: i==0)
                peers.append(SimpleNamespace(worker=worker, folder=folder))
            retained = peers[0].folder/'current.json'
            retained.write_text('{"saved": true}')
            self.assertEqual(reserve_assignments(peers[0]),{'saved':True})
            retained.unlink()
            # The same invocation after recovering a prior commitment can
            # see empty journals on both sides. Only lane 1 needs a duty.
            with patch('horizon_audit_batch.apply_group',return_value=[dict(available=False)]*2) as group:
                self.assertIsNone(reserve_assignments(peers[0]))
                group.assert_not_called()
                self.assertIsNone(reserve_assignments(peers[1]))
                self.assertEqual([op[0].folder for op in group.call_args.args[0]], [peers[1].folder])
            peers[0].worker.audit_prefix_supported=False
            self.assertIsNone(reserve_assignments(peers[0]))
            peers[0].worker.defer_extra=lambda: False
            self.assertIs(reserve_assignments(peers[0]),NotImplemented)
