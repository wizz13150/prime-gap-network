"""For its own work, a Full Node is the Full Node of Beta 130, and it serves Light Miners besides (Alex, 17 Dec 2026).

The same scenario runs in two processes: one with the engine of Beta 130, taken from git, the other with
today's, which has Light Miners connected and asking all along. For the node, its miner and its neighbours,
every call to the Core, every peer asked, every answer and every option must be the same. It covers
the five engine files that the Light Miner changed: gold_gateway_server, neighbour_relay, audit_payments,
native_work_transport and loopback_http. Nothing here starts a Core, a miner or a connection.
"""
import io
import json
import os
from pathlib import Path
import subprocess
import sys
import tarfile
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
BETA_130 = "6741a5da"
# Routes added on purpose since Beta 130: they are not in its trace. Each one is checked on its own below.
ADDED_ROUTES = {"/v1/network-index": "GET"}  # Beta 136, the network index (node_load)
FOLDERS = ("src/engine/gold", "src/engine/runtime_host", "src/protocol", "src/engine/cpu_auditor/shared_service",
           "src/engine/shared_composite")


def probe():
    """Run in a process of its own: the trace of one engine, as JSON."""
    from http import HTTPStatus
    from threading import BoundedSemaphore, Event
    from types import SimpleNamespace
    from unittest import mock
    import audit_payments
    import gold_gateway_server as server_module
    import loopback_http
    import native_work_transport as transport
    import neighbour_relay

    try:
        from light_frames import LightPeers, is_light_frame
    except ImportError:  # Beta 130
        LightPeers = None

        def is_light_frame(_payload):
            return False
    trace, light_trace = {}, {}
    LIGHT = [900, 901]  # two Light Miners connected to today's node

    def with_lights(ids):
        return LIGHT[:1] + ids + LIGHT[1:] if LightPeers and type(ids) is list and ids else ids

    def light_peers(node):
        if LightPeers:
            node.light_peers = LightPeers(node)
            for peer in LIGHT:
                assert node.light_peers._admit(peer) == (True, [])
        return node

    genesis = "551f12d3bf09cd5a48522b80be1846b2df42713422ef93602ceaf86aaa7437bd"
    peer_lists = [[], [4], [7, 8, 9], [1, "x", -1, None, 2], list(range(40))]

    # 1. Who this node treats as a neighbour: relay, audit payments, signed Work, owned audits.
    class Rpc:
        def __init__(self, ids):
            self.ids, self.calls = with_lights(ids), []

        def call(self, method, arguments=None):
            self.calls.append([method, arguments])
            if method == "getpgnworkpeers":
                return self.ids
            if method == "getpeerinfo":  # (Core lists every peer)
                return [{"id": peer, "transport_protocol_type": "v2", "session_id": "ab" * 32}
                        for peer in self.ids or () if type(peer) is int]
            raise AssertionError(method)

    def gateway(rpc=None):
        made = object.__new__(server_module.GoldGateway)
        made.genesis = genesis
        light_peers(made)
        if rpc is not None:
            made.work_signer = SimpleNamespace(rpc=rpc)
        return made

    trace["relay"], trace["payments"], trace["signed work"], trace["owned audits"] = [], [], [], []
    for ids in (*peer_lists, None, {"peers": 1}):
        rpc = Rpc(ids)
        lights = getattr(gateway(), "light_peers", None)
        options = {} if lights is None else {"neighbours": lights.neighbours}
        trace["relay"].append([neighbour_relay.RoutedTransport(rpc, None, None, **options).peers(), rpc.calls])
        if type(ids) is not list:
            continue
        rpc, asked = Rpc(ids), []
        payments = object.__new__(audit_payments.AuditPayments)
        payments.gateway, payments.signer, payments.entry = gateway(rpc), SimpleNamespace(rpc=rpc), None
        payments.gateway.supports_native_work = lambda: True
        payments._ask_native = lambda _rpc, peer, _payload: asked.append(peer)
        for ask in payments._network_peers():
            ask({})
        trace["payments"].append([asked, rpc.calls])

        rpc, pulled = Rpc(ids), []
        node = gateway(rpc)
        active = SimpleNamespace(scope="scope", authority=SimpleNamespace(rpc=rpc),
                                 pull=lambda peer, cursors: pulled.append([peer, sorted(map(str, cursors))]))
        node.ticket_assignments = SimpleNamespace(signed_active_frontier=True, active_epoch=lambda *_: active)
        node._ready_head, node.gold_lease_epoch_at = lambda *_: {"head_hash": "cd" * 32}, lambda _head: "epoch"
        node._native_active_cursors = {("scope", 1): "kept", ("old", 1): "gone"}
        node.sync_signed_active_work()
        trace["signed work"].append([pulled, rpc.calls])

        rpc, node = Rpc(ids), gateway()
        authority = SimpleNamespace(rpc=rpc, script="own", verify=None, operator_id=lambda _tip, who: "operator " + who)
        with mock.patch.object(server_module, "verify_work_peer", lambda _rpc, peer, *_a, **_k: "own" if peer == 8 else f"peer {peer}"), \
                mock.patch.object(server_module.LateAuditChallenge, "_distinct_operators", lambda pair: pair[0] != pair[1]):
            rounds = [[list(found) for found in node._owned_audit_peers(authority, "tip", "epoch", float("inf"))] for _ in range(3)]
        trace["owned audits"].append([rounds, rpc.calls])

    # 2. Every offer a neighbour, a stranger or a Light Miner can send, and its exact answer.
    routes = sorted(transport.WORK_ROUTES) + ["/v1/status", "/v1/work-identity", "/v1/owned-peer-audit-take",
                                              transport.ACTIVE_GRANTS_ROUTE, "/v1/light", "/v1/self-reservation-offer",
                                              "/v1/self-reservation", "/v1/social", "/v1/work-peers", "/v1/nothing"]
    light = {"call": "ab" * 8, "route": "/v1/status", "part": 0, "parts": 1, "data": ""}
    frames = []
    for number, (route, payload) in enumerate([(route, payload) for route in routes for payload in ({}, {"a": 1}, light)]):
        identity = f"{number:032x}"
        text = json.dumps({"id": identity, "route": route, "payload": payload}, separators=(",", ":"))
        frames.append({"peer": number % 5, "id": identity, "payload": text})
    frames += [{"peer": 1, "id": "e" * 32, "payload": text} for text in ("", "{", "[]", "null", "x" * 70000)]
    frames += [{"peer": 1, "id": "f" * 32, "payload": '{"v":"pgnrelay1","t":"inv","h":"%s","s":[10]}' % ("ab" * 32)}]
    frames += [None, {}, {"peer": -1, "id": "a" * 32, "payload": ""}, {"peer": 1, "id": "bad", "payload": ""}]

    def answering():
        node = SimpleNamespace(status=lambda: {"schema": "status"}, native_work_identity=lambda *given: {"identity": list(given)},
                               native_peer_audit_take=lambda payload: {"take": payload},
                               native_peer_active_grants=lambda payload: {"grants": payload})
        for route in sorted(transport.WORK_ROUTES):
            setattr(node, transport.POST_OPERATIONS[route], lambda payload, route=route: {"route": route, "payload": payload})
        setattr(node, transport.POST_OPERATIONS["/v1/planned-report"], lambda _payload: {"long": "x" * 70000})
        return node

    for name, slots in (("offers", 4), ("offers, no free slot", 0)):
        for relayed in (False, True):
            waiting, sent, stop, submitted = [], [], Event(), []
            for frame in frames:
                asked = frame and is_light_frame(frame.get("payload"))
                if not asked and LightPeers:  # a Light Miner asks between two offers of the neighbours
                    identity = f"c{len(waiting):031x}"
                    waiting.append({"peer": LIGHT[len(waiting) % 2], "id": identity, "payload": json.dumps(
                        {"id": identity, "route": "/v1/light", "payload": light}, separators=(",", ":"))})
                waiting.append(frame)

            class Core:
                def call(self, method, arguments=None):
                    if method == "pgnworkpoll":
                        if waiting:
                            return waiting.pop(0)
                        stop.set()
                        return None
                    if method == "pgnworksend":
                        sent.append(arguments)
                        return True
                    return [{"id": peer, "transport_protocol_type": "v2", "session_id": "ab" * 32} for peer in range(5)]

            server = object.__new__(server_module.GoldGatewayServer)
            server.gateway = answering()
            light_peers(server.gateway)
            server.gateway.work_signer = SimpleNamespace(rpc=Core())
            server.relay = SimpleNamespace(offer=lambda *given: json.dumps(given)) if relayed else None
            server.slots = BoundedSemaphore(4)


            def submit(function, *given):
                submitted.append(given[2])
                function(*given)
            server.executor = SimpleNamespace(submit=submit)
            for _ in range(4 - slots):
                server.slots.acquire()
            server._poll_native_work(stop)
            lights = getattr(server.gateway, "light_peers", None)
            if lights is not None:
                lights._pool.shutdown()
            # The questions on the Light Miners' own route are theirs; all the others must be answered as before.
            theirs = {frame["id"] for frame in frames if frame and '"/v1/light"' in frame.get("payload", "")}
            mine = [item for item in sent if item[1] not in theirs and not item[1].startswith("c")]
            trace[f"{name}, relay {relayed}"] = [mine, [item for item in submitted if item not in theirs], server.slots._value]
            light_trace[f"{name}, relay {relayed}"] = [len([item for item in sent if item[1].startswith("c")]),
                                                       len([item for item in submitted if item.startswith("c")])]

    # 3. The longest question accepted on every HTTP route.
    trace["limits"] = {}
    for archive in (False, True):
        for chain in (genesis, "7fb1c946a860bba3202a2ff1624bc13eb957d6221a73b168dd216cd2ccdb870b", None):
            for path, method in sorted(loopback_http.ROUTES.items()):
                if path in ADDED_ROUTES:
                    continue
                handler = object.__new__(loopback_http._Handler)
                handler.requestline, handler.client_address = f"{method} {path} HTTP/1.1", ("127.0.0.1", 1)
                values = {"Host": ["here"], "Content-Length": ["5"]}
                handler.headers = SimpleNamespace(defects=(), get_all=lambda name, default=None: values.get(name, default))
                handler.server = SimpleNamespace(gateway=SimpleNamespace(archive_free_gold=archive, genesis=chain),
                                                 expected_host="here", server_port=1)
                seen = []
                handler._read_body = lambda _lengths, limit: seen.append(limit)
                handler._error = lambda *given: seen.append([str(item) for item in given])
                handler._route()
                trace["limits"][f"{archive} {str(chain)[:8]} {method} {path}"] = seen

    # 4. The gateway and the server that Horizon's own command line builds.
    class Node(SimpleNamespace):
        def __getattr__(self, name):  # what main() reads from its gateway; what it sets is in vars()
            if name.startswith("__"):
                raise AttributeError(name)
            return lambda *_given, **_options: None

    trace["launch"] = []
    for extra in ([], ["--owned"], ["--owned", "--neighbour-relay"]):
        built, calls = {}, []

        class Server:
            def __init__(self, _gateway, _tls, *given, **options):
                built["server"] = [list(given), options]

            __enter__ = lambda self: self
            __exit__ = lambda self, *_: None

            def serve_forever(self, **options):
                built["served"] = [options, {name: value for name, value in vars(self).items()}]

        def call(method, *given):
            calls.append([method, [str(item) for item in given]])
            helps = "successor_plan successor_approvals gold_rosettes early_gold_audits assigned_ticket branch_availability"
            return {"help": helps, "listwallets": ["horizon-work"]}.get(method)

        def made(*_given, **options):
            built["gateway"] = sorted(options)
            return node
        node = Node(light_door=None)
        rpc = mock.Mock()
        rpc.call.side_effect = call
        names = ("CoreEarlyAuditIssuer", "OpenTicketAssignments", "EarlyGoldChallengeBroker", "ChallengeStore",
                 "FirstGoldLeaseHandover", "Thread")
        patches = [mock.patch.object(server_module, name) for name in names]
        patches += [mock.patch.object(server_module, "CoreRpc", return_value=rpc), mock.patch.object(server_module.ssl, "SSLContext"),
                    mock.patch.object(server_module, "GoldGateway", made), mock.patch.object(server_module, "GoldGatewayServer", Server),
                    mock.patch.object(server_module, "renew_owned_certificate", return_value=False),
                    mock.patch("relay_open_audits.production_open_audit_options", return_value={})]
        with tempfile.TemporaryDirectory() as folder:
            for patch in patches:
                patch.start()
            try:
                code = server_module.main(["--genesis", genesis, "--rpc-port", "1", "--cookie", "c", "--state-root", folder,
                                           "--tls-cert", "a", "--tls-key", "b", "--port", "1", "--early-audit-wallet",
                                           "horizon-work", "--early-audit-address", "pgn1x", *extra])
            except SystemExit as stop:
                code = f"exit {stop.code}"
            finally:
                mock.patch.stopall()
        light_trace.setdefault("door", []).append([node.light_door is not None, "light_peers" in vars(node)])
        built.update(code=code, calls=calls, node=sorted(set(vars(node)) - {"light_peers"}))
        trace["launch"].append(built)
    print(json.dumps([trace, light_trace], sort_keys=True, default=lambda value: value.value if isinstance(value, HTTPStatus) else type(value).__name__))


