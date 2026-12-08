"""The two Gold issuers can trade their audit payment votes, and say so when they cannot.

On 7 December 2026 no audit payment was made after block 96. The Gold plan had two keys, so a payment needs both
votes. ALEX sent its vote to WIZZ through wizz:8443, whose relay allowlist predates the vote route and answered 404.
WIZZ could reach ALEX only through a gateway.json placed beside one engine; the next engine swap (02:15, block 99)
dropped it. Both failures were swallowed, so 1,000 tPGN stayed in the pot without a single log line.

Run against another copy of the engine: PGN_GOLD_SOURCE=<folder> python test_audit_payment_votes_reach_peer.py
"""
from base64 import b64encode
from hashlib import sha256
import importlib.util
import json
import os
from pathlib import Path
import sys
import tempfile
from types import SimpleNamespace
import unittest
from unittest import mock

ROOT = Path(__file__).resolve().parents[1]
SOURCE = Path(os.environ.get("PGN_GOLD_SOURCE") or ROOT / "src/engine/gold")
sys.path[:0] = [str(SOURCE), str(SOURCE.parents[1] / "protocol"), str(SOURCE.parent / "runtime_host")]

import audit_payments  # noqa: E402
from light_gateway import HeadChanged  # noqa: E402
import light_work_client as client_module  # noqa: E402

GENESIS = client_module.PRIVATE_FRESH_GOLD_GENESIS
ALEX, WIZZ = "0014" + "4c" * 20, "0014" + "1f" * 20
WIZZ_ENDPOINT = ("wizz.example", 8443, "b5" * 32)


def public_routes():
    """The allowlist of the relay deployed in front of WIZZ's issuer."""
    path = ROOT / "tools/horizon-work-recovery/pgn-work-public-current.py"
    spec = importlib.util.spec_from_file_location("pgn_work_public_current", path)
    relay = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(relay)
    return {(method, route): limit for method, route, limit in relay.PUBLIC_ROUTES}


def signature(actor, challenge):
    return b64encode(sha256((actor + challenge).encode()).digest()).decode()


class Node:
    """One issuer with its own key, its own Core view and its own payment loop."""

    def __init__(self, folder, script, peers):
        self.head = {"genesis": GENESIS, "head_hash": "a" * 64, "head_height": 177, "ready": True}
        self.staged = []
        signer = SimpleNamespace(script=script, sign=signature, rpc=None,
                                 verify=lambda actor, sig, challenge: sig == signature(actor, challenge))
        gateway = SimpleNamespace(genesis=GENESIS, work_signer=signer, _head=lambda: dict(self.head), _call=None,
                                  gold_settlement=SimpleNamespace(database=str(Path(folder) / "publications.sqlite")))
        self.payments = audit_payments.AuditPayments(gateway, peers=lambda: peers)

    def refresh(self):
        if self.payments.round is not None:
            self.payments.round.next_share = 0.0  # The test does not wait for the retry delay.
        self.payments.refresh()

    @property
    def votes(self):
        return set(self.payments.round.votes)


def through_relay(node, routes):
    """POST the votes as wizz:8443 does: the relay drops routes it does not list."""
    def send(payload):
        if ("POST", audit_payments.ROUTE) not in routes:
            raise client_module.WorkConnectionError("Work service returned HTTP 404").at(
                WIZZ_ENDPOINT, audit_payments.ROUTE, 404)
        try:
            reply = node.payments.exchange(json.loads(json.dumps(payload)))
        except HeadChanged:
            raise client_module.WorkHeadChanged("The requested Gold head changed").at(
                WIZZ_ENDPOINT, audit_payments.ROUTE, 409) from None
        return json.loads(json.dumps(reply))
    return send


