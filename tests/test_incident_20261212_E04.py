"""Ticket 258. Two Gold facts and one two-slot settlement.

Projection uses the three original coinbases, compacted to three consecutive
reads within the first reward era. Only H80 and H91 concern this winner.
The native 'already claimed' answer on replay is simulated from the prefix.
Neither consensus, primality, signing nor weekly audit payroll is exercised.
"""
from hashlib import sha256
import unittest
from unittest.mock import Mock

from chain_gold_claims import claimed_range
from gold_audit_proof import GoldReport
import horizon_gold_candidates as tree
import horizon_range_awards as awards
from incident_gold_d11 import BLOCKS, DATA, GENESIS, HEADERS, REPORTS, double, request, stamp
from planned_gold_settlement import PlannedGoldSettlement
from planned_work_gateway import PlannedWorkGateway
from relay_gold import GoldKind, STALE
from ticket_intent import _id, _tagged_hash


PROOF = b"PGNPROOF-UNAPPROVED-1"
AMOUNT = 171 * awards.COIN_SCALE
ROW = REPORTS[258]
KEY = request(258)


def decode(h, tx):
    """Split the witness and check the transaction and audit commitments."""
    reader = awards.Reader(tx)
    version = reader.take(4)
    reader.domain(b"\x00\x01")
    start = reader.at
    reader.domain(b"\x01")
    reader.take(36)
    reader.field(10000)
    reader.take(4)
    for _ in range(reader.count()):
        reader.take(8)
        reader.field(len(tx))
    body = tx[start:reader.at]
    fields = reader.count()
    reserved = reader.field(32)
    witness = [reserved.hex()]
    if fields == 2:
        offset = reader.at
        witness.append(reader.field(len(tx)).hex())
        tag = sha256(b"PGN/GOLD/AUDIT-WITNESS/1").digest()
        if double(tag + tag + tx[offset:reader.at]) != reserved:
            raise ValueError("Audit commitment differs")
    txid = double(version + body + reader.take(4))
    reader.end()
    if txid != HEADERS[h][36:68]:
        raise ValueError("Wrong transaction root")
    outputs = awards.coinbase_outputs(tx)
    if bytes.fromhex("6a24aa21a9ed")+double(bytes(32)+reserved) not in [s for _,s in outputs]:
        raise ValueError("Witness commitment differs")
    row = dict(txid=txid[::-1].hex(), vin=[dict(txinwitness=witness)],
               vout=[dict(scriptPubKey=dict(hex=s.hex())) for _,s in outputs])
    return dict(height=h, hash=BLOCKS[h], time=stamp(h), confirmations=92-h, tx=[row])


def gold_receipts(block):
    """Read each occurrence before the production dictionary indexes by identity."""
    witness = block["tx"][0]["vin"][0]["txinwitness"]
    if len(witness) == 1:
        return []
    payload = bytes.fromhex(witness[1])
    batch = b"PGN-EARLY-BATCH-1"
    if payload.startswith(batch):
        body = awards.Reader(payload[len(batch):])
        entries = [body.field(len(payload)) for _ in range(body.count())]
        body.end()
    else:
        entries = [payload]
    return [w for w in entries if w.startswith(b"PGN-EARLY-COUNT-1"+_id(KEY))]


