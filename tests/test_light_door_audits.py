"""Return of the Light Miner: open audits handed to the miners a door serves (relay_open_audits).

On the issuer-free chain the auditors of a Gold are drawn among the owners of recent Golds. A Light Miner
that found a Gold is drawn like anyone else, and it opens the audit of its own Gold. It has no node: it
does both through a door, over the same three signed routes as a node's own miner.

1. End to end over HTTP: a served miner opens its claimed Gold through the door (the door adds its own
   challenger's pledge), a served drawn auditor takes the job, computes it and returns its signed answers;
   the door keeps and relays them under the auditor's own identity.
2. Nothing is weaker than for the node's own miner: a node that is not a door serves only its identity;
   the request must be signed by the actor; a report must be the actor's own; an answer must be signed by
   a drawn author; the door's challenger key never mines or answers.
3. A stranger costs the door no Core call per identity: the draw of a range is read once per head.
"""
from contextlib import ExitStack
from pathlib import Path
import sys
import tempfile
import threading
import unittest
from unittest import mock

sys.dont_write_bytecode = True
TESTS = Path(__file__).resolve().parent
sys.path.insert(0, str(TESTS))
import test_relay_open_audits as base  # noqa: E402
import test_open_audit_handoff as handoff  # noqa: E402
import compact_audit_worker  # noqa: E402
import gold_audit_proof  # noqa: E402
import light_work_client  # noqa: E402
import open_gold_audits  # noqa: E402
import relay_open_audits  # noqa: E402
from compact_audit_worker import CompactAuditHandoff, OpenAuditJob  # noqa: E402
from light_work_client import LightWorkClient  # noqa: E402
from relay_open_audits import MAX_DISSENTS, AnswerKind, InvalidScope, OpenAuditService, open_audit_route  # noqa: E402

CHAIN, OWNER, AUDITOR, CHALLENGER = base.CHAIN, base.OWNER, base.AUDITOR, base.CHALLENGER
DOOR = "0014" + "d0" * 20
STRANGER = "0014" + "ee" * 20
PIN = handoff.PIN


