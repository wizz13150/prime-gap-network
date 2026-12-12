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
            height = next(i for i, row in enumerate(self.blocks, 1) if row[0] == args[0])
            return dict(self.blocks[height - 1][1], hash=args[0], height=height,
                        previousblockhash=self.blocks[height - 2][0] if height > 1 else CHAIN)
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
        rows = claims.pending(dict(head_hash=core.blocks[3 - 1][0], head_height=3))
        self.assertEqual([row["range"] for row in rows], [7, 9, 5])
        core.audited.add(core.blocks[1][3])
        core.add(11)
        rows = claims.pending(dict(head_hash=core.blocks[4 - 1][0], head_height=4))
        self.assertEqual([row["range"] for row in rows], [11, 7, 5], "an audited Gold leaves the list")
        self.assertEqual(core.reads, 4, "each block is read once")
        core.draws.clear()
        core.add(13)
        claims.pending(dict(head_hash=core.blocks[5 - 1][0], head_height=5))
        self.assertEqual(sorted(core.draws), [5, 7, 11, 13], "an audited Gold's draw is not read again")
        self.assertEqual([row["range"] for row in claims.pending(dict(head_hash=core.blocks[4 - 1][0], head_height=4),
                                                                exclude={core.blocks[0][3]})], [11, 7])

    def test_interrupted_reorg_cannot_hide_a_receipt_rollback(self):
        core = FakeCore()
        for number in (10, 20, 30):
            core.add(number)
        core.audited.add(core.blocks[0][3])
        failures = []
        def read(method, args):
            if failures and method == "getblockhash" and args == [2]:
                failures.pop()
                raise CoreRpcError(-1, "interrupted branch read")
            return core.call(method, args)
        claims = ChainGoldClaims(read)
        self.assertEqual([x["range"] for x in claims.pending(dict(head_hash=core.blocks[3 - 1][0], head_height=3))], [30, 20])
        core.blocks[-1] = ("ab" * 32, claim_block(40, "ed" * 32), 40, "ed" * 32)
        core.audited.clear()
        failures.append(True)
        head = dict(head_hash=core.blocks[3 - 1][0], head_height=3)
        with self.assertRaises(CoreRpcError):
            claims.pending(head)
        self.assertEqual([x["range"] for x in claims.pending(head)], [40, 20, 10])

    def test_reorg_only_removes_receipt_not_claim(self):
        core = FakeCore()
        for number in (5, 9, 11):
            core.add(number)
        claims = ChainGoldClaims(core.call)
        core.audited.add(core.blocks[0][3])
        self.assertEqual([x["range"] for x in claims.pending(dict(head_hash=core.blocks[3 - 1][0], head_height=3))], [11, 9])
        core.blocks[2] = ("%064x" % 91, claim_block(17, "78" * 32), 17, "78" * 32)
        core.audited.clear()
        rows = claims.pending(dict(head_hash=core.blocks[3 - 1][0], head_height=3))
        self.assertEqual([x["range"] for x in rows], [17, 9, 5])
        self.assertEqual(core.reads, 4)

    def test_transient_draw_failure_is_not_cached_until_next_gold(self):
        core = FakeCore()
        core.add(5)
        calls = []
        def read(method, args):
            if method == "getpgngoldauditdraw" and not calls:
                calls.append(method)
                raise CoreRpcError(-25, "try later")
            return core.call(method, args)
        claims = ChainGoldClaims(read)
        head = dict(head_hash=core.blocks[1 - 1][0], head_height=1)
        self.assertEqual(claims.pending(head), [])
        self.assertEqual([x["range"] for x in claims.pending(head)], [5])

    def test_reorganisation_rereads_the_changed_blocks(self):
        core = FakeCore()
        for number in (5, 9):
            core.add(number)
        claims = ChainGoldClaims(core.call)
        claims.pending(dict(head_hash=core.blocks[2 - 1][0], head_height=2))
        core.blocks[1] = ("%064x" % 99, claim_block(13, "77" * 32), 13, "77" * 32)
        rows = claims.pending(dict(head_hash=core.blocks[2 - 1][0], head_height=2))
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
        # Core binds each claim to the report, not only to its physical ticket.
        claims._page = ("h4", [])
        claims._scopes = {h: ("h%d" % h, r, r*64, OWNER) for h, r in enumerate("abc", 2)}
        for lease in leases:
            lease.update(report_root=lease["request"]*64, miner_script=OWNER)
        def lookup(head="h4", **updates):
            view = dict(state=dict(height=4, bestblockhash=head, leases=leases),
                        reports=[dict(request_id=r, gold=True, report_root=r*64, miner_script=OWNER,
                                      commitment_height=4, commitment_block="h4") for r in "abcd"])
            view["reports"][0].update(updates)
            gateway._place_reports_on_gold_blocks(view)
            return [(r["commitment_height"], r["commitment_block"]) for r in view["reports"]]
        self.assertEqual(lookup(), [(2, "h2"), (3, "h3"), (4, "h4"), (4, "h4")])
        self.assertEqual(lookup("other"), [(4, "h4")] * 4)
        for changes in (dict(ticket_request="a"), dict(miner_script="x"), dict(report_root="x"),
                        dict(gold=False), dict(gold=False, source="gateway_pending")):
            self.assertEqual(lookup(**changes)[0], (4, "h4"))
        claims._scopes[2] = ("old", "a", "a"*64, OWNER)
        self.assertEqual(lookup()[0], (4, "h4"))

    def test_partial_extension_and_return_to_prior_page(self):
        core = FakeCore()
        for number in range(7):
            core.add(number)
        def read(method, args):
            if method == "getblockhash" and args == [7]:
                raise CoreRpcError(-1, "interrupted extension")
            return core.call(method, args)
        claims = ChainGoldClaims(read)
        head = dict(head_hash=core.blocks[4][0], head_height=5)
        first = claims.pending(head)
        with self.assertRaises(CoreRpcError):
            claims.pending(dict(head_hash=core.blocks[6][0], head_height=7))
        self.assertEqual(len(claims._blocks), 6)
        self.assertEqual(claims.pending(head), first)
        self.assertEqual(len(claims._blocks), 5)
        self.assertEqual(claims._blocks[-1][1], head["head_hash"])

if __name__ == "__main__":
    unittest.main()
