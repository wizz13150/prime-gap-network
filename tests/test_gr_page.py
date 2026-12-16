"""Independent compatibility check. Synthetic projection only, no Core, network or signing."""
from hashlib import sha256
import unittest
from unittest.mock import patch

import test_gr_ordinary_receipt as probe
from light_work_client import WorkServiceUnavailable


def native_tag(name, data):
    # hash.cpp:85-91 and hash.h:115-119, raw uint256 order.
    tag = sha256(name.encode("ascii")).digest()
    return sha256(sha256(tag + tag + data).digest()).digest()


def native_key(chain, request, holder):
    raw = bytes.fromhex(holder)
    assert 0 < len(raw) < 253
    script = bytes([len(raw)]) + raw
    subject = native_tag("PGN/GOLD/TICKET-AUDIT/1",bytes.fromhex(request)[::-1] + script)
    return native_tag("PGN/GOLD/CERTIFIED-BATCH-REPORT/1",bytes.fromhex(chain)[::-1] + subject)[::-1].hex()


class Review(unittest.TestCase):
    def setUp(self):
        x = self.x = probe.OrdinarySettlement()
        self.addCleanup(x.doCleanups)
        x.prepare()
        self.request=x.flow.request
        self.assertEqual(native_key(probe.m.exp.CHAIN, self.request, x.flow.report.owner), x.key)
        original=x.rpc
        self.policy="ordinary"
        self.refusal=0
        self.responses=[]
        def rpc(method,args):
            if method == 'getpgnscientificwork' and self.policy == "two-gold":
                # First Gold paid. The quote for a second candidate initially fails.
                x.ready=args[5]["gap"]=="1302" or self.recovered
            view=original(method,args)
            if method!="getpgnauditactivity":
                return view
            view["scope"]="global_counts_with_bounded_public_job_rows"
            view["state"]["median_time_past"]=2000000000
            view["truncated"]=True
            view["totals"]=dict(active_reports=0,active_jobs=0,recent_reports=83,passed_audits_since_height=166,
                                selected_active_reports=0,selected_recent_reports=63)
            row=view["audits"][0]
            row.update(start="150338250000000000000",end="150338500000000000000",
                       jobs=[dict(slot=i,state="passed",passed_height=x.report["height"]) for i in range(2)])
            if self.policy=="two-gold":
                direct={k:v for k,v in row.items() if k not in ("report_kind","ticket_request")}
                direct["request_id"]=self.request
                view["audits"].append(direct)
                view["absent_watched_requests"]=[]
            if self.policy=="unrelated":
                view["audits"][0]["certified_owner"]="0014"+"de"*20
            if self.policy=="wrong-key":
                row["request_id"]=native_key(probe.m.exp.CHAIN, self.request, "0014"+"be"*20)
            if self.policy=="omitted":
                view["audits"]=[]
            if self.policy=="bad-extra":
                view["audits"].append({"audited":True})
            if self.policy=="bad-id":
                view["audits"].append(dict(request_id="0"*64,audited=True))
            if self.policy=="duplicate":
                view["audits"].append(dict(row))
            # Unrelated selected rows do not displace watched identities.
            while len(view["audits"])<64:
                i=len(view["audits"])+1000
                view["audits"].append(dict(request_id=f"{i:064x}",audited=True,jobs=row["jobs"],start=row["start"],end=row["end"]))
            return view
        self.recovered=False
        x.f.g._call = probe.light_gateway.LightGateway(probe.SimpleNamespace(call=rpc),probe.m.exp.CHAIN)._call
        x.api._call=x.f.g._call
        original_exchange=x.exchange
        def read(endpoint,method,route,schema,payload):
            if route=="/v1/audit-activity" and self.refusal:
                self.responses.append(self.refusal)
                wire=probe.wire
                with patch.object(wire.client,"HTTPSConnection",wire.connection_answering(wire.Reply(
                    self.refusal,dict(schema="PGN_LIGHT_ERROR_V1",error="forbidden")))), \
                    patch.object(wire.client,"certificate_key_pin",lambda ignored:endpoint[2]):
                    return wire.client.LightWorkClient._exchange_at(x.client,endpoint,method,route,schema,payload)
            return original_exchange(endpoint,method,route,schema,payload)
        x.client._exchange_at=read

    def test_truncated_page_explicit_absence(self):
        self.assertIsNone(self.x.attempt())
        self.assertIsNone(self.x.attempt())
        self.assertEqual(self.x.codes,[503])
        self.assertEqual(self.x.probes,[self.x.parent])
        self.x.remain_open()

    def test_direct_and_ordinary_first_claimed_second_recovers_same_head(self):
        self.policy="two-gold"
        with self.assertRaises(WorkServiceUnavailable):
            self.x.attempt()
        self.recovered=True
        self.assertIsNone(self.x.attempt())
        self.assertEqual([q["gap"] for q in self.x.quotes],["1302","1294","1302","1294"])
        self.assertEqual(self.x.codes,[200,503,200,200])
        self.x.remain_open()

    def test_unrelated_or_missing_receipt(self):
        for state in ("unrelated","wrong-key","omitted","duplicate"):
            self.policy=state
            self.x.api._confirmed_audit_cache.clear()
            for _ in range(2):
                with self.assertRaises(WorkServiceUnavailable):
                    self.x.attempt()
        self.assertEqual(self.x.codes,[503]*8)
        self.x.remain_open()

    def test_authorization_and_capability_failure(self):
        for code in (403,404):
            self.refusal=code
            for _ in range(2):
                with self.assertRaises(WorkServiceUnavailable):
                    self.x.attempt()
        self.assertEqual(self.responses,[403,403,404,404])
        self.assertEqual(self.x.codes,[503]*4)
        self.x.remain_open()

    def test_reject_incomplete_secondary_row(self):
        # This malformed additional row cannot come from the inspected Core RPC writer.
        for mode in ("bad-extra","bad-id"):
            self.policy=mode
            self.x.api._confirmed_audit_cache.clear()
            with self.subTest(mode=mode), self.assertRaises(WorkServiceUnavailable):
                self.x.attempt()


if __name__=="__main__":
    unittest.main(verbosity=2)