class ServedMinerAudits(unittest.TestCase):
    def setUp(self):
        stack = ExitStack()
        self.addCleanup(stack.close)
        for module in (open_gold_audits, gold_audit_proof, relay_open_audits, compact_audit_worker):
            stack.enter_context(mock.patch.object(module, "rules_for", base.self_rules))
        stack.enter_context(mock.patch.object(light_work_client, "HTTPSConnection", handoff.PlainConnection))
        stack.enter_context(mock.patch.object(light_work_client, "certificate_key_pin", lambda certificate: PIN))
        stack.enter_context(mock.patch.object(compact_audit_worker.EarlyGoldCountProof, "create",
                                              lambda helper, counts, retained=None: base.FakeCountProof()))
        self.folder = stack.enter_context(tempfile.TemporaryDirectory())
        self.core = base.FakeCore()

    def door(self, *, serving=True):
        """A full node whose own identity is DOOR, with its challenger key; a door when serving."""
        gateway = base.FakeGateway(self.core, DOOR)
        if serving:
            gateway.light_door = object()
        service = OpenAuditService(gateway, challenger=base.FakeChallenger(), identity=DOOR, handoff=True)
        self.addCleanup(service.stop)
        http = handoff.HttpGateway(self.core, service)
        server = handoff.serve(http)
        self.addCleanup(server.server_close)
        self.addCleanup(server.shutdown)
        return service, http, server.server_port

    def light_miner(self, port, script):
        """A Light Miner without a node: a plain pinned client of the door, never "owned work"."""
        client = LightWorkClient(f"https://127.0.0.1:{port}", CHAIN, PIN)
        cycle = handoff.FakeCycle(client, self.core, script, Path(self.folder) / script[-6:])
        return CompactAuditHandoff(cycle, base.run_jobs, base.verify, lambda text: None), cycle

    def request(self, actor, action, body, *, signer=None):
        body = dict(body, actor=actor)
        challenge = compact_audit_worker.dialogue_challenge(CHAIN, self.core.head, actor, "open-" + action, body)
        return dict(body, head_hash=self.core.head, signature=base.sign(signer or actor, challenge))

    def test_served_miners_open_and_answer_through_a_door(self):
        service, _, port = self.door()
        miner, _ = self.light_miner(port, OWNER)
        auditor, auditor_cycle = self.light_miner(port, AUDITOR)
        report = base.report()
        state = dict(early_proof={"blind": "00" * 32, "count_root": report.count_root}, ticket="t", report_root="r")
        miner._active = lambda: iter([(Path(self.folder) / "own.json", state, report)])
        auditor._active = lambda: iter(())

        self.core.mine(beacon=True)
        self.assertEqual(miner.open_audit_round(self.core.head), (), "the miner is never drawn for its own Gold")
        opening, _ = service.openings[base.REQUEST]
        self.assertEqual((opening.report.owner, opening.challenger), (OWNER, CHALLENGER),
                         "the Light Miner's Gold, the door's challenger: two different keys")
        self.assertTrue(opening.verify(base.verify))

        jobs = auditor.open_audit_round(self.core.head)
        self.assertEqual(len(jobs), 1)
        self.assertIsInstance(jobs[0], OpenAuditJob)
        self.assertEqual(jobs[0].work["start"], str(base.START), "the work comes from the door's Core")
        self.assertTrue(auditor.compute(jobs[0]))
        self.assertEqual(auditor_cycle.computations, 1)
        answers, data = service.answers[base.REQUEST][AUDITOR]
        self.assertEqual(tuple(c for a in answers for c in a["counts"]), opening.sampled_counts())
        self.assertNotIn(DOOR, service.answers[base.REQUEST], "kept under the auditor's identity, not the door's")
        # The relayed piece is judged valid by any other node: the answers are the auditor's own signatures.
        other = OpenAuditService(base.FakeGateway(self.core, base.OTHER))
        self.addCleanup(other.stop)
        other.openings[base.REQUEST] = service.openings[base.REQUEST]
        self.assertIs(AnswerKind(other).verify(data), True)
        self.assertEqual(auditor.open_audit_round(self.core.head), (), "an answered audit is not handed again")

    def test_a_plain_node_serves_only_its_own_identity(self):
        _, gateway, _ = self.door(serving=False)
        self.assertEqual(open_audit_route(gateway, "work", self.request(DOOR, "work", dict(reports=[])))["answer"], [])
        with self.assertRaises(InvalidScope):
            open_audit_route(gateway, "work", self.request(AUDITOR, "work", dict(reports=[])))

    def test_every_request_is_signed_by_its_actor(self):
        _, gateway, _ = self.door()
        self.assertEqual(open_audit_route(gateway, "work", self.request(AUDITOR, "work", dict(reports=[])))["answer"], [])
        with self.assertRaises(InvalidScope):
            open_audit_route(gateway, "work", self.request(AUDITOR, "work", dict(reports=[]), signer=STRANGER))
        with self.assertRaises(InvalidScope):
            open_audit_route(gateway, "work", self.request(CHALLENGER, "work", dict(reports=[])))

    def test_a_node_behind_the_block_says_so_and_the_miner_hears_it(self):
        """ALEX, 21 Dec 2026: 3 to 6 s after each block the node offered no audit, as if none waited."""
        from autonomous_rounds import AutonomousRounds
        service, gateway, port = self.door()
        auditor, _ = self.light_miner(port, AUDITOR)
        auditor._active = lambda: iter(())
        rounds = AutonomousRounds.__new__(AutonomousRounds)
        rounds.lock, rounds._owner_view = threading.RLock(), lambda: None
        service.autonomous = rounds
        for head, behind in (("9" * 64, True), (None, False)):  # None: the rule is not active, nothing to wait for
            rounds.head = head
            reply = open_audit_route(gateway, "work", self.request(AUDITOR, "work", dict(reports=[])))
            self.assertEqual((reply["answer"], reply.get("reading", False)), ([], behind))
            self.assertEqual(auditor.open_audit_round(self.core.head), ())
            self.assertIs(auditor._node_reading, behind)
        rounds.head = self.core.head
        self.assertFalse(rounds.reading(self.core.head))

    def test_a_served_miner_touches_only_its_own_gold(self):
        service, gateway, _ = self.door()
        self.core.mine(beacon=True)
        wire = relay_open_audits.report_wire(base.report())
        # Someone else's retained report is refused.
        with self.assertRaises(InvalidScope):
            open_audit_route(gateway, "work", self.request(AUDITOR, "work", dict(reports=[wire])))
        # So is an opening of someone else's Gold, whoever signs the request.
        opening = base.open_audit(base.report(), base.BEACON, CHALLENGER, base.sign, base.FakeCountProof(),
                                  nonce="9a" * 32)
        draft = dict(report=wire, beacon=opening.beacon, nonce=opening.nonce,
                     acknowledgement=opening.acknowledgement, opening=opening.opening)
        with self.assertRaises(InvalidScope):
            open_audit_route(gateway, "open", self.request(AUDITOR, "open", dict(opening=draft)))
        self.assertEqual(service.openings, {})

    def test_answers_need_a_drawn_author_and_its_signature(self):
        service, gateway, port = self.door()
        miner, _ = self.light_miner(port, OWNER)
        report = base.report()
        state = dict(early_proof={"blind": "00" * 32, "count_root": report.count_root}, ticket="t", report_root="r")
        miner._active = lambda: iter([(Path(self.folder) / "own.json", state, report)])
        self.core.mine(beacon=True)
        miner.open_audit_round(self.core.head)
        opening, _ = service.openings[base.REQUEST]
        audit = opening.audit

        def answers(actor, signer=None, counts=None):
            committed = opening.sampled_counts()
            result = []
            for slot in (0, 1):
                values = list(committed[slot * 4:slot * 4 + 4]) if counts is None else list(counts)
                signature = base.sign(signer or actor, audit.answer_challenge(slot, actor, tuple(map(str, values))))
                result.append(dict(slot=slot, counts=values, signature=signature))
            return dict(request=base.REQUEST, answers=result)

        # Not drawn: refused, nothing kept. (base.OUTSIDER is ranked beyond the window; STRANGER is unknown.)
        for actor in (STRANGER, base.OUTSIDER):
            with self.subTest(actor=actor), self.assertRaises(InvalidScope):
                open_audit_route(gateway, "answer", self.request(actor, "answer", answers(actor)))
        # Drawn, but the answers are signed by another key.
        with self.assertRaises(InvalidScope):
            open_audit_route(gateway, "answer", self.request(AUDITOR, "answer", answers(AUDITOR, signer=STRANGER)))
        # The miner itself never answers its own Gold.
        with self.assertRaises(InvalidScope):
            open_audit_route(gateway, "answer", self.request(OWNER, "answer", answers(OWNER)))
        self.assertEqual(service.answers, {})
        # A drawn author who counted differently: a dissent under its own name, never relayed.
        result = open_audit_route(gateway, "answer", self.request(AUDITOR, "answer", answers(AUDITOR, counts=[9, 9, 9, 9])))
        self.assertIs(result["accepted"], False)
        self.assertIn((base.REQUEST, AUDITOR), service.dissent)
        self.assertEqual(service.answers, {})
        self.assertEqual(open_audit_route(gateway, "work", self.request(AUDITOR, "work", dict(reports=[])))["answer"],
                         [], "a dissenting author is not handed the same audit again")

    def test_a_stranger_costs_no_core_call_per_identity(self):
        service, gateway, port = self.door()
        miner, _ = self.light_miner(port, OWNER)
        report = base.report()
        state = dict(early_proof={"blind": "00" * 32, "count_root": report.count_root}, ticket="t", report_root="r")
        miner._active = lambda: iter([(Path(self.folder) / "own.json", state, report)])
        self.core.mine(beacon=True)
        miner.open_audit_round(self.core.head)
        self.assertIn(base.REQUEST, service.openings)
        del self.core.calls[:]
        for index in range(50):
            stranger = "0014" + f"{index + 1:040x}"
            reply = open_audit_route(gateway, "work", self.request(stranger, "work", dict(reports=[])))
            self.assertEqual(reply["answer"], [])
        self.assertEqual([call for call in self.core.calls if call[0] == "getpgngoldauditdraw"], [],
                         "the range's draw was read once for this head; strangers are not in its ranks")
        # While the chain has too few authors everyone but the miner may answer: the stranger gets the job.
        self.core.bootstrap = True
        self.core.mine()
        reply = open_audit_route(gateway, "work", self.request(STRANGER, "work", dict(reports=[])))
        self.assertEqual(len(reply["answer"]), 1)

    def test_dissents_are_bounded(self):
        service, _, _ = self.door()
        opening = mock.Mock()
        opening.report.request = base.REQUEST
        opening.sampled_counts.return_value = (1,) * 8
        for index in range(MAX_DISSENTS + 10):
            service._record_answers(opening, [dict(counts=[2] * 4), dict(counts=[2] * 4)], f"{index:044x}")
        self.assertEqual(len(service.dissent), MAX_DISSENTS)


if __name__ == "__main__":
    unittest.main()
