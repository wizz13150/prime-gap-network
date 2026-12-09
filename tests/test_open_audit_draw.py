"""Plan 81, step 3, E4: issuer-free Gold audits, engine side.

1. The draw parameters are named constants, the same as Core, carried by the rule table.
2. The node reads its draw from its own Core and checks the seed against the engine mirror.
3. The miner never answers; a drawn author does; before the beacon nobody does.
4. The early audit samples come from the beacon on an issuer-free chain, from the nonce elsewhere.
5. The challenger is anyone but the miner on an issuer-free chain; old geneses keep their roster.
6. The audit relay gates its slots on the draw only on an issuer-free chain.
"""
from contextlib import ExitStack
from pathlib import Path
import sys
import unittest
from unittest import mock

sys.dont_write_bytecode = True
SOURCE = Path(__file__).resolve().parent.parent
sys.path[:0] = [str(SOURCE / "src/engine/gold"), str(SOURCE / "src/engine/runtime_host"), str(SOURCE / "src/protocol")]
import compact_audit_relay  # noqa: E402
import early_gold_challenges  # noqa: E402
import gold_audit_proof  # noqa: E402
import open_audit_draw  # noqa: E402
from gold_audit_proof import EarlyAuditScope, EarlyGoldAudit, GoldReport  # noqa: E402
from gold_chain_rules import (AUDIT_BOOTSTRAP_AUTHORS, AUDIT_DRAW_LIMIT, AUDIT_DRAW_START, AUDIT_DRAW_STEP,  # noqa: E402
                              AUDIT_WORK_BLOCKS, GENESIS_ISSUER_RULES, OPEN_AUDIT_DRAW, SELF_RESERVATION_RULES,
                              GoldAuditDrawRules, open_audit_seed, rules_for)
from horizon_core_rpc import CoreRpcError  # noqa: E402
from open_audit_draw import OpenAuditDraw, OpenAuditDrawError, draw_for  # noqa: E402

CHAIN = "a1" * 32
OLD = "7fb1c946a860bba3202a2ff1624bc13eb957d6221a73b168dd216cd2ccdb870b"
HEAD = "c3" * 32
BEACON = "00" * 31 + "01"
REQUEST = "b2" * 32
OWNER = "0014" + "11" * 20
AUDITOR = "0014" + "22" * 20
OTHER = "0014" + "33" * 20


def self_rules(genesis):
    return SELF_RESERVATION_RULES if genesis == CHAIN else rules_for(genesis)


def core_draw(report, *, beacon=True, drawn=None, ranked=(AUDITOR, OTHER)):
    draw = dict(claim_block="d4" * 32, request_id=REQUEST, report_id=report, owner=OWNER, bootstrap=False,
                entries=len(ranked), ranked=list(ranked) if beacon else [])
    if beacon:
        draw.update(beacon=BEACON, seed=open_audit_seed(CHAIN, BEACON, REQUEST, report), window=2)
        if drawn is not None:
            draw["drawn"] = drawn
    return draw


class FakeCore:
    def __init__(self, answer):
        self.answer, self.calls = answer, []

    def __call__(self, method, params):
        self.calls.append((method, params))
        if isinstance(self.answer, Exception):
            raise self.answer
        return self.answer(params) if callable(self.answer) else self.answer


