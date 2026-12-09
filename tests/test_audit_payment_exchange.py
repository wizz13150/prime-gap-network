"""Audit payment votes are traded safely with any node.

audit_payments.AuditPayments.exchange answers other nodes on /v1/audit-payment-votes, and
_share asks them in turn. These tests check that only a vote from a plan actor, with a
canonical signature over the payment computed HERE, is kept; that a vote is never replaced;
that the two-thirds threshold is exact; and that absent or faulty peers never stop the
share round, while a refused route is reported once.
(Code audit I13: audit_payments had no direct test.)

Run against another copy of the engine: PGN_GOLD_SOURCE=<folder> python test_audit_payment_exchange.py
"""
from base64 import b64encode
import logging
import os
from pathlib import Path
import sys
import tempfile
import unittest

SOURCE = Path(os.environ.get("PGN_GOLD_SOURCE") or Path(__file__).resolve().parents[1] / "src/engine/gold")
sys.path[:0] = [str(SOURCE), str(SOURCE.parents[1] / "protocol"), str(SOURCE.parent / "runtime_host")]

import audit_payments  # noqa: E402
from audit_payments import MAX_SHARED_VOTES, SCHEMA, AuditPayments, PaymentRound, _refusal  # noqa: E402
from light_gateway import HeadChanged, InvalidScope  # noqa: E402

HEAD = {"head_hash": "22" * 32, "ready": True}
ACTORS = tuple("0014" + f"{index:02x}" * 20 for index in range(1, 8))  # 7 actors: 5 votes complete a round


def signature(actor, challenge):
    return b64encode(f"{actor}|{challenge}".encode()).decode()


class Signer:
    script = ACTORS[0]

    def sign(self, actor, challenge):
        return signature(actor, challenge)

    def verify(self, actor, value, challenge):
        return value == signature(actor, challenge)


class Proposal:
    genesis = "11" * 32
    approval_work = "33" * 32
    parent = HEAD["head_hash"]
    page = 0


