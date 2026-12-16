"""An idle thread must not use a regular audit as an extra before its peer starts."""
import threading
from types import SimpleNamespace
import unittest
from unittest.mock import patch

import test_mining_flow_cycle as fixture
from horizon_mining_flow import MiningFlow


class RegularAuditPriority(unittest.TestCase):
    def test_slow_second_lane_receives_second_regular_audit(self):
        # Only the start order changes. Once a second assignment has happened
        # or the first lane has yielded once, let the other lane enter.
        release = threading.Event()
        begin = MiningFlow.audit_work
        choose = MiningFlow.bind_audit_cycle
        original = getattr(MiningFlow, 'regular_audit_pending_elsewhere', None)
        def start(flow, audit, pos):
            if pos == 1:
                release.wait(5)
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
        with patch.object(MiningFlow,'audit_work',start), patch.object(
                MiningFlow,'bind_audit_cycle',after), patch.object(
                MiningFlow,'regular_audit_pending_elsewhere',priority,create=True):
            fixture.MiningFlowCycleTests(
                'test_controller_sends_two_complete_audits_then_computes_its_range').debug()
        self.assertTrue(release.is_set())

    def test_existing_assignment_or_native_service_is_never_delayed(self):
        import tempfile
        from pathlib import Path
        state = dict(stage='prepared', hold=None, audits=[dict(stage='committed'), None])
        flow = object.__new__(MiningFlow)
        flow.cycles = SimpleNamespace(pending=lambda *a, **k:'cycle', snapshot=lambda key: state)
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