class Prefix:
    genesis = GENESIS
    archive_free_gold = True
    _accepted_report_witnesses = PlannedWorkGateway._accepted_report_witnesses

    def __init__(self, height):
        self.height = height
        self.heights = [h for h in (80,90,91) if h <= height]
        self.transactions = {BLOCKS[h]:DATA["coinbases"][str(h)] for h in self.heights}
        self.blocks = {BLOCKS[h]:decode(h,bytes.fromhex(self.transactions[BLOCKS[h]])) for h in self.heights}
        self.gold_settlement = PlannedGoldSettlement.__new__(PlannedGoldSettlement)
        self.gold_settlement.gateway = self
        self.gold_settlement.database = ":memory:"
        self.seen = []

    def _head(self):
        return dict(head_hash=BLOCKS[self.height], head_height=self.height, ready=True)

    def _ready_head(self, parent, _):
        if parent != BLOCKS[self.height]:
            raise AssertionError("Wrong head")
        return self._head()

    def call(self, method, params):
        if method == "getblockhash":
            return BLOCKS[self.heights[params[0]-1]]
        if method == "getblock":
            block, level = params
            if (block,level) == (GENESIS,2):
                return {"tx":[{"hex":DATA["genesis_tx"]}]}
            row = self.blocks[block]
            if level == 2:
                return row
            if level == 1:
                return {**row,"tx":[row["tx"][0]["txid"]]}
        if method == "getrawtransaction":
            txid, verbose, block = params
            if verbose is False and txid == self.blocks[block]["tx"][0]["txid"]:
                return self.transactions[block]
        if method == "getpgnscientificwork":
            req, root, _, _, _, candidate = params
            if (req,root) != (KEY,ROW["scientific_root"]):
                raise AssertionError("Wrong report")
            lower, gap = int(candidate["lower_prime"]), int(candidate["gap"])
            match, = [h for h in self.heights if awards.gold_gap(self.proof(h)) == (lower,gap)]
            self.seen.append(match)
            return dict(schema="PGN_NATIVE_SCIENTIFIC_WORK1", parent=BLOCKS[self.height],
                        genesis=GENESIS, request_id=req, report_root=root, gold_candidate=candidate,
                        height=self.height+1, accepted=False, claimed_gold_block=BLOCKS[match])
        raise AssertionError(method)

    _call = call

    def proof(self,h):
        outputs = awards.coinbase_outputs(bytes.fromhex(self.transactions[BLOCKS[h]]))
        return awards.tagged(outputs, PROOF)

    def projection(self):
        rows, _, pending = awards.read_awards(self, {}, len(self.heights))
        if pending or len(rows) != len(self.heights):
            raise AssertionError("Missing or additional awards")
        return dict(zip(self.heights, rows, strict=True))