class AuditPaymentVotesTest(unittest.TestCase):
    def setUp(self):
        self.folder = tempfile.TemporaryDirectory()
        self.addCleanup(self.folder.cleanup)
        proposal = lambda _call, parent: SimpleNamespace(genesis=GENESIS, parent=parent, page=0,
                                                         approval_work="57" * 32)
        staged = []

        def prepare(_call, parent, approve, verify, path):
            votes = approve(GENESIS, parent, "57" * 32, (WIZZ, ALEX))
            staged.append((path, parent, frozenset(votes)))
            return True

        self.staged = staged
        for name, value in (("native_proposal", proposal), ("active_actors", lambda _call, _parent: (WIZZ, ALEX)),
                            ("prepare_at_head", prepare)):
            patcher = mock.patch.object(audit_payments, name, value)
            patcher.start()
            self.addCleanup(patcher.stop)

    def pair(self, routes):
        wizz_peers = []  # WIZZ's copied engine had no gateway.json and the Cores no Work transport.
        wizz = Node(Path(self.folder.name) / "wizz", WIZZ, wizz_peers)
        alex = Node(Path(self.folder.name) / "alex", ALEX, [through_relay(wizz, routes)])
        return alex, wizz

    def test_the_deployed_relay_carries_the_vote_route(self):
        routes = public_routes()
        self.assertIn(("POST", audit_payments.ROUTE), routes)
        self.assertGreaterEqual(routes["POST", audit_payments.ROUTE], 4096)

    def test_without_the_route_no_payment_and_the_reason_is_logged_once(self):
        routes = public_routes()
        del routes["POST", audit_payments.ROUTE]  # The allowlist running on WIZZ since 5 December.
        alex, wizz = self.pair(routes)
        with self.assertLogs(level="WARNING") as logs:
            for height in (177, 178):
                for node in (wizz, alex):
                    node.head.update(head_hash=f"{height:064x}", head_height=height)
                    node.refresh()
                    node.refresh()
        self.assertEqual(self.staged, [])
        self.assertEqual((alex.votes, wizz.votes), ({ALEX}, {WIZZ}))
        refused = [line for line in logs.output if "HTTP 404" in line]
        alone = [line for line in logs.output if "no peer was found" in line]
        self.assertEqual(len(refused), 1, logs.output)  # Once, not at every Gold.
        self.assertIn("wizz.example:8443", refused[0])
        self.assertIn("missing 1 of its votes", refused[0])
        self.assertEqual(len(alone), 1, logs.output)

    def test_with_the_route_both_issuers_stage_the_payment(self):
        alex, wizz = self.pair(public_routes())
        alex.refresh()  # WIZZ has not computed this head yet: a 409 is not a fault.
        self.assertEqual(alex.votes, {ALEX})
        wizz.refresh()
        alex.refresh()
        wizz.refresh()
        self.assertEqual((alex.votes, wizz.votes), ({ALEX, WIZZ}, {ALEX, WIZZ}))
        self.assertEqual(sorted(Path(path).parent.name for path, _, _ in self.staged), ["alex", "wizz"])
        self.assertTrue(all(votes == {ALEX, WIZZ} and parent == "a" * 64 for _, parent, votes in self.staged))

    def test_a_peer_not_yet_at_the_head_is_not_reported(self):
        alex, wizz = self.pair(public_routes())
        with mock.patch.object(audit_payments.logging, "warning") as warning:
            alex.refresh()
        warning.assert_not_called()

    def test_entry_points_survive_an_engine_swap(self):
        data = Path(self.folder.name) / "work-issuer"
        data.mkdir()
        self.assertFalse((Path(sys.executable).parent / "gateway.json").exists())
        self.assertIsNone(audit_payments.entry_gateways(GENESIS, data))
        entry = {"schema": "PGN_HORIZON_LIGHT_GATEWAY_V1", "genesis": GENESIS,
                 "origin": "https://wizz.example:8443", "pin": "b5" * 32,
                 "fallbacks": [{"origin": "https://alex.example:8443", "pin": "de" * 32}]}
        (data / "gateway.json").write_text(json.dumps(entry), encoding="ascii")
        client = audit_payments.entry_gateways(GENESIS, data)
        self.assertEqual([gateway[:2] for gateway in client._gateways],
                         [("wizz.example", 8443), ("alex.example", 8443)])
        self.assertIsNone(audit_payments.entry_gateways("0" * 63 + "1", data))  # Another network's entry points.
        # An issuer-free release publishes no entry point: nothing to use, and no warning.
        (data / "gateway.json").write_text(json.dumps({"schema": "PGN_HORIZON_LIGHT_GATEWAY_V1", "genesis": GENESIS}),
                                           encoding="ascii")
        with self.assertNoLogs(level="WARNING"):
            self.assertIsNone(audit_payments.entry_gateways(GENESIS, data))


if __name__ == "__main__":
    unittest.main()
