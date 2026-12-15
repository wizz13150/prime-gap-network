"""An empty issuer challenge table does not supply or move E on the public chain."""
from contextlib import closing
import sqlite3
from incident_audits_grants import Grants, exp, f
from chain_gold_claims import ChainGoldClaims
from early_gold_challenges import ChallengeStore
from planned_work_gateway import PlannedWorkGateway
from gold_gateway_server import GoldGatewayServer


class SignedHour(Grants):
    def test_unavailable_then_signed_hour_and_empty_challenges(self):
        gateway = self.gateway(f.OWNER)
        ChallengeStore(self.pins[f.OWNER])
        db = self.enterContext(closing(sqlite3.connect(self.pins[f.OWNER])))
        piece = exp.reservation(1008, f.OWNER)
        row, _ = self.stage(gateway, piece)
        lease = dict(request=piece.request, miner_script=piece.owner, audit_deadline=None)
        view = dict(state=dict(leases=[lease]))
        work = object.__new__(PlannedWorkGateway)
        work.genesis, work.ticket_assignments = gateway.genesis, gateway.ticket_assignments
        work.early_audit_challenges = None
        work._ready_head = lambda expected, operation: gateway._head()
        work.gold_plan_at = lambda head: (dict(anchor=exp.ANCHOR), None)
        heads = ["11"*32, "22"*32]
        script = row.claim(exp.sign(row.owner, row.challenge(gateway.tip)))

        def rpc(method, args):
            if method == 'getblockhash':
                return heads[args[0]-1]
            if method == 'getblock':
                h = heads.index(args[0])+1
                content = script if h == 2 else "6a0474657374"
                return dict(hash=args[0], height=h, previousblockhash=heads[h-2] if h>1 else work.genesis,
                            tx=[dict(vout=[dict(scriptPubKey=dict(hex=content))])])
            self.assertEqual(method, 'getpgngoldauditdraw')
            return dict(claim_block=heads[1], request_id=piece.request, owner=piece.owner,
                        report_id=row.identity[::-1].hex(), audited=False)

        work._chain_claims = ChainGoldClaims(rpc)
        for h in (1, 2):
            work._chain_claims.pending(dict(head_hash=heads[h-1], head_height=h))
            work._add_claim_signed_hours(view)
            if h == 1:
                self.assertNotIn("deadline_time", lease)
        self.assertEqual((lease["issued_time"], lease["deadline_time"]), (exp.ISSUE, exp.ISSUE + 3600))
        server = object.__new__(GoldGatewayServer)
        server.gateway, server.audit_deadline_poll_seconds = work, 2
        waits = []

        class Stop:
            def wait(self, delay):
                waits.append(delay)
                return len(waits) > 3

        with self.assertNoLogs("gold_gateway_server", level="WARNING"):
            server._maintain_audit_deadlines(Stop())
        self.assertEqual(waits, [2]*4)
        self.assertEqual(db.execute("SELECT COUNT(*) FROM challenges").fetchone()[0], 0)
        work._add_claim_signed_hours(view)
        self.assertEqual(lease['deadline_time'], piece.deadline)
        self.assertIsNone(lease['audit_deadline'])
