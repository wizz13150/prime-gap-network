import test_light_owned_progress as p


class Restart(p.Case):
    def test_restart_after_each_slot_while_ticket_computes(self):
        f=p.LiveAudit()
        for slot in (0,1):
            self.progress.announce("computing",p.work())
            jobs=f.jobs()
            jobs[0]["ticket_id"]=f"{slot+220:02x}"*32
            with self.progress.monitor_audit(dict(f.assignment(),slot=slot),jobs):
                pass
            self.progress=self.fresh()
            self.progress.announce("computing",p.work())
            self.assertEqual([s['audit_ref']['slot'] for s in self.progress.audit_steps if s['state']=='computed'],
                             list(range(slot+1)))
