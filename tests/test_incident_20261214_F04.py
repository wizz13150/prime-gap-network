from types import SimpleNamespace
import unittest
from planned_work_gateway import PlannedWorkGateway


class Hours(unittest.TestCase):
    def test_three_unsettled_claims_and_a_competing_owner_at_h318(self):
        g=object.__new__(PlannedWorkGateway); g.genesis='00'*32
        owner='0014'+'37'*20
        signed={(f'{n:064x}',owner):1797275994-n for n in (1009,1005,920)}
        g._chain_claims=SimpleNamespace(signed_hours=lambda:signed)
        leases=[dict(ticket_request=r,request='ab'*32,miner_script=o,state='audits_assigned') for r,o in signed]
        leases.append(dict(leases[0],miner_script='0014'+'38'*20))
        for _ in range(2):
            g._add_claim_signed_hours(dict(state=dict(height=318,leases=leases)))
            for row,t in zip(leases,signed.values()):
                self.assertEqual((row['issued_time'],row['deadline_time']),(t-3600,t))
            self.assertNotIn('deadline_time',leases[-1])
