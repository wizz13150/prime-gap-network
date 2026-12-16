"""PGN-N15-2/3. Lost staging acknowledgement, verified H441 membership, cold miner."""
import json,unittest,threading
from unittest.mock import patch
import test_gr_initial_recovery as local
import test_gr_placed_peer as relay
from light_ticket_cycle import LightTicketCycle,compact_report_path

m=local.m

class LostStageReply(unittest.TestCase):
    def interrupted(self,ticket=1354,*,remote=False,lost=True,late=False,restart=True):
        fixture=self.fixture=relay.Pair() if remote else local.FirstClaim()
        self.addCleanup(fixture.doCleanups)
        stage=m.ProductionCycle.stage
        seen=[]
        def deliver_and_drop(flow,*args):
            result=stage(flow,*args)
            seen.append(result)
            if lost and len(seen)==1:
                self.assertTrue(result['report_staged'])
                raise m.h440.WorkConnectionError('accepted but response lost')
            return result
        with patch.object(m.ProductionCycle,'stage',deliver_and_drop):
            f,p=fixture.peer_interrupted(late=late) if remote else fixture.interrupt(ticket)
        self.assertEqual(len(seen),1)
        self.path=compact_report_path(p.root,fixture.request)
        self.assertEqual(bool(json.loads(self.path.read_bytes()).get('staged_parent')),not lost)
        self.journal=p.root/'gold-followups'/(fixture.request+'.json')
        self.original=self.journal.read_bytes()
        self.assertFalse((p.root/'gold-pending-publication.json').exists())
        if restart:
            before=p.miner
            p.miner=LightTicketCycle(p.client,actor=before.actor,actor_script=before.script,sign=before.sign,
                 state=before.outbox.root,verify=before.verify,count_proof_helper=before.count_proof_helper)
            self.assertEqual(p.miner.outbox.root,before.outbox.root)
        self.now=f.now
        self.f,self.p=f,p
        return f,p

    def resume(self):
        return self.p.miner.publish_audited_gold_followup('offline',publication_lock=threading.Lock(),
            audit_handoff=self.fixture.flow.fixture.handoff)

    def verify_accepted(self):
        result=self.resume()
        p=self.p
        self.assertTrue(result and result['accepted'],f"stage calls {p.client.stage_compact_report.call_count}, quote {p.client.planned_gold_work.call_count}, submissions {p.client.submit_planned_gold.call_count}")
        self.assertEqual(result['height'],442)
        self.assertEqual(self.journal.read_bytes(),self.original)
        p.client.submit_planned_gold.assert_called_once()
        self.assertEqual(self.fixture.flow.core.claims[self.fixture.report.range_number][0],self.fixture.report)

    def test_control_1354(self):
        f,p=self.interrupted(lost=False)
        f.now+=m.exp.HOUR-934
        self.verify_accepted()

    def test_1354_drop_after_stored(self):
        f,p=self.interrupted()
        f.now+=m.exp.HOUR-934
        self.verify_accepted()

    def test_1479_drop_at_e_minus_one(self):
        f,p=self.interrupted(1479)
        f.now+=m.exp.HOUR-1
        self.verify_accepted()

    def test_1354_peer_via_merkle(self):
        self.interrupted(remote=True)
        self.verify_accepted()

    def test_1479_ends_at_e(self):
        f,p=self.interrupted(1479)
        f.now+=m.exp.HOUR
        self.assertIsNone(self.resume())
        self.assertEqual(self.journal.read_bytes(),self.original)
        self.assertEqual(p.client.stage_compact_report.call_count,1)
        p.client.planned_gold_work.assert_not_called()
        p.client.submit_planned_gold.assert_not_called()

    def test_second_drop_before_a_new_restart(self):
        f,p=self.interrupted(remote=True)
        sent=p.client.stage_compact_report.side_effect
        first=self.path.read_bytes()
        def lose_second(*args):
            reply=sent(*args)
            self.assertTrue(reply['report_included'] and reply['initial_gold_retry'])
            raise m.h440.WorkConnectionError('also lost the retry acknowledgement')
        p.client.stage_compact_report.side_effect=lose_second
        with self.assertRaises(m.h440.WorkConnectionError):
            self.resume()
        p.client.planned_gold_work.assert_not_called()
        p.client.submit_planned_gold.assert_not_called()
        self.assertEqual(self.path.read_bytes(),first)
        self.assertNotIn('staged_parent',json.loads(first))
        p.client.stage_compact_report.side_effect=sent
        old=p.miner
        p.miner=LightTicketCycle(p.client,actor=old.actor,actor_script=old.script,sign=old.sign,
            state=old.outbox.root,verify=old.verify,count_proof_helper=old.count_proof_helper)
        self.verify_accepted()
        # The relay-only observation does not expose a signed inclusion. The existing
        # handoff rebinds once at prepare_batch: the receiver still stores parent H440.
        delivered=p.client.stage_compact_report.call_args_list
        self.assertEqual(len(delivered),4)
        self.assertEqual([c.args[1] for c in delivered],[m.exp.PARENT]+[m.exp.BLOCK]*3)
        self.assertTrue(all(c.args[2]==self.fixture.report for c in delivered))
        p.client.planned_gold_work.assert_called_once()
        self.assertEqual(json.loads(self.path.read_bytes())['staged_parent'],m.exp.BLOCK)

    def test_e_crossed_inside_certification(self):
        f,p=self.interrupted(1479)
        f.now+=m.exp.HOUR-1
        def over(*args):
            f.now+=1
            return p.builder.return_value
        p.builder.side_effect=over
        self.assertIsNone(self.resume())
        self.assertEqual(f.now,self.now+m.exp.HOUR)
        self.assertEqual(p.client.stage_compact_report.call_count,2)
        p.client.planned_gold_batch.assert_not_called()
        p.client.planned_gold_work.assert_not_called()
        p.client.submit_planned_gold.assert_not_called()
        self.assertEqual(json.loads(self.path.read_bytes())['staged_parent'],m.exp.BLOCK)

    def legacy_state(self):
        obj=json.loads(self.path.read_bytes())
        obj.pop('gold_stage_attempt',None)
        self.path.write_text(json.dumps(obj),encoding='utf-8')
        return self.path.read_bytes()

    def test_legacy_marker_absent_but_signed_inclusion(self):
        self.interrupted()
        self.legacy_state()
        self.verify_accepted()

    def test_legacy_marker_and_signed_inclusion_both_absent(self):
        f,p=self.interrupted(remote=True)
        original=self.legacy_state()
        observe=p.client.observe_compact_report
        def hint(*args):
            view=observe(*args)
            self.assertIsNone(view['inclusion'])
            return dict(view,staged_here=True)
        p.client.observe_compact_report=hint
        self.assertIsNone(self.resume())
        self.assertEqual(self.path.read_bytes(),original)
        self.assertEqual(p.client.stage_compact_report.call_count,1)
        p.client.planned_gold_work.assert_not_called()
        p.client.submit_planned_gold.assert_not_called()

    def test_no_retry_with_a_different_generation(self):
        f,p=self.interrupted()
        obj=json.loads(self.path.read_bytes())
        obj['report_root']='aa'*32
        self.path.write_text(json.dumps(obj),encoding='utf-8')
        self.assertIsNone(self.resume())
        self.assertEqual(json.loads(self.path.read_bytes()),obj)
        self.assertEqual(p.client.stage_compact_report.call_count,1)
        p.client.submit_planned_gold.assert_not_called()

    def test_new_draw_during_certification_never_reuses_placed_range(self):
        f,p=self.interrupted(remote=True)
        f.g.window=[1353,1475,1510]
        f.store.rng=m.SimpleNamespace(choice=min)
        selected=[]
        def draw(*args):
            piece=f.service.reserve(f.now)
            selected.append(piece.range)
            return p.builder.return_value
        p.builder.side_effect=draw
        self.verify_accepted()
        self.assertEqual(selected,[1510])
