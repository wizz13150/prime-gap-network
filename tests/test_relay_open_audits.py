"""Plan 81, step 3, phase 6: the issuer-free audit dialogue carried by the neighbour relay (relay_open_audits.py).

1. An opening is judged by its two signatures and by Core at the beacon; a tampered one is a strike.
2. An answer needs its opening, the author's signatures over the committed counts, and the author drawn at
   this node's head; a dissent is kept aside without a strike, a replay on another Gold is a strike.
3. A receipt is judged by Core from its canonical bytes alone; a settled range is stale.
4. The service opens its own Gold at the beacon, answers when drawn through the engine's audit worker
   (native jobs), qualifies the receipt from two authors, hands it to the next Gold, and drops it once settled.
5. Issuer chains never register these kinds.
"""
from base64 import b64encode
from contextlib import ExitStack, nullcontext
from hashlib import sha256
from pathlib import Path
import json
import sys
import time
import unittest
from unittest import mock

sys.dont_write_bytecode = True
SOURCE = Path(__file__).resolve().parent.parent
sys.path[:0] = [str(SOURCE / "src/engine/gold"), str(SOURCE / "src/engine/runtime_host"), str(SOURCE / "src/protocol")]
import gold_audit_proof  # noqa: E402
import open_gold_audits  # noqa: E402
import relay_open_audits  # noqa: E402
from compact_audit_worker import answer_open_audit  # noqa: E402
from gold_audit_proof import GoldReport  # noqa: E402
from gold_chain_rules import SELF_RESERVATION_RULES, open_audit_seed, rules_for  # noqa: E402
from horizon_core_rpc import CoreRpcError  # noqa: E402
from open_gold_audits import open_audit  # noqa: E402
from relay_open_audits import AnswerKind, OpeningKind, ReceiptKind, OpenAuditService, add_open_audit_kinds  # noqa: E402
from report_commitment import digest  # noqa: E402
from work_relay import STALE  # noqa: E402

CHAIN = "a1" * 32
OLD = "7fb1c946a860bba3202a2ff1624bc13eb957d6221a73b168dd216cd2ccdb870b"
HEAD = "ee" * 32
BEACON = "be" * 32
REQUEST, REQUEST2 = "b2" * 32, "b3" * 32
OWNER = "0014" + "11" * 20
CHALLENGER = "0014" + "12" * 20
AUDITOR = "0014" + "22" * 20
OTHER = "0014" + "33" * 20
OUTSIDER = "0014" + "44" * 20
LEASE = "599d136b00000000160014" + "11" * 20 + "01" * 16 + "47" + "30" * 71 + "e1" * 32 + "07" + "00" * 7
COUNTS = tuple(range(100, 200))
START = 150_000_000_000_030_000_000  # a bench-sized range (2 500 000 integers) where the native engine works
END = START + 2_500_000


def self_rules(genesis):
    return SELF_RESERVATION_RULES if genesis == CHAIN else rules_for(genesis)


def sign(script, message):
    return b64encode(sha256(f"{script}|{message}".encode()).digest()).decode()


def verify(script, signature, message):
    return signature == sign(script, message)


class FakeCountProof:
    count_root = "c0" * 32

    def open(self, indices):
        return bytes([0x4B]) + b"\x01" * 96 + b"".join(COUNTS[i].to_bytes(8, "little") for i in indices)


def report(request=REQUEST, range_number=7):
    return GoldReport(CHAIN, request, range_number, 0, OWNER, FakeCountProof.count_root, "5c" * 32, LEASE)


def run_jobs(jobs):
    """The native engine's reports for the sampled centiles of the fake zone: COUNTS[index] gaps each."""
    reports = []
    for job in jobs:
        start, end = int(job["start"]), int(job["end"])
        index = (start - START) * 100 // (END - START)
        body = dict(schema="PGN_HORIZON_COMPUTED_REPORT_V1", start=str(start), end=str(end),
                    positions=str(end - start), ticket_id=job["ticket_id"],
                    policy_sha256=job["threshold_policy"]["sha256"],
                    counts=[str(COUNTS[index])] + ["0"] * 99, best=[])
        reports.append(dict(body=body, sha256=digest(body), network_accepted=False))
    return reports


