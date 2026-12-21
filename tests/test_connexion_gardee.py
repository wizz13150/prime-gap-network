"""A Light Miner keeps its TLS connection to its node open (HTTP keep-alive), as pool miners do.

Bench 52 (21 Dec 2026): 1,538 status questions a minute for 25 miners, each one a new TCP and TLS handshake. The node
now parks an idle connection outside its worker pool and answers its next request on it; the miner sends its next
question on the connection it kept, and opens a new one once if the node closed the kept one meanwhile.
"""

from http.client import HTTPSConnection
from pathlib import Path
import shutil
import socket
import ssl
import subprocess
import sys
import json
import tempfile
import threading
import time
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parent))
import test_audit_jamais_double  # noqa: F401  (the engine path)
import gold_gateway_server as gs
import light_work_client as lwc
from loopback_http import _Handler

OPENSSL = shutil.which("openssl")


class Handler(_Handler):
    def do_GET(self):
        self._send_json(200, {"answer": self.path, "connection": id(self.request)})


class Gateway:
    """A node whose head the test moves: status() as light_gateway's, tip_listeners as watch_head wakes them."""

    def __init__(self):
        self.head, self.tip_listeners = "aa" * 32, []

    def status(self):
        return {"schema": "PGN_LIGHT_STATUS_V1", "head_hash": self.head, "head_height": 1, "ready": True}

    def new_block(self, head):
        self.head = head
        for listener in list(self.tip_listeners):
            listener()


class Server(gs._PooledTlsServer):
    def __init__(self, tls, workers=2):
        self.accepted = 0
        super().__init__(("127.0.0.1", 0), Handler)
        self.tls, self.gateway = tls, Gateway()
        self._pool(workers, "test-keep")
        self.head_room = gs._HeadRoom(self, self.gateway)

    def process_request(self, request, address):
        self.accepted += 1
        super().process_request(request, address)


@unittest.skipIf(OPENSSL is None, "openssl is needed for a test certificate")
class KeptConnections(unittest.TestCase):

    def setUp(self):
        folder = Path(tempfile.mkdtemp())
        self.addCleanup(shutil.rmtree, folder, True)
        config = folder / "openssl.cnf"
        config.write_text("[req]\ndistinguished_name=dn\nprompt=no\n[dn]\nCN=localhost\n", encoding="ascii")
        subprocess.run([OPENSSL, "req", "-x509", "-newkey", "rsa:2048", "-nodes", "-days", "2", "-config", str(config),
                        "-keyout", str(folder / "k.pem"), "-out", str(folder / "c.pem")], check=True,
                       capture_output=True, timeout=30)
        tls = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        tls.load_cert_chain(str(folder / "c.pem"), str(folder / "k.pem"))
        self.server = Server(tls)
        thread = threading.Thread(target=self.server.serve_forever, kwargs={"poll_interval": 0.05}, daemon=True)
        thread.start()
        self.addCleanup(lambda: (self.server.shutdown(), self.server.server_close(), thread.join(3)))
        self.client = ssl.create_default_context()
        self.client.check_hostname, self.client.verify_mode = False, ssl.CERT_NONE

    def connect(self):
        connection = HTTPSConnection("127.0.0.1", self.server.server_address[1], timeout=5, context=self.client)
        self.addCleanup(connection.close)
        return connection

    def ask(self, connection, path="/v1/status"):
        connection.request("GET", path)
        with connection.getresponse() as reply:
            self.assertEqual(reply.status, 200)
            self.assertFalse(reply.will_close, "the node keeps the connection open")
            return reply.read()

    def test_many_questions_on_one_connection(self):
        connection = self.connect()
        for n in range(20):
            self.assertIn(f"/q{n}".encode(), self.ask(connection, f"/q{n}"))
        self.assertEqual(self.server.accepted, 1, "one TCP and TLS handshake for twenty questions")

    def test_idle_connections_hold_no_worker(self):
        idle = [self.connect() for _ in range(3 * self.server.pool_size)]
        for connection in idle:
            self.ask(connection)
        time.sleep(0.2)
        started = time.perf_counter()
        self.ask(self.connect())
        self.assertLess(time.perf_counter() - started, 1.0, "a new miner is answered at once")
        for connection in idle:
            self.ask(connection)  # and every parked one still is

    def test_a_connection_idle_too_long_is_closed(self):
        with patch.object(gs, "PARK_IDLE_SECONDS", 0.3):
            connection = self.connect()
            self.ask(connection)
            time.sleep(1.6)
            with self.assertRaises(OSError):
                self.ask(connection)

    def next_head(self, connection, after):
        connection.request("POST", "/v1/status-next", body=json.dumps({"after": after}),
                           headers={"Content-Type": "application/json"})
        with connection.getresponse() as reply:
            self.assertEqual(reply.status, 200)
            self.assertFalse(reply.will_close)
            return json.loads(reply.read())["head_hash"]

    def test_a_new_block_is_pushed_at_once(self):
        connection, answer = self.connect(), []
        asked = threading.Thread(target=lambda: answer.append((self.next_head(connection, "aa" * 32),
                                                               time.perf_counter())))
        asked.start()
        time.sleep(0.5)
        self.assertEqual(answer, [], "held while the head does not move")
        moved = time.perf_counter()
        self.server.gateway.new_block("bb" * 32)
        asked.join(3)
        self.assertEqual(answer[0][0], "bb" * 32)
        self.assertLess(answer[0][1] - moved, 0.1, "pushed within milliseconds of the block")
        self.assertIn(b"/again", self.ask(connection, "/again"), "and the connection is kept")

    def test_a_head_already_moved_is_answered_at_once(self):
        started = time.perf_counter()
        self.assertEqual(self.next_head(self.connect(), "cc" * 32), "aa" * 32)
        self.assertLess(time.perf_counter() - started, 1.0)

    def test_without_a_block_the_status_comes_back_after_the_hold(self):
        with patch.object(gs, "HEAD_HOLD_SECONDS", 0.5):
            started = time.perf_counter()
            self.assertEqual(self.next_head(self.connect(), "aa" * 32), "aa" * 32)
            self.assertLess(time.perf_counter() - started, 1.5)

    def test_held_questions_hold_no_worker(self):
        held = [self.connect() for _ in range(3 * self.server.pool_size)]
        for connection in held:
            self.ask(connection)  # each miner connected once (a burst of new handshakes beyond the pool is refused)
        answers = []
        threads = [threading.Thread(target=lambda c=c: answers.append(self.next_head(c, "aa" * 32))) for c in held]
        for thread in threads:
            thread.start()
        time.sleep(0.5)
        started = time.perf_counter()
        self.ask(self.connect())
        self.assertLess(time.perf_counter() - started, 1.0, "another miner is answered at once")
        self.server.gateway.new_block("dd" * 32)
        for thread in threads:
            thread.join(3)
        self.assertEqual(answers, ["dd" * 32] * len(held))

    def test_a_client_asking_to_close_is_closed(self):
        connection = self.connect()
        connection.request("GET", "/v1/status", headers={"Connection": "close"})
        with connection.getresponse() as reply:
            self.assertTrue(reply.will_close)
            reply.read()