class OpenAuditDrawTest(unittest.TestCase):
    def setUp(self):
        stack = ExitStack()
        self.addCleanup(stack.close)
        for module in (open_audit_draw, gold_audit_proof, early_gold_challenges):
            stack.enter_context(mock.patch.object(module, "rules_for", self_rules))

    def test_named_draw_constants_match_core(self):
        self.assertEqual((AUDIT_DRAW_START, AUDIT_DRAW_STEP, AUDIT_DRAW_LIMIT, AUDIT_WORK_BLOCKS,
                          AUDIT_BOOTSTRAP_AUTHORS), (2, 2, 16, 288, 8))
        self.assertEqual(SELF_RESERVATION_RULES.draw, OPEN_AUDIT_DRAW)
        self.assertTrue(SELF_RESERVATION_RULES.open_audits)
        self.assertEqual(GENESIS_ISSUER_RULES.draw, GoldAuditDrawRules())
        self.assertFalse(GENESIS_ISSUER_RULES.open_audits)
        self.assertFalse(rules_for(OLD).open_audits)
        # Same values as GoldAuditDrawWindow in the Core unit test.
        self.assertEqual([OPEN_AUDIT_DRAW.window(n) for n in (0, 1, 7, 1000000)], [2, 4, 16, 16])
        capped = GoldAuditDrawRules(288, 2, 2, 4, 8)
        self.assertEqual([capped.window(n) for n in (0, 1, 100)], [2, 4, 4])

    def test_draw_is_read_from_core_and_checked(self):
        report = "e5" * 32
        core = FakeCore(core_draw(report, drawn=True))
        draw = OpenAuditDraw(core, CHAIN)
        self.assertTrue(draw.may_answer(7, HEAD, AUDITOR))
        self.assertEqual(core.calls, [("getpgngoldauditdraw", [7, HEAD, AUDITOR])])
        self.assertEqual(draw.seed(7, HEAD), open_audit_seed(CHAIN, BEACON, REQUEST, report))
        self.assertTrue(draw.may_answer(7, HEAD, AUDITOR))
        self.assertEqual(len(core.calls), 2, "one read per range, head and actor")

    def test_the_miner_never_answers(self):
        draw = OpenAuditDraw(FakeCore(core_draw("e5" * 32, drawn=True)), CHAIN)
        self.assertFalse(draw.may_answer(7, HEAD, OWNER))

    def test_the_miner_answers_under_the_solo_bootstrap(self):
        # Core says solo (a bootstrap draw from the solo height on): a miner alone is audited (9 Dec 2026).
        solo = dict(core_draw("e5" * 32, drawn=True), bootstrap=True, solo=True)
        self.assertTrue(OpenAuditDraw(FakeCore(solo), CHAIN).may_answer(7, HEAD, OWNER))
        strict = dict(core_draw("e5" * 32, drawn=True), bootstrap=True, solo=False)
        self.assertFalse(OpenAuditDraw(FakeCore(strict), CHAIN).may_answer(7, HEAD, OWNER))

    def test_undrawn_and_before_the_beacon(self):
        self.assertFalse(OpenAuditDraw(FakeCore(core_draw("e5" * 32, drawn=False)), CHAIN).may_answer(7, HEAD, OTHER))
        early = core_draw("e5" * 32, beacon=False)
        draw = OpenAuditDraw(FakeCore(early), CHAIN)
        self.assertFalse(draw.may_answer(7, HEAD, AUDITOR))
        self.assertIsNone(draw.seed(7, HEAD))

    def test_unclaimed_range_reads_as_none(self):
        missing = CoreRpcError(-25, "The range has no Gold claim on this branch")
        draw = OpenAuditDraw(FakeCore(missing), CHAIN)
        self.assertIsNone(draw.read(7, HEAD))
        self.assertFalse(draw.may_answer(7, HEAD, AUDITOR))
        with self.assertRaises(CoreRpcError):
            OpenAuditDraw(FakeCore(CoreRpcError(-1, "other")), CHAIN).read(7, HEAD)

    def test_a_seed_that_differs_from_the_mirror_is_refused(self):
        wrong = core_draw("e5" * 32, drawn=True)
        wrong["seed"] = "f6" * 32
        with self.assertRaises(OpenAuditDrawError):
            OpenAuditDraw(FakeCore(wrong), CHAIN).may_answer(7, HEAD, AUDITOR)
        owner_ranked = core_draw("e5" * 32, drawn=True, ranked=(OWNER,))
        with self.assertRaises(OpenAuditDrawError):
            OpenAuditDraw(FakeCore(owner_ranked), CHAIN).read(7, HEAD, AUDITOR)

    def test_issuer_chains_never_draw(self):
        class Gateway:
            genesis = OLD
            _call = None
        self.assertIsNone(draw_for(Gateway()))
        with self.assertRaises(OpenAuditDrawError):
            OpenAuditDraw(FakeCore({}), OLD).read(7, HEAD)

        class SelfGateway:
            genesis = CHAIN
            _call = FakeCore({})
        gateway = SelfGateway()
        self.assertIs(draw_for(gateway), draw_for(gateway))

    def opening(self, chain):
        report = GoldReport(chain, REQUEST, 7, 0, OWNER, "01" * 32, "02" * 32)
        scope = EarlyAuditScope(chain, BEACON, REQUEST, OWNER, AUDITOR)
        nonce = "0a" * 32
        seal = scope.digest("SEAL", nonce)
        identity = report.identity[::-1].hex()
        pledge = dict(anchor=BEACON, challenger=AUDITOR, seal=seal, pledge="signed")
        opening = dict(anchor=BEACON, challenger=AUDITOR, nonce=nonce, report=identity)
        audit = EarlyGoldAudit.from_opening(report, pledge, opening, lambda actor, value, signature: True)
        return audit, scope, seal, identity, nonce

    def test_samples_come_from_the_beacon_only_on_issuer_free_chains(self):
        audit, _, _, identity, _ = self.opening(CHAIN)
        self.assertEqual(audit.seed_material, open_audit_seed(CHAIN, BEACON, REQUEST, identity))
        old, scope, seal, identity, nonce = self.opening(OLD)
        self.assertEqual(old.seed_material, scope.digest("SEED", seal, identity, nonce))
        self.assertNotEqual(old.seed_material, open_audit_seed(OLD, BEACON, REQUEST, identity))

    def test_anyone_but_the_miner_opens_on_issuer_free_chains(self):
        issuer = object.__new__(early_gold_challenges.CoreEarlyAuditIssuer)
        issuer.chain, issuer.assigned_owner = CHAIN, None
        issuer._actors = mock.Mock(side_effect=AssertionError("no roster on an issuer-free chain"))
        head = {"head_hash": HEAD}
        self.assertTrue(issuer.authorize(EarlyAuditScope(CHAIN, BEACON, REQUEST, OWNER, OTHER), head))
        self.assertFalse(issuer.authorize(EarlyAuditScope(CHAIN, BEACON, REQUEST, OWNER, OWNER), head))
        old = object.__new__(early_gold_challenges.CoreEarlyAuditIssuer)
        old.chain, old.assigned_owner = OLD, None
        old._actors = mock.Mock(return_value=(frozenset(), frozenset()))
        self.assertFalse(old.authorize(EarlyAuditScope(OLD, BEACON, REQUEST, OWNER, OTHER), head))
        old._actors.assert_called_once_with(HEAD, BEACON)