class FakeCore:
    def __init__(self):
        self.ranges = {7: REQUEST, 9: REQUEST2}
        self.beacon = True
        self.audited = set()
        self.bootstrap = False
        self.solo = False
        self.drawn = {AUDITOR, OTHER}
        self.ranked = [AUDITOR, OTHER, OUTSIDER]
        self.opening_refusal = None
        self.calls = []
        self.head, self.height = HEAD, 0
        self.branch = {0: HEAD}

    def mine(self, *, beacon=None, audited=None):
        """A new block: the head moves (so every node reads the draw again), and the claim may gain its beacon
        or its settled audit."""
        self.height += 1
        self.head = sha256(f"{HEAD}{self.height}".encode()).hexdigest()
        self.branch[self.height] = self.head
        if beacon is not None:
            self.beacon = beacon
        if audited is not None:
            self.audited.add(audited)

    target = "6", "1"  # of the block that took the report

    def call(self, method, params=None):
        self.calls.append((method, params))
        if method == "getpgngoldauditdraw":
            number, head = params[0], params[1]
            if head != self.head:
                raise CoreRpcError(-25, "The accepted tip changed")
            request = self.ranges[number]
            identity = report(request, number).identity[::-1].hex()
            out = dict(request_id=request, report_id=identity, owner=OWNER, bootstrap=self.bootstrap, solo=self.solo,
                       audited=number in self.audited, start=str(START), end=str(END),
                       target_numerator=self.target[0], target_denominator=self.target[1], entries=3, ranked=[])
            if self.beacon:
                beacon = self.beacon if type(self.beacon) is str else BEACON  # a str: the beacon of another branch
                out.update(beacon=beacon, seed=open_audit_seed(CHAIN, beacon, request, identity), window=2,
                           ranked=list(self.ranked))
                if len(params) > 2:
                    out["drawn"] = params[2] in self.drawn or (self.bootstrap and (self.solo or params[2] != OWNER))
            return out
        if method == "pgnpreviewearlyaudit":
            if len(params) == 6:
                if self.opening_refusal:
                    raise CoreRpcError(-25, self.opening_refusal)
                return dict(counts_opening_verified=True)
            if params[0] is None:
                if self.opening_refusal:
                    raise CoreRpcError(-25, self.opening_refusal)
                return dict(answers_verified=True, compact_counts_opening_verified=True,
                            receipt_hex=params[7], challenge_anchor=BEACON)
            actors = {answer["actor"] for answer in params[6]}
            if not actors <= (self.drawn | ({OWNER} if self.bootstrap and self.solo else set())):
                raise CoreRpcError(-25, "Early audit answers are not from two drawn authors")
            opening = open_gold_audits.OpenGoldAuditOpening(
                report(), params[0], params[2], params[3], params[4], "-", params[5])
            return dict(answers_verified=True, compact_counts_opening_verified=True, challenge_anchor=BEACON,
                        audit_seed=opening.seed, report_id=opening.report_id, receipt_hex="ab" * 200)
        if method == "getblockhash":
            if self.branch.get(self.height) != self.head or params[0] not in self.branch:
                raise CoreRpcError(-8, "branch unavailable")
            return self.branch[params[0]]
        if method == "getblockheader":
            if params[0] != BEACON:
                raise CoreRpcError(-5, "Block not found")
            return dict(hash=BEACON, confirmations=self.height + 1)
        raise AssertionError(method)


class FakeSigner:
    def __init__(self, core, script):
        self.rpc, self.script = core, script

    def sign(self, actor, challenge):
        return sign(actor, challenge)

    def verify(self, actor, signature, challenge):
        return verify(actor, signature, challenge)


class FakeChallenger:
    script = CHALLENGER

    def sign(self, actor, challenge):
        return sign(actor, challenge)


class FakeGateway:
    def __init__(self, core, script, genesis=CHAIN):
        self.genesis, self.rpc = genesis, core
        self.work_signer = FakeSigner(core, script)

    def _head(self):
        return {"ready": True, "head_hash": self.rpc.head, "genesis": self.genesis}


class HeightGateway(FakeGateway):
    """A gateway that also reports the head height, like light_gateway: settlement waits for depth."""

    def _head(self):
        return {**super()._head(), "head_height": self.rpc.height}

    def sweep_head(self):
        return nullcontext()


def node(core, script, gateway=HeightGateway, **options):
    service = OpenAuditService(gateway(core, script), **options)
    return service, OpeningKind(service), AnswerKind(service), ReceiptKind(service)


def worker(script):
    return lambda audit, work: answer_open_audit(audit, work, script, run_jobs, lambda message: sign(script, message))


def wait_for(condition, timeout=10):
    deadline = time.time() + timeout
    while time.time() < deadline:
        if condition():
            return True
        time.sleep(0.02)
    return condition()


