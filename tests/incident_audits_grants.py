"""Private stores and real self-reservations in front of the audit dialogue."""
from dataclasses import replace
from incident_audits_dialogue import Dialogue, OpeningKind, f, report, subject
import test_expired_self_reports as exp


class Grants(Dialogue):
    def gateway(self, actor):
        if actor not in self.pins:
            self.peer(actor)
        g = exp.Gateway(self.pins[actor], lambda: exp.ISSUE)
        g.signer.script = actor
        return g

    def stage(self, g, assigned):
        row = replace(report(assigned.range+1, request=assigned.request, owner=assigned.owner),
                      assigned_ticket=assigned.lease_wire())
        payload = dict(anchor=exp.ANCHOR, actor_script=assigned.owner, round=0, head_hash=g.tip,
                       count_root=row.count_root, scientific_root=row.scientific_root,
                       assigned_ticket=assigned.lease_wire(), signature=exp.sign(assigned.owner, row.challenge(g.tip)))
        self.assertTrue(g.gold_settlement.stage_report(payload)['report_staged'])
        return row, payload

    def assigned(self, g, number):
        g.window = [number]
        piece = g.service.reserve(exp.ISSUE)
        self.assertEqual(piece.owner, g.signer.script)
        self.assertEqual(piece.request, exp.lane_request(g.genesis, exp.ANCHOR, number))
        self.assertEqual(piece.deadline, exp.ISSUE + exp.HOUR)
        return self.stage(g, piece)[0]

    def settle_alone(self, provider, h):
        self.a = self.peer(provider)
        g = self.gateway(provider)
        self.core.chain[h-1] = g.tip
        self.core.move(h-1)
        r = self.assigned(g, h-1)
        self.core.include(r, h)
        self.start([r], h+1)
        self.finish({r.request}, peer=self.a)