class RelayGateTest(unittest.TestCase):
    def relay(self, genesis, answer):
        gateway = mock.Mock()
        gateway.genesis = genesis
        gateway._call = FakeCore(answer)
        gateway.open_audit_draw = None
        relay = object.__new__(compact_audit_relay.CompactAuditRelay)
        relay.gateway = gateway
        return relay, gateway

    def test_slots_follow_the_draw(self):
        with mock.patch.object(open_audit_draw, "rules_for", self_rules):
            relay, _ = self.relay(CHAIN, lambda params: core_draw("e5" * 32, drawn=params[2] == AUDITOR))
            inclusion = dict(owner=OWNER, range="7", work={"anchor": "d4" * 32})
            head = {"head_hash": HEAD}
            self.assertTrue(relay._native_early_eligible(head, inclusion, AUDITOR))
            self.assertFalse(relay._native_early_eligible(head, inclusion, OTHER))
            self.assertFalse(relay._native_early_eligible(head, inclusion, OWNER))
            self.assertTrue(relay._may_replace(head, AUDITOR, inclusion))
            self.assertFalse(relay._may_replace(head, AUDITOR))

    def test_old_genesis_keeps_its_roster(self):
        relay, gateway = self.relay(OLD, AssertionError("no draw on an issuer chain"))
        gateway._call = mock.Mock(side_effect=lambda method, params: {
            "head_hash": HEAD, "challenge_anchor": "d4" * 32, "anchor": "d4" * 32,
            "plan": "00" * 16 + "01" + "16" + AUDITOR, "open_early_audit_answers": False})
        inclusion = dict(owner=OWNER, range="7", work={"anchor": "d4" * 32})
        self.assertTrue(relay._native_early_eligible({"head_hash": HEAD}, inclusion, AUDITOR))
        self.assertFalse(relay._native_early_eligible({"head_hash": HEAD}, inclusion, OTHER))
        self.assertEqual(gateway._call.call_args[0][0], "getpgngoldticketplan")


if __name__ == "__main__":
    unittest.main()