class Payments(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        gateway = type("Gateway", (), {"work_signer": Signer(), "genesis": Proposal.genesis,
                                       "gold_settlement": type("S", (), {"database": str(Path(folder.name) / "g.sqlite")})()})()
        self.peer_list = []
        self.payments = AuditPayments(gateway, peers=lambda: iter(self.peer_list))
        self.round = PaymentRound(HEAD, Proposal(), ACTORS)
        self.payments.round = self.round

    def vote(self, actor):
        return signature(actor, self.round.challenge(actor))

    # Answering other nodes.

    def test_a_chain_whose_core_pays_alone_gathers_no_vote(self):
        # 10 December 2026 testnet (ledger_audit_pay): Core computes the pay and adds it to the Gold
        # block. The node asks Core nothing, signs nothing, asks no peer and stages no payment file.
        frontier = "27fef3c54116e76f87e0060df9af1cab3126dfba47673e173e89176feabfa5d2"
        asked = []
        gateway = self.payments.gateway
        gateway.genesis = frontier
        gateway._head = lambda: asked.append("head") or HEAD
        gateway._call = lambda *call: asked.append(call)
        self.peer_list.append(lambda payload: asked.append(payload))
        self.payments.round = None
        self.payments.refresh()
        self.assertEqual(asked, [])
        self.assertIsNone(self.payments.round)
        self.assertFalse(self.payments.path.exists())
        # On the Beta 71 chain the same node still opens its round.
        gateway.genesis = "1042aed3beff69a19b9aad347c404fb6a3ce7517b69df7f3a7ea67c1369254c5"
        audit_payments_native = audit_payments.native_proposal
        audit_payments.native_proposal = lambda call, head: None
        self.addCleanup(setattr, audit_payments, "native_proposal", audit_payments_native)
        self.payments.refresh()
        self.assertEqual(asked, ["head"])
        self.assertTrue(self.payments.round is not None and self.payments.round.staged)

    def test_malformed_exchanges_are_refused(self):
        for payload in (None, [], {"head_hash": HEAD["head_hash"]}, {"votes": {}},
                        {"head_hash": "x", "votes": {}}, {"head_hash": HEAD["head_hash"], "votes": []},
                        {"head_hash": HEAD["head_hash"], "votes": {}, "extra": 1},
                        {"head_hash": HEAD["head_hash"], "votes": {str(i): "x" for i in range(MAX_SHARED_VOTES + 1)}}):
            with self.subTest(payload=str(payload)[:40]), self.assertRaises(InvalidScope):
                self.payments.exchange(payload)

    def test_another_head_is_not_computed_here(self):
        with self.assertRaises(HeadChanged):
            self.payments.exchange({"head_hash": "44" * 32, "votes": {}})
        self.payments.round = None
        with self.assertRaises(HeadChanged):
            self.payments.exchange({"head_hash": HEAD["head_hash"], "votes": {}})

    def test_a_good_vote_is_kept_and_returned(self):
        actor = ACTORS[1]
        answer = self.payments.exchange({"head_hash": HEAD["head_hash"], "votes": {actor: self.vote(actor)}})
        self.assertEqual(answer["schema"], SCHEMA)
        self.assertEqual(answer["head_hash"], HEAD["head_hash"])
        self.assertEqual(answer["votes"], {actor: self.vote(actor)})

    def test_votes_from_strangers_or_over_another_payment_are_ignored(self):
        stranger = "0014" + "ee" * 20
        other = PaymentRound(HEAD, type("P", (Proposal,), {"approval_work": "55" * 32})(), ACTORS)
        votes = {stranger: signature(stranger, self.round.challenge(stranger)),
                 ACTORS[2]: signature(ACTORS[2], other.challenge(ACTORS[2]))}
        with self.assertLogs(level=logging.WARNING):
            self.payments.exchange({"head_hash": HEAD["head_hash"], "votes": votes})
        self.assertEqual(self.round.votes, {})

    def test_a_kept_vote_is_never_replaced(self):
        actor = ACTORS[1]
        self.round.votes[actor] = "kept"
        self.payments.exchange({"head_hash": HEAD["head_hash"], "votes": {actor: self.vote(actor)}})
        self.assertEqual(self.round.votes[actor], "kept")

    def test_a_non_canonical_signature_is_refused(self):
        for value in ("", "!", "AAA", 5):
            with self.subTest(value=value), self.assertRaises(InvalidScope):
                self.payments.exchange({"head_hash": HEAD["head_hash"], "votes": {ACTORS[1]: value}})

    # The threshold.

    def test_two_thirds_plus_one(self):
        for count, actors, complete in ((4, 7, False), (5, 7, True), (2, 3, False), (3, 3, True), (1, 1, True),
                                        (0, 0, True), (2, 2, True), (1, 2, False)):
            with self.subTest(votes=count, actors=actors):
                current = PaymentRound(HEAD, Proposal(), ACTORS[:actors])
                current.votes = {actor: "v" for actor in ACTORS[:count]}
                self.assertIs(current.complete, complete)

    # Asking other nodes.

    def test_faulty_peers_do_not_stop_the_round(self):
        good_actor = ACTORS[3]

        def raises(error):
            def peer(payload):
                raise error
            return peer

        self.peer_list = [raises(OSError("down")), raises(KeyError("x")), lambda payload: [],
                          lambda payload: {"head_hash": HEAD["head_hash"], "votes": []},
                          raises(RuntimeError("core")), raises(TimeoutError("slow")),
                          lambda payload: {"head_hash": HEAD["head_hash"], "votes": {good_actor: self.vote(good_actor)}}]
        with self.assertLogs(level=logging.WARNING):
            self.payments._share(self.round)
        self.assertIn(good_actor, self.round.votes)

    def test_a_reply_for_another_head_is_not_read(self):
        actor = ACTORS[3]
        self.peer_list = [lambda payload: {"head_hash": "44" * 32, "votes": {actor: self.vote(actor)}}]
        self.payments._share(self.round)
        self.assertEqual(self.round.votes, {})

    def test_the_request_carries_at_most_the_shared_limit(self):
        seen = []
        self.round.votes = {f"actor{index}": "v" for index in range(MAX_SHARED_VOTES + 5)}
        self.peer_list = [lambda payload: seen.append(payload) or {"head_hash": "44" * 32}]
        self.payments._share(self.round)
        self.assertEqual(len(seen[0]["votes"]), MAX_SHARED_VOTES)

    def test_a_refused_route_is_reported_once(self):
        def refused(payload):
            raise ValueError("The peer has no audit payment votes at this head")
        self.peer_list = [refused]
        with self.assertLogs(level=logging.WARNING) as logs:
            self.payments._share(self.round)
        self.assertIn("no peer took the votes", logs.output[0])
        with self.assertNoLogs(level=logging.WARNING):
            self.payments._share(self.round)

    def test_no_peer_at_all_is_reported(self):
        with self.assertLogs(level=logging.WARNING) as logs:
            self.payments._share(self.round)
        self.assertIn("no peer was found", logs.output[0])

    def test_retries_back_off(self):
        delays = []
        for _ in range(12):
            before = audit_payments.monotonic()
            self.payments._share(self.round)
            delays.append(self.round.next_share - before)
        self.assertLess(delays[0], delays[3])
        self.assertLessEqual(max(delays), audit_payments.MAX_RETRY_SECONDS * 1.5 + 1)


class Refusal(unittest.TestCase):
    def test_not_yet_at_this_head_is_silent(self):
        self.assertIsNone(_refusal(HeadChanged("x")))
        error = ValueError("x")
        error.observation = {"http_status": 409}
        self.assertIsNone(_refusal(error))

    def test_a_refusal_names_where(self):
        error = ValueError("route refused")
        error.observation = {"http_status": 404, "host": "wizz", "port": 8443}
        self.assertEqual(_refusal(error), "wizz:8443 route refused")
        self.assertEqual(_refusal(TimeoutError()), "TimeoutError")


if __name__ == "__main__":
    unittest.main(verbosity=1)
