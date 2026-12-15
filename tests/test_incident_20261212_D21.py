import test_light_owned_progress as p


class Pair(p.Case):
    def test_both_slots_must_share_one_request_and_beacon(self):
        f=p.LiveAudit()
        for delta in ({},{'audit_beacon':'cf'*32},{'request_id':'dc'*32}):
            for slot in (0,1):
                jobs=f.jobs()
                jobs[0]['ticket_id']=f'{slot+244:02x}'*32
                with self.progress.monitor_audit(dict(f.assignment(),slot=slot,**(delta if slot else {})),jobs):
                    pass
            pair=self.lines[-1][1]['audit_service']['cycle']['audits']
            self.assertEqual([x['state'] for x in pair],
                             ['unavailable' if delta else 'computed','computed'])
