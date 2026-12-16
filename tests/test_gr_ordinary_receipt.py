"""GR. An ordinary batch audit and an audited Gold use distinct ledger keys."""
from threading import Lock
from types import SimpleNamespace
import unittest
from unittest.mock import patch

import test_gr_initial_recovery as startup
import test_gold_production_cycle as m
import test_audit_offer_refused as wire
import light_gateway
import light_ticket_cycle as cycle
import loopback_http
from light_work_client import WorkServiceUnavailable
from planned_work_gateway import PlannedWorkGateway
from ticket_intent import _id, _script, _tagged_hash


class OrdinarySettlement(unittest.TestCase):
    def prepare(self, ticket=1354, *, expired=True):
        x = self.flow = startup.FirstClaim()
        self.addCleanup(x.doCleanups)
        f, p = x.interrupt(ticket)
        core = self.core = x.flow.core
        if expired:
            f.now += m.exp.HOUR + 1
        self.f, self.p = f, p
        r = x.report
        subject = _tagged_hash("PGN/GOLD/TICKET-AUDIT/1", _id(r.request) + _script(r.owner))
        key = self.key = _tagged_hash("PGN/GOLD/CERTIFIED-BATCH-REPORT/1", _id(m.exp.CHAIN) + _id(subject))
        height = 443 if ticket == 1354 else 444
        core.blocks.extend(f"{i:064x}" for i in range(442, height + 1))
        parent = self.parent = f.g.tip = core.blocks[-1]
        p.client.gold_followup_head = parent
        self.report = dict(request_id=key, ticket_request=r.request, miner_script=r.owner, gold=False,
                           report_root=r.identity[::-1].hex(), block=parent, height=height,
                           commitment_height=height, commitment_block=parent, challenge_anchor=core.blocks[2])
        self.audit = dict(request_id=key, ticket_request=r.request, report_kind="ticket", audited=True,
                          certified_owner=r.owner, details_root=r.scientific_root, settlement_block=parent,
                          certified_report=self.report["report_root"], challenge_anchor=core.blocks[2])
        self.mode = "ordinary"
        self.quotes, self.probes, self.codes = [], [], []
        self.ready = False
        gateway = light_gateway.LightGateway(SimpleNamespace(call=self.rpc), m.exp.CHAIN)
        f.g._call = gateway._call
        self.api = SimpleNamespace(archive_free_gold=True, genesis=m.exp.CHAIN, _ready_head=f.g._ready_head,
                                   _call=gateway._call, _confirmed_audit_refresh=Lock(), _confirmed_audit_cache={},
                                   _live_audit_sample=lambda head: ([], 0))
        c = self.client = wire.client.LightWorkClient("https://offline.invalid", m.exp.CHAIN, "1" * 64)
        c._gold_followup_heads[c.preferred_gateway] = parent
        c._exchange_at = self.exchange
        p.client.planned_gold_work.side_effect = c.planned_gold_work
        p.client.ordinary_ticket_only = getattr(c, "ordinary_ticket_only", None)
        self.assertEqual(x.flow.reader.settled_compact_report(parent, r.request, r.owner)["details_root"],
                         r.scientific_root)
        gaps = [m.GAPS[ticket - 1]]
        if ticket == 1354:
            gaps.append((150338345519901337039, 1294))
        self.rows = [dict(lower_prime=str(lo), gap=gap) for lo, gap in gaps]

    def rpc(self, method, args):
        r, parent = self.flow.report, self.f.g.tip
        state = dict(genesis=m.exp.CHAIN, bestblockhash=parent, height=self.core.height)
        if method == "getpgnworkview" and args[0] == "audits":
            self.assertEqual(args, ["audits", 0, 1, r.request])
            return dict(state=state, reports=[dict(self.report)], audits=[dict(self.audit)])
        if method == "getpgnauditactivity":
            self.assertEqual(args, [self.report["height"], 64, [r.request, self.key]])
            self.probes.append(parent)
            if self.mode == "unavailable":
                raise light_gateway.CoreRpcError(-1, "snapshot unavailable")
            if self.mode == "fork":
                state["bestblockhash"] = "f" * 64
            audit = dict(self.audit)
            if self.mode == "other-owner":
                audit["certified_owner"] = m.exp.BOB
            if self.mode == "other-root":
                audit["details_root"] = "a" * 64
            if self.mode == "other-block":
                audit["settlement_block"] = "b" * 64
            rows = [audit]
            if self.mode in ("direct", "conflict"):
                rows.append(dict(request_id=r.request, audited=True, details_root=r.scientific_root))
            view = dict(schema="PGN_AUDIT_ACTIVITY_V1", state=state, after_height=args[0], rebase=False,
                        audits=rows, absent_watched_requests=[] if self.mode == "direct" else [r.request])
            if self.mode == "missing":
                del view["absent_watched_requests"]
            return view
        if method == "getpgnscientificwork":
            self.assertEqual(args[:5], [r.request, r.scientific_root, None, None, None])
            self.quotes.append(args[5])
            if not self.ready:
                raise light_gateway.CoreRpcError(-25, "Request is not eligible at current parent")
            # A fresh quote can establish a prior Gold claim for each candidate.
            work = self.core.call(method, args)
            return dict(work, claimed_gold_block=parent)
        return self.core.call(method, args)

    def exchange(self, endpoint, method, route, schema, payload):
        self.assertEqual(endpoint, self.client.preferred_gateway)
        self.assertEqual(method, "POST")
        if route == "/v1/planned-gold-work":
            code, response = loopback_http.work_operation_result(self.f.settlement.prepare, payload)
            self.codes.append(int(code))
        else:
            self.assertEqual((route, schema), ("/v1/audit-activity", "PGN_LIGHT_AUDIT_ACTIVITY_V1"))
            self.assertEqual(payload["after_hash"], self.report["block"])
            code, response = loopback_http.work_operation_result(
                lambda data: PlannedWorkGateway.audit_activity(self.api, data), payload)
        with patch.object(wire.client, "HTTPSConnection", wire.connection_answering(wire.Reply(int(code), response))), \
                patch.object(wire.client, "certificate_key_pin", lambda ignored: endpoint[2]):
            return wire.client.LightWorkClient._exchange_at(self.client, endpoint, method, route, schema, payload)

    def attempt(self):
        with patch.object(cycle, "iter_gold_candidates", return_value=self.rows):
            return self.flow.resume()

    def remain_open(self):
        self.assertEqual(self.flow.original, self.flow.journal.read_bytes())
        self.p.client.submit_planned_gold.assert_not_called()
        self.assertEqual(self.p.client.stage_compact_report.call_count, 1)

    def ordinary(self, ticket):
        self.prepare(ticket)
        failures = 0
        for _ in range(2):
            try:
                self.assertIsNone(self.attempt())
            except WorkServiceUnavailable:
                failures += 1
        self.remain_open()
        print(ticket, "quote codes", self.codes, "activity probes", len(self.probes),
              "errors returned", failures, "journal unchanged", flush=True)
        self.assertEqual(self.codes, [503])
        self.assertEqual(self.probes, [self.parent])
        self.assertEqual(failures, 0)
        self.assertEqual(self.quotes[0]["gap"], str(self.rows[0]["gap"]))

    def test_1354_ordinary(self):
        self.ordinary(1354)

    def test_1479_ordinary(self):
        self.ordinary(1479)

    def test_a_positive_direct_key_or_incomplete_evidence_never_quiets_the_journal(self):
        self.prepare()
        for mode in ("direct", "missing", "conflict", "fork", "other-owner", "other-root", "other-block",
                     "unavailable"):
            with self.subTest(mode=mode):
                self.mode = mode
                self.api._confirmed_audit_cache.clear()
                before = len(self.quotes)
                for _ in range(2):
                    with self.assertRaises(WorkServiceUnavailable):
                        self.attempt()
                self.assertEqual(len(self.quotes), before + 2)
        self.ready = True
        self.assertIsNone(self.attempt())
        self.assertEqual(self.codes[-2:], [200, 200])
        self.assertEqual([q["gap"] for q in self.quotes[-2:]], ["1302", "1294"])
        self.remain_open()

    def test_changed_parent_same_height_rechecks_both_candidates(self):
        self.ordinary(1354)
        head = self.f.g.tip = self.core.blocks[-1] = "e" * 64
        self.report.update(block=head, commitment_block=head)
        self.audit["settlement_block"] = head
        self.p.client.gold_followup_head = head
        self.client._gold_followup_heads[self.client.preferred_gateway] = head
        self.ready = True
        self.assertIsNone(self.attempt())
        self.assertEqual(self.codes, [503, 200, 200])
        self.remain_open()

    def test_removed_settlement_after_expiry_does_not_extend_e(self):
        self.ordinary(1479)
        del self.core.blocks[2:]
        self.f.g.tip = self.core.blocks[-1]
        self.p.client.gold_followup_head = self.f.g.tip
        self.f.g._call = self.core.call
        self.p.client.planned_gold_work.reset_mock()
        self.p.client.planned_gold_work.side_effect = self.flow.flow.quote
        self.assertIsNone(self.flow.resume())
        self.p.client.planned_gold_work.assert_not_called()
        self.remain_open()

    def test_transport_timeout_has_no_ordinary_receipt_semantics(self):
        self.prepare()
        self.p.client.planned_gold_work.side_effect = WorkServiceUnavailable("worker unavailable")
        for _ in range(2):
            with self.assertRaises(WorkServiceUnavailable):
                self.attempt()
        self.assertEqual(self.p.client.planned_gold_work.call_count, 2)
        self.assertEqual(self.probes, [])
        self.remain_open()

    def test_removed_settlement_before_e_permits_a_first_gold_again(self):
        self.prepare(expired=False)
        self.assertIsNone(self.attempt())
        self.assertEqual(self.codes, [503])
        del self.core.blocks[2:]
        self.f.g.tip = self.core.blocks[-1]
        self.p.client.gold_followup_head = self.f.g.tip
        self.f.g._call = self.core.call
        self.p.client.planned_gold_work.side_effect = self.flow.flow.quote
        result = self.flow.resume()
        self.assertTrue(result and result["accepted"])
        self.assertEqual(result["height"], 442)
        self.p.client.submit_planned_gold.assert_called_once()
        self.assertEqual(self.flow.original, self.flow.journal.read_bytes())


if __name__ == "__main__":
    unittest.main()