class MinerKeepsItsConnection(unittest.TestCase):

    def client(self):
        client = lwc.LightWorkClient.__new__(lwc.LightWorkClient)
        client._tls_lock, client._kept_connections = threading.Lock(), {}
        return client

    def test_a_kept_connection_is_used_again_with_the_same_context(self):
        client, context, other = self.client(), object(), object()
        connection = type("C", (), {"sock": object(), "close": lambda self: None})()
        client._keep_connection("door", context, connection)
        self.assertIsNone(client._kept_connection("door", other), "another TLS context opens its own")
        client._keep_connection("door", context, connection)
        self.assertIs(client._kept_connection("door", context), connection)
        self.assertIsNone(client._kept_connection("door", context), "taken: one exchange at a time on it")

    def test_an_old_connection_is_closed_not_used(self):
        client, context, closed = self.client(), object(), []
        connection = type("C", (), {"sock": object(), "close": lambda self: closed.append(1)})()
        client._keep_connection("door", context, connection)
        with patch.object(lwc, "CONNECTION_IDLE_SECONDS", -1):
            self.assertIsNone(client._kept_connection("door", context))
        self.assertEqual(closed, [1])

    def test_at_most_a_few_per_node(self):
        client, context = self.client(), object()
        for _ in range(lwc.CONNECTIONS_KEPT + 3):
            client._keep_connection("door", context, type("C", (), {"sock": 1, "close": lambda self: None})())
        self.assertEqual(len(client._kept_connections["door"]), lwc.CONNECTIONS_KEPT)

    def test_the_pushed_status_is_read_without_an_exchange(self):
        client, calls = self.client(), []
        client._exchange_once = lambda *a: calls.append(a) or {"head_hash": "aa" * 32, "status_next": True}
        with patch.object(lwc.LightWorkClient, "_head_watcher", lambda self, endpoint: None):
            first = client._exchange_at("door", "GET", "/v1/status", "s", None)
            second = client._exchange_at("door", "GET", "/v1/status", "s", None)
        self.assertEqual(first, second)
        self.assertEqual(len(calls), 1, "the second status is the pushed one")
        with patch.object(lwc, "PUSHED_FRESH_SECONDS", -1):
            client._exchange_at("door", "GET", "/v1/status", "s", None)
        self.assertEqual(len(calls), 2, "a push older than its hold is not trusted")

    def test_a_node_without_push_is_asked_as_before(self):
        client, calls = self.client(), []
        client._exchange_once = lambda *a: calls.append(a) or {"head_hash": "aa" * 32}
        for _ in range(3):
            client._exchange_at("door", "GET", "/v1/status", "s", None)
        self.assertEqual(len(calls), 3)

    def test_a_connection_the_node_closed_is_opened_again_once(self):
        client, calls = self.client(), []

        def once(endpoint, method, route, schema, payload, reuse):
            calls.append(reuse)
            if reuse:
                raise lwc._StaleConnection()
            return {"ok": True}
        client._exchange_once = once
        self.assertEqual(client._exchange_at("door", "GET", "/v1/status", "s", None), {"ok": True})
        self.assertEqual(calls, [True, False])


if __name__ == "__main__":
    unittest.main()