class Beta130(unittest.TestCase):
    maxDiff = 2000

    @classmethod
    def setUpClass(cls):
        found = subprocess.run(["git", "-C", str(ROOT), "archive", BETA_130, "src/engine", "src/protocol"], capture_output=True)
        if found.returncode:
            raise unittest.SkipTest("Beta 130 is not in this copy of the repository")
        with tempfile.TemporaryDirectory(prefix="pgn-beta130-", ignore_cleanup_errors=True) as folder:
            with tarfile.open(fileobj=io.BytesIO(found.stdout)) as archive:
                archive.extractall(folder, filter="data")
            cls.before, cls.now = cls.trace(Path(folder)), cls.trace(ROOT)

    @staticmethod
    def trace(root):
        folders = [str(root / folder) for folder in FOLDERS]
        others = [path for path in sys.path if path and not Path(path).resolve().is_relative_to(ROOT)]
        script = (f"import runpy, sys; sys.path[:0] = {folders!r}; import gold_gateway_server as module; "
                  f"assert module.__file__.startswith({folders[0]!r}), module.__file__; "
                  f"runpy.run_path({str(Path(__file__).resolve())!r})['probe']()")
        done = subprocess.run([sys.executable, "-B", "-c", script], capture_output=True, timeout=120, cwd=tempfile.gettempdir(),
                              env={**os.environ, "PYTHONPATH": os.pathsep.join(others), "PYTHONHASHSEED": "0"})
        if done.returncode:
            raise AssertionError(done.stderr.decode("utf-8", "replace")[-3000:])
        return json.loads(done.stdout.splitlines()[-1])

    def test_the_same_trace(self):
        (before, _), (now, _) = self.before, self.now
        self.assertEqual(sorted(before), sorted(now))
        for part in before:
            with self.subTest(part):
                self.assertEqual(before[part], now[part])

    def test_the_scenario_really_ran(self):
        now, _ = self.now
        self.assertEqual(now["relay"][2][0], [7, 8, 9])
        self.assertEqual(now["payments"][2][0], [7, 8, 9])
        self.assertEqual(now["payments"][4][0], list(range(len(now["payments"][4][0]))), "no neighbour lost its turn")
        self.assertEqual([peer for peer, _ in now["signed work"][2][0]], [7, 8, 9])
        self.assertEqual([peer for peer, _, _ in now["owned audits"][2][0][0]], [7, 9])
        answers, submitted, free = now["offers, relay True"]
        self.assertGreater(len(answers), 50)
        self.assertGreater(len(submitted), 50)
        self.assertEqual(free, 4)
        self.assertEqual([launch["code"] for launch in now["launch"]], [0] * 3)
        self.assertTrue(all("served" in launch for launch in now["launch"]))

    def test_light_miners_are_served_besides(self):
        (_, before), (_, now) = self.before, self.now
        for part in ("offers, relay True", "offers, relay False", "offers, no free slot, relay True", "offers, no free slot, relay False"):
            self.assertEqual(before[part], [0, 0])
            answered, in_the_nodes_slots = now[part]
            self.assertGreater(answered, 50, "each question got its answer, even with the node's slots all taken")
            self.assertEqual(in_the_nodes_slots, 0, "never in a slot of the node's miner or neighbours")
        # Every full node that Horizon launches (--owned), without any setting; never a gateway that is not its own.
        self.assertEqual(now["door"], [[False, False], [True, True], [True, True]])
        self.assertEqual(before["door"], [[False, False]] * 3)


if __name__ == "__main__":
    unittest.main()
