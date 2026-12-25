"""C08. Preserve a verified hour across reordering, missing data and table/detail merges."""
import unittest
from unittest.mock import patch

from incident_ticket_keys import probe
from test_chain_claims_pages import Gateway, HEAD, OWNER, request


class Issued(unittest.TestCase):
    def test_reverse_rows_unknown_then_signed_with_competing_clock(self):
        gateway = Gateway(3,0)
        rows = gateway._chain_claims.rows
        for row, deadline in zip(rows,(None,1797275994,1797283194)):
            row["deadline"] = deadline
        def page(now):
            with patch("planned_work_gateway.time", return_value=now):
                view = gateway.work_view(dict(head_hash=HEAD, kind="tickets", offset=0, limit=100))["view"]
            return {r["request"]:r for r in view["state"]["leases"]}
        before = page(1797273000)
        self.assertNotIn("issued_time",before[request(0)])
        self.assertNotIn("deadline_time",before[request(0)])
        rows[0]["deadline"] = 1797279594
        rows.reverse()
        after = page(1797389000)
        self.assertEqual(list(before), [request(2), request(1), request(0)])
        self.assertEqual(list(after), [request(2), request(0), request(1)])
        self.assertEqual(after[request(1)],before[request(1)])
        self.assertEqual(after[request(2)],before[request(2)])
        for n,deadline in enumerate((1797279594,1797275994,1797283194)):
            lease = after[request(n)]
            self.assertEqual((lease["issued_time"],lease["deadline_time"]), (deadline-3600,deadline))

    def test_table_and_details_keep_signed_hour_in_both_source_orders(self):
        def row(n, signed=False, pending=False):
            lease = dict(request=request(n),miner_script=OWNER,start="10",end="20",report_root="ca"*32)
            if pending:
                lease.update(source="gateway_pending",ticket_in_block=True,state="submitted_pending_audits")
            else:
                lease.update(state="audits_passed",settlement_height=440)
            if signed:
                lease.update(issued_time=1797275994,deadline_time=1797279594,issued_time_source="issuer_wall",
                             deadline_clock="issuer_time",compute_deadline_source="issuer_hour")
            return lease
        def view(signed, advanced=False):
            rows = [row(0,signed,True),row(1,signed),row(2)]
            if signed:
                rows[1:] = reversed(rows[1:])
            audit = dict(request_id=request(0),audited=False,
                         jobs=[dict(slot=0,issued=439,state="committed" if advanced else "assigned")])
            return dict(state=dict(leases=rows,active_lease_count=3),audits=[audit])
        cases = [dict(mode="dates",views=[view(first),view(not first)]) for first in (False,True)]
        cases.append(dict(mode="dates",views=[view(True),view(False,True)]))
        for field,value in (("miner_script","0014"+"38"*20),("report_root","82"*32),("deadline_time",1797279595)):
            rival = view(True)
            rival["state"]["leases"][0][field] = value
            cases.append(dict(mode="dates",views=[view(False),rival]))
        results = probe(cases)
        self.assertEqual(len(results),len(cases))
        for result in results[:3]:
            self.assertEqual(set(result),{request(i) for i in range(3)})
            unknown = result[request(2)]
            self.assertEqual((unknown["hour"],unknown["expiry"],unknown["detail"]),(0,"Settled","Settled"))
            for n in (1,0):
                r = result[request(n)]
                self.assertEqual((r.get("issued"),r["hour"]), (1797275994,1797279594))
                self.assertEqual(r["detail"],r["expiry"])
        self.assertEqual(results[0],results[1])
        self.assertEqual(results[2][request(0)]["committed"],1)
        for result in results[3:]:
            unknown = result[request(0)]
            self.assertEqual((unknown.get("issued"),unknown["hour"]),(None,0))
