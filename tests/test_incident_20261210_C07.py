"""C07. Native ordinary members have separate lease and audit keys.

H503 sample (doublons-h503.json, ticket 1450): two distinct owners and
roots shared the same ticket and request. Both slots passed at H440 and
at H503 respectively. Identities, blocks and signed traffic are synthetic.
"""
from copy import deepcopy
import unittest

from incident_audits_grants import Grants, exp, f, OpeningKind
from incident_audits_dialogue import subject
from incident_ticket_keys import probe
import test_incident_20261214_F02 as live
from test_chain_claims_pages import GENESIS, HEAD


def native_page(members, key=None, *, height=503, head=HEAD, genesis=GENESIS):
    """Match getpgnworkview's native shape, latest settlement first."""
    leases, reports, audits = [], [], []
    for req, audit, owner, root, h in sorted(members, key=lambda x:-x[4]):
        if key and key not in (req,audit):
            continue
        leases.append(dict(request=req,report_root=root,miner_script=owner,gold=False,
                           start="14590", end="14600",ticket_number="1450",state="audits_passed",
                           settlement_height=h))
        reports.append(dict(request_id=audit,ticket_request=req,report_root=root,miner_script=owner,
                            ticket="de"*32,gold=False,scientific_accepted=True,block=f"{h:064x}",
                            height=h,commitment_height=h,commitment_block=f"{h:064x}"))
        audits.append(dict(request_id=audit,ticket_request=req,certified_owner=owner,
                           certified_report=root,audited=True,report_kind="ticket",details_root="ce"*32,
                           jobs=[dict(slot=i,issued=h-1,state="passed",passed_height=h) for i in range(2)]))
        if key:
            break
    state = dict(genesis=genesis,height=height,bestblockhash=head,leases=leases,lease_offset=0,
                 active_lease_count=len(leases),range_origin="100",ticket_width="10",range_limit="100000")
    view = dict(schema="PGN_WORK_VIEW_V1",kind="tickets",state=state,reports=reports,audits=audits,
                offset=0,limit=1 if key else 100)
    if key:
        view["request_id"] = key
    return view


class Member(Grants):
    def test_owner_peer_then_settlement_and_gateway_restart(self):
        g = self.gateway(f.OWNER)
        observer = self.gateway(f.AUDITOR)
        self.core.chain[437] = g.tip
        self.core.move(437)
        r,_ = self.stage(g,exp.reservation(1449,f.OWNER))
        self.core.move(438)
        self.send_batch(self.batch(self.a,[r],438),self.b)
        self.start([r],439)
        self.assertEqual(self.transfer(OpeningKind,self.a,self.b),1)
        def lookup(v,key=None):
            query = dict(kind="tickets",offset=0,limit=1 if key else 100,head_hash=self.core.head)
            if key:
                query["request_id"] = key
            return v.work_view(query)["view"]
        owner = live.PeerPage.view(self,self.a,g)
        peer = live.PeerPage.view(self,self.b,observer)
        pending = lookup(peer)["state"]["leases"][0]
        audit = pending["audit_request"]
        self.assertNotEqual(audit,r.request)
        for v in (owner,peer):
            for key in (audit,r.request):
                view = lookup(v,key)
                lease, = view["state"]["leases"]
                self.assertEqual((lease["request"],lease["audit_request"],lease["ticket_request"]),
                                 (key,audit,r.request))
                self.assertEqual(lease["state"],"submitted_pending_audits")
                self.assertTrue(lease["ticket_in_block"])
                self.assertFalse(view["audits"][0]["audited"])
        self.finish({subject(r,False)})
        self.assertEqual(self.core.height,440)
        self.b.open_audits.step()
        settled = [(r.request,audit,r.owner,r.identity[::-1].hex(),440)]
        def rpc(method,args):
            if method in ("getblockhash", "getblock"):  # the signed hour of a settled ticket (16 Dec 2026)
                return {} if method == "getblock" else f"{args[0]:064x}"
            self.assertEqual(method,"getpgnworkview")
            return native_page(settled,args[-1],height=440,head=self.core.head,genesis=r.chain)
        self.b.open_audits.stop()
        reboot = self.peer(f.AUDITOR)
        fresh = live.PeerPage.view(self,reboot,self.gateway(f.AUDITOR))
        for v in (peer,fresh):
            v._call = rpc
            for key in (None,r.request,audit):
                view = lookup(v,key)
                lease, = view["state"]["leases"]
                check, = view["audits"]
                record, = view["reports"]
                self.assertEqual((lease["request"],record["request_id"],check["request_id"]), (key or audit,)*3)
                self.assertEqual((lease["audit_request"],lease["ticket_request"]), (audit,r.request))
                self.assertEqual((lease["settlement_height"],check["audited"]), (440,True))


class LocalFallback(unittest.TestCase):
    def test_number_page_and_both_exact_keys_after_second_settlement(self):
        req = "aa"*32
        first = req,"bb"*32,f.OWNER,"11"*32,440
        next_row = req,"cc"*32,f.OTHER,"22"*32,503
        members = [first,next_row]
        atlas = dict(genesis=GENESIS,bestblockhash=HEAD,height=503,start="14590",end="14600",
                     details=[dict(request=req,ticket_number="1450")])
        cases = [dict(mode="page",page=native_page(members)),
                 dict(mode="search",page=native_page(members,req),atlas=atlas),
                 dict(mode="direct",page=native_page(members,first[1])),
                 dict(mode="direct",page=native_page(members,next_row[1]))]
        invalid = []
        for field,value in (("certified_owner",f.OWNER),("certified_report",first[3]),
                            ("miner_script",f.OWNER),("report_root",first[3]),
                            ("request_id",first[1]),("ticket_request","ea"*32)):
            case = deepcopy(cases[-1])
            case["page"]["audits"][0][field] = value
            invalid.append(case)
        results = probe(cases+invalid)
        self.assertEqual(len(results),len(cases)+len(invalid))
        self.assertEqual([result["error"] for result in results[:4]], [""]*4)
        expected_rows = ([next_row,first],[next_row],[first],[next_row])
        for case,result,expected in zip(cases,results[:4],expected_rows,strict=True):
            self.assertEqual(len(result["rows"]),len(expected))
            for row,(_,key,owner,root,height) in zip(result["rows"],expected,strict=True):
                lease = row["lease"]
                record, = row["reports"]
                audit, = row["audits"]
                self.assertEqual((lease["request"],record["request_id"],audit["request_id"]),
                                 (req if case["mode"]=="search" else key,)*3)
                self.assertEqual((lease["ticket_request"],lease["audit_request"]),(req,key))
                self.assertEqual((audit["miner_script"],audit["report_root"]),(owner,root))
                self.assertEqual((lease["miner_script"],lease["report_root"],lease["settlement_height"]),
                                 (owner,root,height))
                self.assertTrue(audit["audited"])
        self.assertTrue(results[1]["included"] and results[1]["audited"])
        for result in results[4:]:
            self.assertTrue(result["error"])
