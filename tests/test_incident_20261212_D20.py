import test_light_owned_progress as p


class Consecutive(p.Case):
    def test_no_extra_slot_on_next_ticket(self):
        fixture=p.LiveAudit()
        for number,slot in ((735,0),(735,1),(1085,0),(1093,1)):
            a=dict(fixture.assignment(),range=str(number-1),slot=slot,request_id=f"{number:064x}")
            with self.progress.monitor_audit(a,fixture.jobs()):
                pass
            cycle=self.lines[-1][1]['audit_service']['cycle']
            self.assertEqual((cycle['ticket_number'],cycle['active_index'],cycle['catch_up'],cycle['extra_audit_ids']),
                             (str(number),slot,False,[]))