class RelayOpenAuditsTest(unittest.TestCase):
    def setUp(self):
        stack = ExitStack()
        self.addCleanup(stack.close)
        for module in (open_gold_audits, gold_audit_proof, relay_open_audits):
            stack.enter_context(mock.patch.object(module, "rules_for", self_rules))
        self.core = FakeCore()
        self.opening = open_audit(report(), BEACON, CHALLENGER, sign, FakeCountProof(), nonce="9a" * 32)
        self.data = OpeningKind.encode(CHAIN, self.opening)

    def answers(self, actor, opening=None, counts=None):
        opening = opening or self.opening
        out = []
        for slot in range(2):
            values = counts[slot] if counts else [COUNTS[i] for i in opening.partitions[slot]]
            challenge = opening.audit.answer_challenge(slot, actor, tuple(map(str, values)))
            out.append(dict(slot=slot, actor=actor, counts=values, signature=sign(actor, challenge)))
        return out

    def test_gateway_first_opening_and_reannouncement(self):
        """Schedule one complete exchange the instant the gateway starts reading offers."""
        import audit_payments
        import gold_gateway_server as gs
        import work_relay as wire

        for bad in (False, True):
            with self.subTest(noncanonical=bad), ExitStack() as stack:
                # Socket-free gateway. Only the scheduler and the local Core are doubles.
                server = object.__new__(gs.GoldGatewayServer)
                server.neighbour_relay = True
                core = FakeCore()
                gateway = server.gateway = HeightGateway(core, AUDITOR)
                gateway.ticket_assignments = mock.Mock()
                gateway.relay_active_work = lambda: None
                stack.enter_context(mock.patch.object(audit_payments, "AuditPayments"))
                for cls in (gs.ReplyRouter, gs.NeighbourRelay, OpenAuditService):
                    for name in ("start", "stop"):
                        stack.enter_context(mock.patch.object(cls, name))
                raw = self.data + (b" " if bad else b"")
                kind = OpeningKind.name
                item = wire.piece_id(kind, raw).hex()
                inv = wire._frame("inv", h=item, s=[len(raw)])
                data = wire._frame("data", p=[[kind, b64encode(raw).decode()]], r="", w="")
                peer, sent, snapshots = 7, [], []
                original_call = core.call

                def rpc(method, args=None):
                    if method == "getpgnworkpeers":
                        return [peer]
                    if method == "pgnworkpoll":
                        self.assertEqual(args, [False, 250])
                        return dict(peer=peer, id="a" * 32, payload=inv)
                    if method == "pgnworksend":
                        sent.append(args)
                        return True
                    return original_call(method, args)
                core.call = rpc

                def exchange(*_):
                    relay = server.relay
                    stop = mock.Mock()
                    stop.is_set.side_effect = [False, True]
                    server._poll_native_work(stop)
                    self.assertEqual(sent.pop(0), [peer, "a" * 32, True, wire._frame("ack")])
                    relay.relay.flush()
                    if sent:
                        recipient, xid, reply, payload = sent.pop(0)
                        self.assertEqual((recipient, reply, json.loads(payload)["t"]), (peer, False, "get"))
                        self.assertEqual(json.loads(payload)["h"], item)
                        self.assertTrue(relay.transport.router.route(dict(peer=peer, id=xid, payload=data)))
                        self.assertEqual(relay.step(0), 1)
                    self.assertFalse(sent)
                    counters = relay.relay.stats
                    snapshots.append((relay.stats.get(kind + "_in", 0), counters["stale"], counters["invalid"]))

                def schedule(*, target, args, name, daemon):
                    job = mock.Mock()
                    if name == "gold-native-work":
                        job.start.side_effect = exchange
                    return job

                stack.enter_context(mock.patch.object(gs, "Thread", side_effect=schedule))
                stack.enter_context(mock.patch.object(gs._PooledTlsServer, "serve_forever", side_effect=exchange))
                server.serve_forever()
                self.assertEqual(snapshots, [(0, 0, 1) if bad else (1, 0, 0)] * 2)
                self.assertEqual(REQUEST in gateway.open_audits.openings, not bad)
                self.assertEqual(sum(m == "pgnpreviewearlyaudit" for m, _ in core.calls), int(not bad))

    def test_opening_judged_by_signatures_and_core(self):
        service, opening, _, _ = node(self.core, AUDITOR)
        self.assertIs(opening.verify(self.data), True)
        wire = self.opening.to_wire()
        tampered = OpeningKind.encode(CHAIN, open_gold_audits.OpenGoldAuditOpening.from_wire({**wire, "nonce": "9b" * 32}))
        self.assertIs(opening.verify(tampered), False, "a forged opening is a strike")
        self.assertIs(opening.verify(self.data[:-1] + b" "), False, "not canonical")
        self.core.opening_refusal = "Early audit count opening does not match its report root"
        self.assertIs(opening.verify(self.data), False, "Core refuses the counts opening")
        self.core.opening_refusal = "The early audit anchor is outside the accepted chain"
        self.assertIsNone(opening.verify(self.data), "a beacon this node has not received yet")
        self.core.opening_refusal = None
        self.core.mine(beacon=False)
        self.assertIsNone(opening.verify(self.data), "no beacon on this node yet")
        self.core.mine(beacon=True)
        opening.deliver(self.data)
        self.assertIs(opening.verify(self.data), True, "the kept opening is what this node announces")
        other = OpeningKind.encode(CHAIN, open_audit(report(), BEACON, CHALLENGER, sign, FakeCountProof(), nonce="77" * 32))
        smaller, larger = sorted((self.data, other), key=lambda data: sha256(data).digest())
        if smaller == self.data:
            self.assertEqual(opening.verify(larger), STALE, "every node keeps the same opening, the smallest")
        # A forged opening is a strike even while a genuine one is held, whatever its digest.
        self.assertIs(opening.verify(tampered), False, "a forged opening is judged before the held one")
        stolen = OpeningKind.encode(CHAIN, open_gold_audits.OpenGoldAuditOpening.from_wire(
            {**wire, "challenger": OUTSIDER, "pledge": sign(OUTSIDER, "another scope")}))
        self.assertIs(opening.verify(stolen), False, "another challenger cannot reuse the miner's acknowledgement")
        self.core.mine(audited=7)
        service._settle(REQUEST)
        self.assertEqual(opening.verify(self.data), STALE)
        self.assertEqual(opening.pieces(), [])

    def test_signed_dissents_stay_bounded(self):
        """Hostile-peer audit M2: any key may sign a dissent, so the table is bounded per Gold."""
        service, opening, answer, _ = node(self.core, CHALLENGER)
        opening.deliver(self.data)
        for index in range(relay_open_audits.MAX_AUTHORS + 5):
            actor = "0014" + "%040x" % (0x7700 + index)
            wrong = [[c + 1 for c in self.answers(actor)[0]["counts"]], self.answers(actor)[1]["counts"]]
            self.assertEqual(answer.verify(AnswerKind.encode(CHAIN, self.opening, actor, self.answers(actor, counts=wrong))),
                             STALE, "still kept aside, never a strike")
        self.assertEqual(sum(1 for key in service.dissent if key[0] == REQUEST), relay_open_audits.MAX_AUTHORS)

    def test_answers_need_opening_draw_and_committed_counts(self):
        service, opening, answer, _ = node(self.core, CHALLENGER)
        good = AnswerKind.encode(CHAIN, self.opening, AUDITOR, self.answers(AUDITOR))
        self.assertIsNone(answer.verify(good), "its opening has not arrived yet")
        opening.deliver(self.data)
        self.assertIs(answer.verify(good), True)
        answer.deliver(good)
        self.assertEqual(answer.pieces(), [good])
        self.assertIs(answer.verify(AnswerKind.encode(CHAIN, self.opening, OWNER, self.answers(OWNER))), False,
                      "the miner never answers")
        self.core.bootstrap = self.core.solo = True
        self.core.mine()  # a new head: the draw is read again
        self.assertIs(answer.verify(AnswerKind.encode(CHAIN, self.opening, OWNER, self.answers(OWNER))), True,
                      "under the solo bootstrap the miner's own answers travel (9 Dec 2026)")
        self.assertIs(answer.verify(AnswerKind.encode(CHAIN, self.opening, CHALLENGER, self.answers(CHALLENGER))),
                      False, "the challenger never answers, even solo")
        self.core.bootstrap = self.core.solo = False
        self.core.mine()
        wrong = [[c + 1 for c in self.answers(OTHER)[0]["counts"]], self.answers(OTHER)[1]["counts"]]
        dissent = AnswerKind.encode(CHAIN, self.opening, OTHER, self.answers(OTHER, counts=wrong))
        self.assertEqual(answer.verify(dissent), STALE, "a signed dissent is kept aside, no strike")
        self.assertIn((REQUEST, OTHER), service.dissent)
        self.core.drawn = {AUDITOR}
        late = AnswerKind.encode(CHAIN, self.opening, OTHER, self.answers(OTHER))
        self.assertIsNone(answer.verify(late), "ranked: drawn once the window widens")
        outsider = AnswerKind.encode(CHAIN, self.opening, "0014" + "55" * 20, self.answers("0014" + "55" * 20))
        self.assertIs(answer.verify(outsider), False, "an author the draw never reaches is a strike")
        # Replay: an honest answer to Gold A presented as an answer to Gold B.
        second = open_audit(report(REQUEST2, 9), BEACON, CHALLENGER, sign, FakeCountProof(), nonce="9c" * 32)
        opening.deliver(OpeningKind.encode(CHAIN, second))
        replay = json.loads(good)
        replay["request"] = REQUEST2
        replayed = json.dumps(replay, sort_keys=True, separators=(",", ":")).encode()
        self.assertIs(answer.verify(replayed), False, "a replayed answer does not sign the other Gold")
        forged = json.loads(good)
        forged["answers"][0]["signature"] = sign(AUDITOR, "other")
        self.assertIs(answer.verify(json.dumps(forged, sort_keys=True, separators=(",", ":")).encode()), False)

    def test_receipt_checked_by_core_alone(self):
        service, _, _, receipt = node(self.core, OTHER)
        data = ReceiptKind.encode(CHAIN, REQUEST, 7, "ab" * 300)
        self.assertIs(receipt.verify(data), True)
        method, params = self.core.calls[-1]
        self.assertEqual((method, params), ("pgnpreviewearlyaudit", [None] * 7 + ["ab" * 300]))
        self.assertIs(receipt.verify(ReceiptKind.encode(CHAIN, REQUEST2, 7, "ab" * 300)), False, "another Gold's range")
        self.core.opening_refusal = "Early audit answers are not from two drawn authors"
        self.assertIs(receipt.verify(ReceiptKind.encode(CHAIN, REQUEST, 7, "cd" * 300)), False)
        self.core.opening_refusal = None
        receipt.deliver(data)
        self.assertEqual(service.collect(), "ab" * 300)
        self.assertIsNone(service.collect(winner=REQUEST), "a Gold never carries its own receipt")
        self.core.mine(audited=7)
        service.step()
        for _ in range(relay_open_audits.SETTLE_DEPTH):
            self.core.mine()
        service.step()
        self.assertEqual(receipt.verify(data), STALE)
        self.assertIsNone(service.collect())

    def test_service_opens_answers_qualifies_and_settles(self):
        miner, *miner_kinds = node(self.core, OWNER, challenger=FakeChallenger())
        auditor, *auditor_kinds = node(self.core, AUDITOR, answer=worker(AUDITOR))
        other, *other_kinds = node(self.core, OTHER, answer=worker(OTHER))
        outsider, *outsider_kinds = node(self.core, OUTSIDER, answer=worker(OUTSIDER))
        nodes = [(miner, miner_kinds), (auditor, auditor_kinds), (other, other_kinds), (outsider, outsider_kinds)]
        miner.own_gold(report(), FakeCountProof())
        self.core.mine(beacon=False)
        miner.step()
        self.assertEqual(miner.openings, {}, "the beacon does not exist yet")
        self.core.mine(beacon=True)

        def relay():
            """Each held piece reaches every other node, judged first, as the neighbour relay does."""
            for _, kinds in nodes:
                for index, kind in enumerate(kinds):
                    for data in kind.pieces():
                        for _, others in nodes:
                            if others and others[index] is not kind and others[index].verify(data) is True:
                                others[index].deliver(data)

        miner.step()
        self.assertEqual(miner.stats["opened"], 1)
        relay()
        for service in (auditor, other, outsider):
            self.assertIn(REQUEST, service.openings)
            service.step()
        self.assertTrue(wait_for(lambda: auditor.stats["answered"] == other.stats["answered"] == 1))
        self.assertEqual(outsider.stats["answered"], 0, "an author not drawn computes nothing")
        mine = auditor.answers[REQUEST][AUDITOR][0]
        self.assertEqual(tuple(c for a in mine for c in a["counts"]), self.opening.sampled_counts(),
                         "the worker recomputed the committed counts through native jobs")
        relay()
        for service in (miner, auditor, other):
            service.step()
            self.assertEqual(service.collect(), "ab" * 200)
        relay()
        self.assertEqual(outsider.collect(), "ab" * 200, "any node carries the receipt it received")
        self.core.mine(audited=7)
        self.assertIsNone(outsider.collect(), "a receipt the last block carried is never carried twice, even "
                                              "before the service thread steps")
        for service in (miner, auditor, other, outsider):
            service.step()
        for _ in range(relay_open_audits.SETTLE_DEPTH):
            self.core.mine()
        for service in (miner, auditor, other, outsider):
            service.step()
            self.assertIsNone(service.collect())
            self.assertEqual(service.openings, {})
            self.assertIn(REQUEST, service.settled)
        for service in (miner, auditor, other, outsider):
            service.stop()

    def test_an_audit_seen_on_a_branch_that_loses_is_kept(self):
        """10 Dec 2026, essai-4: a node saw a Gold audited (or its range claimed by another Gold) on a short-lived
        branch, settled it at once and forgot its opening, answers and receipt; once that branch lost, the Gold could
        never be audited again ("No opening is held for this Gold"), and its miner set its report aside for good.
        What is seen at the head is settled only once SETTLE_DEPTH blocks cover it."""
        service, opening, _, receipt = node(self.core, OWNER, HeightGateway, challenger=FakeChallenger(), handoff=True)
        self.addCleanup(service.stop)
        opening.deliver(self.data)
        piece = ReceiptKind.encode(CHAIN, REQUEST, 7, "ab" * 200)
        receipt.deliver(piece)
        retained = [relay_open_audits.report_wire(report())]
        self.core.mine(audited=7)          # a branch that carries the audit
        service.step()
        self.assertIn(REQUEST, service.openings, "kept: this branch may still lose")
        self.assertNotIn(REQUEST, service.settled)
        self.assertIsNone(service.collect(), "never carried twice on the branch that already carries it")
        self.assertEqual(service.miner_work(OWNER, retained)["settled"], [], "the miner keeps its report")
        self.core.audited.discard(7)       # that branch lost: the audit is open again
        self.core.mine()
        service.step()
        self.assertEqual(service.collect(), "ab" * 200, "the receipt is carried again on the winning branch")
        self.assertNotIn(REQUEST, service.gone)
        self.core.ranges[7] = REQUEST2     # a branch where another Gold claims the range: kept as well
        self.core.mine()
        service.step()
        self.assertIn(REQUEST, service.openings)
        self.assertIsNone(service.collect())
        self.core.ranges[7] = REQUEST      # back on the branch of this claim: open again
        self.core.mine()
        service.step()
        self.assertEqual(service.collect(), "ab" * 200)
        self.core.mine(audited=7)          # settled for good once SETTLE_DEPTH blocks cover it
        service.step()
        for _ in range(relay_open_audits.SETTLE_DEPTH - 1):
            self.core.mine()
            service.step()
            self.assertIn(REQUEST, service.openings)
        self.assertEqual(service.miner_work(OWNER, retained)["settled"], [])
        self.core.mine()
        self.assertEqual(service.miner_work(OWNER, retained)["settled"], [REQUEST])
        service.step()
        self.assertEqual(service.openings, {})
        self.assertIn(REQUEST, service.settled)
        self.assertEqual(service.gone, {})
        self.assertIsNone(service.collect())
        self.assertEqual(opening.verify(self.data), STALE)

    def test_an_audit_whose_beacon_moves_is_set_aside_and_restored(self):
        """Banc 20, 10 Dec 2026: after a split and reunion a miner kept carrying the receipt of an audit opened at
        the losing branch's beacon; Core refused every block carrying it and that miner never mined again. A beacon
        that moves sets the audit aside (never carried, never settled); its branch back restores it, answers too."""
        service, opening, _, receipt = node(self.core, OWNER, HeightGateway, challenger=FakeChallenger(), handoff=True)
        self.addCleanup(service.stop)
        opening.deliver(self.data)
        receipt.deliver(ReceiptKind.encode(CHAIN, REQUEST, 7, "ab" * 200))
        service.answers[REQUEST] = {AUDITOR: ([], b"answers")}
        self.core.mine()
        service.step()
        self.assertEqual(service.collect(), "ab" * 200)
        self.core.mine(beacon="bf" * 32)   # the claim stays, its beacon is another block on this branch
        service.step()
        self.assertNotIn(REQUEST, service.openings, "an opening at another branch's beacon is set aside")
        self.assertIsNone(service.collect(), "its receipt is never carried: Core would refuse the block")
        self.assertNotIn(REQUEST, service.settled)
        self.assertEqual(service.stats["rebased"], 1)
        self.core.mine(beacon=True)        # the first branch is back
        service.step()
        self.assertIn(REQUEST, service.openings, "restored with its answers, never signed again")
        self.assertEqual(service.answers[REQUEST], {AUDITOR: ([], b"answers")})
        self.assertNotIn(REQUEST, service.settled)

    def test_a_late_node_takes_the_opening_and_answers_of_the_new_beacon(self):
        """Auditor note on 2fd80a0 (10 Dec 2026): the owner opened again at a moved beacon; a node still holding
        the old opening refused the new one half the time (smallest-opening rule across beacons) and every answer
        at the new beacon for good. Another beacon goes to the draw; an answer at another beacon waits."""
        service, opening, answer_kind, _ = node(self.core, OWNER, HeightGateway, challenger=FakeChallenger(),
                                                handoff=True)
        self.addCleanup(service.stop)
        moved = "bf" * 32
        fresh = open_audit(report(), moved, CHALLENGER, sign, FakeCountProof(), nonce="01" * 32)
        fresh_data = OpeningKind.encode(CHAIN, fresh)
        opening.deliver(self.data)                      # held: the opening at the old beacon
        late = AnswerKind.encode(CHAIN, fresh, AUDITOR, self.answers(AUDITOR, fresh))
        self.assertIsNone(answer_kind.verify(late), "an answer at another beacon waits, never refused for good")
        self.assertIsNone(opening.verify(fresh_data), "this node has not seen the reorganisation yet: it waits")
        self.core.mine(beacon=moved)                    # now it has
        self.assertTrue(opening.verify(fresh_data), "judged by Core at this branch's beacon, whatever its digest")
        opening.deliver(fresh_data)
        self.assertEqual(service.openings[REQUEST][0].beacon, moved)
        self.assertIn(BEACON, service.aside[REQUEST], "the old one is set aside, restored if its branch returns")

    def test_lone_full_node_miner_audits_its_own_gold_under_solo(self):
        """Audit of 9 Dec 2026: every full node of the issuer-free chain runs with handoff=True, so its own light
        miner computes the answers. A miner alone must get its receipt under the solo bootstrap, and only then."""
        miner, *_ = node(self.core, OWNER, challenger=FakeChallenger(), handoff=True)
        self.addCleanup(miner.stop)
        miner.own_gold(report(), FakeCountProof())
        self.core.mine(beacon=True)
        miner.step()
        self.assertEqual(miner.stats["opened"], 1)
        self.assertEqual(miner.miner_work(OWNER, [])["answer"], [], "no solo: the miner never answers its own Gold")
        with self.assertRaisesRegex(relay_open_audits.InvalidScope, "only under the solo bootstrap"):
            miner.miner_answers(OWNER, REQUEST, self.answers(OWNER))
        self.core.bootstrap = self.core.solo = True
        self.core.mine()
        jobs = miner.miner_work(OWNER, [])["answer"]
        self.assertEqual(len(jobs), 1, "solo: the node hands its own miner its own Gold")
        self.assertIs(jobs[0]["work"]["solo"], True, "the worker is told it may answer its own Gold")
        opening = open_gold_audits.OpenGoldAuditOpening.from_wire(jobs[0]["opening"])
        answers = answer_open_audit(opening.audit, jobs[0]["work"], OWNER, run_jobs, lambda m: sign(OWNER, m))
        miner.miner_answers(OWNER, REQUEST, [{k: a[k] for k in ("slot", "counts", "signature")} for a in answers])
        miner.step()
        self.assertEqual(miner.collect(), "ab" * 200, "a miner alone is audited and gets its receipt")
        self.assertEqual(miner.miner_work(OWNER, [])["answer"], [], "answered once, never handed again")

    def test_sibling_cards_check_the_handout_again_after_the_draw(self):
        from concurrent.futures import ThreadPoolExecutor
        from threading import Barrier

        miner, *_ = node(self.core, OWNER, challenger=FakeChallenger(), handoff=True)
        self.addCleanup(miner.stop)
        miner.own_gold(report(), FakeCountProof())
        self.core.mine(beacon=True)
        miner.step()
        self.core.bootstrap = self.core.solo = True
        self.core.mine()
        draw = miner.draw_of
        both = Barrier(2)

        def at_draw(opening, actor=None):
            result = draw(opening, actor)
            if actor == OWNER:
                both.wait(timeout=3)
            return result

        miner.draw_of = at_draw
        with ThreadPoolExecutor(max_workers=2) as pool:
            calls = [pool.submit(miner.miner_work, OWNER, [], worker=i) for i in (1, 2)]
            answers = [call.result()["answer"] for call in calls]
        self.assertEqual(sorted(map(len, answers)), [0, 1])

    def test_one_audit_goes_to_one_card_of_an_identity(self):
        """Voie B, Fable audit finding 4: two cards of one identity never both receive one open audit. The card it
        was handed to gets it again; a sibling gets it only once that card's short lease ran out."""
        from time import sleep
        miner, *_ = node(self.core, OWNER, challenger=FakeChallenger(), handoff=True)
        self.addCleanup(miner.stop)
        miner.own_gold(report(), FakeCountProof())
        self.core.mine(beacon=True)
        miner.step()
        self.core.bootstrap = self.core.solo = True
        self.core.mine()
        saved = relay_open_audits.CARD_HANDOUT_SECONDS
        self.addCleanup(setattr, relay_open_audits, "CARD_HANDOUT_SECONDS", saved)
        relay_open_audits.CARD_HANDOUT_SECONDS = 0.5
        self.assertEqual(len(miner.miner_work(OWNER, [], worker=1)["answer"]), 1)
        self.assertEqual(miner.miner_work(OWNER, [], worker=2)["answer"], [], "never to a sibling card meanwhile")
        self.assertEqual(len(miner.miner_work(OWNER, [], worker=1)["answer"]), 1, "the same card asks again")
        sleep(0.7)
        self.assertEqual(len(miner.miner_work(OWNER, [], worker=2)["answer"]), 1, "the lease ran out")
        self.assertEqual(miner.miner_work(OWNER, [], worker=1)["answer"], [])

    def test_light_miner_answers_its_own_gold_under_the_same_draw(self):
        node_service, *_ = node(self.core, AUDITOR, challenger=FakeChallenger(), handoff=True)
        self.addCleanup(node_service.stop)
        node_service.gateway.light_door = object()  # a door: OWNER is a Light Miner served by this node
        _, opening_kind, _, _ = node(self.core, OTHER)
        node_service.openings[REQUEST] = (self.opening, self.data)
        self.core.bootstrap = self.core.solo = True
        self.core.mine()
        jobs = node_service.miner_work(OWNER, [])["answer"]
        self.assertEqual(len(jobs), 1)
        self.assertIs(jobs[0]["work"]["solo"], True)
        opening = open_gold_audits.OpenGoldAuditOpening.from_wire(jobs[0]["opening"])
        answers = answer_open_audit(opening.audit, jobs[0]["work"], OWNER, run_jobs, lambda m: sign(OWNER, m))
        wire = [{k: a[k] for k in ("slot", "counts", "signature")} for a in answers]
        with self.assertRaises(relay_open_audits.InvalidScope):
            node_service.miner_answers(OWNER, REQUEST, wire[:1])
        self.core.mine(beacon="cd" * 32)
        self.assertEqual(node_service.miner_work(OWNER, [])["answer"], [])
        with self.assertRaises(relay_open_audits.InvalidScope):
            node_service.miner_answers(OWNER, REQUEST, wire)
        self.core.solo = False
        self.core.mine(beacon=BEACON)
        self.assertEqual(node_service.miner_work(OWNER, [])["answer"], [])
        with self.assertRaises(relay_open_audits.InvalidScope):
            node_service.miner_answers(OWNER, REQUEST, wire)
        self.core.solo = True
        self.core.mine()
        self.assertTrue(node_service.miner_answers(OWNER, REQUEST, wire)["accepted"])
        self.assertEqual(node_service.miner_work(OWNER, [])["answer"], [])

    def test_choose_answers_prefers_independent_auditors(self):
        both = self.answers(AUDITOR) + self.answers(OWNER)
        chosen = open_gold_audits.choose_answers(self.opening, self.answers(OWNER) + both, solo=True)
        self.assertEqual([c["actor"] for c in chosen], [AUDITOR, AUDITOR],
                         "one third party fills both slots before the miner does")
        chosen = open_gold_audits.choose_answers(self.opening, self.answers(OWNER) + both + self.answers(OTHER),
                                                 solo=True)
        self.assertEqual({c["actor"] for c in chosen}, {AUDITOR, OTHER}, "two distinct third parties first")
        chosen = open_gold_audits.choose_answers(self.opening, self.answers(OWNER), solo=True)
        self.assertEqual([c["actor"] for c in chosen], [OWNER, OWNER], "the miner alone, as a last resort")
        self.assertIsNone(open_gold_audits.choose_answers(self.opening, self.answers(OWNER)), "never without solo")

    def test_worker_answers_through_native_jobs(self):
        work = dict(ticket=REQUEST, start=str(START), end=str(END), target_numerator="6", target_denominator="1")
        answers = answer_open_audit(self.opening.audit, work, AUDITOR, run_jobs, lambda m: sign(AUDITOR, m))
        self.assertEqual([a["counts"] for a in answers],
                         [[COUNTS[i] for i in self.opening.partitions[s]] for s in range(2)])
        with self.assertRaisesRegex(ValueError, "never audits"):
            answer_open_audit(self.opening.audit, work, OWNER, run_jobs, lambda m: sign(OWNER, m))

    def test_issuer_chains_register_nothing(self):
        gateway = FakeGateway(self.core, AUDITOR, genesis=OLD)
        relay = mock.Mock()
        self.assertIsNone(add_open_audit_kinds(relay, gateway))
        relay.add_kind.assert_not_called()


if __name__ == "__main__":
    unittest.main()