class TwoGolds(unittest.TestCase):
    def member(self, proof):
        lower,gap = awards.gold_gap(proof)
        reader = awards.Reader(proof)
        reader.domain(b"PGN/SCIENCE-BLOCK/2\0"+_id(KEY)+bytes.fromhex(ROW["scientific_root"]))
        reader.field(10000)
        legacy = reader.take(32).hex()
        count = int.from_bytes(reader.take(8),"little")
        position = int.from_bytes(reader.take(8),"little")
        self.assertEqual(count,499)
        self.assertLess(position,count)
        siblings = [reader.take(32) for _ in range(reader.count())]
        path, offset, width = [], position, count
        while width > 1:
            middle = 1 << ((width-1).bit_length()-1)
            path.append(offset >= middle)
            if path[-1]:
                width -= middle
                offset -= middle
            else:
                width = middle
        node = tree._candidate_leaf(lower,gap)
        for sibling,right in zip(siblings,reversed(path),strict=True):
            node = tree._parent(sibling,node) if right else tree._parent(node,sibling)
        start = 150_000_000_000_000_000_000+257*awards.RANGE_SIZE
        self.assertTrue(start <= lower < start+awards.RANGE_SIZE)
        body = dict(ticket_id=_id(_tagged_hash("PGN/TICKET-LANE-TICKET/1",_id(KEY))).hex(),
                    start=start, end=start+awards.RANGE_SIZE)
        root = tree._membership_root(body,count,node)
        self.assertEqual(tree.combined_scientific_root(legacy,root), ROW["scientific_root"])
        return lower,gap,position

    def test_two_payments_one_receipt_replay_first(self):
        for h in range(81,92):
            self.assertEqual(HEADERS[h][4:36][::-1].hex(), BLOCKS[h-1])
        archive = Prefix(91)
        rows = archive.projection()
        owner = rows[80][1]
        claim = GoldReport(GENESIS, KEY, 257, 0, owner, ROW["count_root"], ROW["scientific_root"])
        expected = (KEY,owner,claim.identity[::-1].hex())
        outputs = awards.coinbase_outputs(bytes.fromhex(archive.transactions[BLOCKS[80]]))
        wire = awards.Reader(awards.tagged(outputs, b"PGN-GOLD-CLAIM-2"))
        wire.domain(_id(KEY)+(257).to_bytes(8,"little")+bytes(4))
        self.assertEqual(wire.field(10000).hex(), owner)
        self.assertEqual(wire.take(64).hex(), ROW["count_root"]+ROW["scientific_root"])
        self.assertEqual([h for h in rows if claimed_range(archive.blocks[BLOCKS[h]]) == 257], [80])
        self.assertIsNone(claimed_range(archive.blocks[BLOCKS[91]]))
        receipts = []
        for h in rows:
            decoded = archive._accepted_report_witnesses(BLOCKS[h])
            self.assertEqual(gold_receipts(archive.blocks[BLOCKS[h]]),
                             [decoded[expected]] if h==90 else [])
            receipts.extend((h,key) for key in decoded if key[0] == KEY)
        self.assertEqual(receipts, [(90,expected)])
        self.assertEqual((ROW["placed"], ROW["paid"], ROW["audited"]), (80,90,True))
        self.assertEqual([(j["slot"],j["issued"],j["state"],j["passed_height"]) for j in ROW["jobs"]],
                         [(0,82,"passed",90),(1,82,"passed",90)])
        candidates = {}
        facts = set()
        for h,gap,index in ((80,1342,279),(91,1324,334)):
            lower,actual,pos = self.member(archive.proof(h))
            self.assertEqual((actual,pos), (gap,index))
            self.assertEqual(rows[h], (awards.utc_date(stamp(h)),owner,awards.GOLD,AMOUNT,gap,lower))
            outputs = awards.coinbase_outputs(bytes.fromhex(archive.transactions[BLOCKS[h]]))
            self.assertEqual([(value,s.hex()) for value,s in outputs if value], [(AMOUNT,owner)])
            candidates[h] = dict(lower_prime=str(lower), gap=str(gap))
            facts.add(awards.gap_identity(lower,gap))
        self.assertEqual(len(facts),2)
        self.assertNotEqual(archive.proof(90)[20:52],_id(KEY))
        for height,order in ((90,[80]), (91,[80,91,80])):
            gateway = Prefix(height)
            kind = GoldKind(gateway)
            for h in order:
                encoded = kind.encode(dict(head_hash=BLOCKS[height], request_id=KEY,
                                           commitment=ROW["scientific_root"], scientific_root=ROW["scientific_root"],
                                           gold_candidate=candidates[h]))
                self.assertIs(kind.verify(encoded), STALE)
            self.assertEqual(gateway.seen,order)
            self.assertEqual(gateway.projection(), {h:r for h,r in rows.items() if h<=height})

    def test_less_than_171_is_rejected(self):
        archive = Prefix(91)
        tx = bytes.fromhex(archive.transactions[BLOCKS[91]])
        original = AMOUNT.to_bytes(8,"little")
        self.assertEqual(tx.count(original),1)
        archive.transactions[BLOCKS[91]] = tx.replace(original,(AMOUNT-1).to_bytes(8,"little")).hex()
        with self.assertRaisesRegex(ValueError,"pays less"):
            archive.projection()

    def test_one_missing_slot_cannot_validate_the_report(self):
        # Model a single-row getpgnworkview page. The two jobs and owner come
        # from D11. All other RPC fields describe the synthetic page.
        archive = Prefix(90)
        owner = archive.projection()[80][1]
        start = 150_000_000_000_000_000_000+257*awards.RANGE_SIZE
        lease = dict(request=KEY, start=str(start), end=str(start+awards.RANGE_SIZE))
        page = dict(state=dict(bestblockhash=BLOCKS[90], height=90, leases=[lease]),
                    reports=[dict(request_id=KEY, miner_script=owner, ticket="258", height=90,
                                  state="audits_passed", scientific_accepted=True)])
        rpc = Mock()
        for slots, valid in ((2,True), (1,False)):
            audit = dict(request_id=KEY, audited=ROW["audited"], jobs=ROW["jobs"][:slots])
            rpc.call.return_value = dict(page, audits=[audit])
            reports, tip, height = awards.read_reports(rpc)
            rpc.call.assert_called_with("getpgnworkview", ["tickets",0,100])
            self.assertEqual((list(reports), tip, height), ([KEY], BLOCKS[90], 90))
            self.assertIs(reports[KEY]["validated"], valid)
