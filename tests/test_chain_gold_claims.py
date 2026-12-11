"""Tab 02 lists the Golds claimed in the chain and not yet audited (9 Dec 2026: 3 rows for 80 Gold blocks)."""
from pathlib import Path
import sys
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / "src/engine/gold"), str(ROOT / "src/engine/runtime_host"), str(ROOT / "src/protocol")]

from chain_gold_claims import ChainGoldClaims, claimed_deadline, claimed_range  # noqa: E402
from self_reservations import SelfReservation  # noqa: E402
from gold_audit_proof import GoldReport  # noqa: E402
from horizon_core_rpc import CoreRpcError  # noqa: E402

CHAIN = "11" * 32
OWNER = "0014" + "ab" * 20


def claim_block(number, request):
    report = GoldReport(CHAIN, request, number, 0, OWNER, "22" * 32, "33" * 32, "44" * 40)
    script = report.claim("MEUCIQ" + "A" * 90)
    return {"tx": [{"vout": [{"scriptPubKey": {"hex": "6a0474657374"}}, {"scriptPubKey": {"hex": script}},
                             {"scriptPubKey": {"hex": "0014" + "cd" * 20}}]}]}


class FakeCore:
    def __init__(self):
        self.blocks = []      # (hash, block)
        self.audited = set()
        self.reads = 0
        self.draws = []

    def add(self, number):
        request = "%064x" % (len(self.blocks) + 1000)
        self.blocks.append(("%064x" % (len(self.blocks) + 1), claim_block(number, request), number, request))

    def call(self, method, args):
        if method == "getblockhash":
            return self.blocks[args[0] - 1][0]
        if method == "getblock":
            self.reads += 1
            return next(block for h, block, _, _ in self.blocks if h == args[0])
        if method == "getpgngoldauditdraw":
            self.draws.append(args[0])
            for h, _, number, request in self.blocks:
                if number == args[0]:
                    return dict(claim_block=h, request_id=request, audited=request in self.audited)
            raise CoreRpcError(-25, "The range has no Gold claim on this branch")
        raise AssertionError(method)


class ChainGoldClaimsTest(unittest.TestCase):
    def test_claimed_range_reads_the_coinbase(self):
        self.assertEqual(claimed_range(claim_block(226, "55" * 32)), 226)
        self.assertIsNone(claimed_range({"tx": [{"vout": [{"scriptPubKey": {"hex": "6a0474657374"}}]}]}))
        self.assertIsNone(claimed_range({}))

    def test_claim_lease_gives_the_ticket_hour(self):
        # Alex, 10 Dec 2026: every node shows E = issue + 1 h, read from the claim the chain carries.
        request = "56" * 32
        lease = SelfReservation(CHAIN, OWNER, 226, request, 1797000000, "77" * 16, "MEUCIQ" + "A" * 90)
        report = GoldReport(CHAIN, request, 226, 0, OWNER, "22" * 32, "33" * 32,
                            assigned_ticket=lease.lease_wire())
        block = {"tx": [{"vout": [{"scriptPubKey": {"hex": report.claim("MEUCIQ" + "A" * 90)}}]}]}
        self.assertEqual(claimed_range(block), 226)
        self.assertEqual(claimed_deadline(block), 1797000000)
        self.assertIsNone(claimed_deadline(claim_block(226, request)))  # a lease that is not one: no hour
        truncated = dict(block)
        truncated["tx"] = [{"vout": [{"scriptPubKey": {"hex": report.claim("MEUCIQ" + "A" * 90)[:-20]}}]}]
        self.assertIsNone(claimed_deadline(truncated))

    def test_every_claim_until_its_audit_newest_first(self):
        core = FakeCore()
        for number in (5, 9, 7):
            core.add(number)
        claims = ChainGoldClaims(core.call)
        rows = claims.pending(dict(head_hash="a", head_height=3))
        self.assertEqual([row["range"] for row in rows], [7, 9, 5])
        core.audited.add(core.blocks[1][3])
        core.add(11)
        rows = claims.pending(dict(head_hash="b", head_height=4))
        self.assertEqual([row["range"] for row in rows], [11, 7, 5], "an audited Gold leaves the list")
        self.assertEqual(core.reads, 4, "each block is read once")
        core.draws.clear()
        core.add(13)
        claims.pending(dict(head_hash="d", head_height=5))
        self.assertEqual(sorted(core.draws), [5, 7, 11, 13], "an audited Gold's draw is not read again")
        self.assertEqual([row["range"] for row in claims.pending(dict(head_hash="b", head_height=4),
                                                                exclude={core.blocks[0][3]})], [11, 7])

    def test_reorganisation_rereads_the_changed_blocks(self):
        core = FakeCore()
        for number in (5, 9):
            core.add(number)
        claims = ChainGoldClaims(core.call)
        claims.pending(dict(head_hash="a", head_height=2))
        core.blocks[1] = ("%064x" % 99, claim_block(13, "77" * 32), 13, "77" * 32)
        rows = claims.pending(dict(head_hash="c", head_height=2))
        self.assertEqual([row["range"] for row in rows], [13, 5])


    def test_each_report_is_dated_by_its_own_gold_block(self):
        """Golds settled together all showed the time of their settlement block (Alex, 9 Dec 2026, 20 h 45)."""
        import planned_work_gateway
        claims = ChainGoldClaims(lambda *a: None)
        claims._blocks = [(1, "h1", None), (2, "h2", 0), (3, "h3", 9), (4, "h4", 29)]
        self.assertEqual(claims.gold_blocks(), {"1": (2, "h2"), "10": (3, "h3"), "30": (4, "h4")})
        gateway = planned_work_gateway.PlannedWorkGateway.__new__(planned_work_gateway.PlannedWorkGateway)
        gateway._chain_claims = claims
        leases = [dict(request=r, ticket_number=n) for r, n in (("a", "1"), ("b", "10"), ("c", "30"), ("d", "77"))]
        view = dict(state=dict(height=4, leases=leases),
                    reports=[dict(request_id=r, commitment_height=4, commitment_block="h4") for r in "abcd"])
        gateway._place_reports_on_gold_blocks(view)
        self.assertEqual([(r["commitment_height"], r["commitment_block"]) for r in view["reports"]],
                         [(2, "h2"), (3, "h3"), (4, "h4"), (4, "h4")])

if __name__ == "__main__":
    unittest.main()
