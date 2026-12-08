"""A Work peer's identity is checked strictly, and a hostile peer can never stop discovery.

Every few seconds a gateway asks each Core peer, on port 30330, for its signed Work
identity (gold_work_identity.probe_native_work_peer). Anyone who connects to the Core
appears in that list, so the reply is hostile input. These tests check:
  - verified_identity accepts exactly one signed shape and refuses every other one;
  - a reply that is not a JSON object, or is nested too deep, or too long, is refused
    with None (before the fix, [] raised AttributeError and killed the discovery thread);
  - the discovery thread survives any error from one round.
(Code audit I13: gold_work_identity had no test.)

Run against another copy of the engine: PGN_GOLD_SOURCE=<folder> python test_work_peer_identity.py
"""
import os
from pathlib import Path
import socket
import ssl
import sys
import tempfile
import threading
import unittest

SOURCE = Path(os.environ.get("PGN_GOLD_SOURCE") or Path(__file__).resolve().parents[1] / "src/engine/gold")
sys.path[:0] = [str(SOURCE), str(SOURCE.parents[1] / "protocol"), str(SOURCE.parent / "runtime_host")]

from gold_work_identity import FIELDS, SCHEMA, challenge, probe_native_work_peer, signed_identity, verified_identity  # noqa: E402
from light_work_client import LightWorkClient, certificate_key_pin  # noqa: E402

GENESIS, HEAD, ANCHOR = "11" * 32, "22" * 32, "33" * 32
ACTOR = "0014" + "ab" * 20
OTHER_ACTOR = "0014" + "cd" * 20
PIN = "44" * 32


def sign(actor, text):
    return f"signed:{actor}:{text}"


def verify(actor, signature, text):
    return signature == sign(actor, text)


def identity(origin="https://127.0.0.1:30330", pin=PIN, actor=ACTOR):
    return signed_identity(GENESIS, HEAD, ANCHOR, actor, origin, pin, sign)


def check(value, actors=(ACTOR,), pin=PIN):
    return verified_identity(value, GENESIS, HEAD, ANCHOR, actors, pin, verify)


class VerifiedIdentity(unittest.TestCase):
    def test_a_signed_identity_is_accepted(self):
        self.assertEqual(check(identity()), ("https://127.0.0.1:30330", PIN))
        self.assertEqual(set(identity()), FIELDS | {"signature"})

    def test_not_an_object(self):
        for value in (None, [], "x", 1, [identity()]):
            with self.subTest(value=value):
                self.assertIsNone(check(value))

    def test_missing_or_extra_fields(self):
        for key in sorted(FIELDS | {"signature"}):
            with self.subTest(missing=key):
                value = identity()
                del value[key]
                self.assertIsNone(check(value))
        self.assertIsNone(check({**identity(), "extra": 1}))

    def test_each_scope_field_must_match(self):
        for key, wrong in (("schema", SCHEMA + "X"), ("genesis", "55" * 32), ("head", "55" * 32), ("anchor", "55" * 32)):
            with self.subTest(key=key):
                self.assertIsNone(check({**identity(), key: wrong}))

    def test_the_certificate_pin_must_match(self):
        self.assertIsNone(check(identity(), pin="55" * 32))

    def test_only_listed_actors(self):
        self.assertIsNone(check(identity(actor=OTHER_ACTOR)))
        self.assertIsNotNone(check(identity(actor=OTHER_ACTOR), actors=(ACTOR, OTHER_ACTOR)))

    def test_bounded_origin_and_signature(self):
        self.assertIsNone(check(identity(origin=["https://x"])))
        self.assertIsNone(check(identity(origin="https://" + "a" * 300)))
        self.assertIsNone(check({**identity(), "signature": 1}))
        self.assertIsNone(check({**identity(), "signature": "x" * 2049}))

    def test_the_signature_covers_every_field(self):
        signed = identity()
        for key, value in (("origin", "https://127.0.0.1:1"), ("actor", OTHER_ACTOR)):
            with self.subTest(key=key):
                self.assertIsNone(check({**signed, key: value}, actors=(ACTOR, OTHER_ACTOR)))

    def test_the_challenge_depends_on_the_origin(self):
        base = {key: identity()[key] for key in FIELDS}
        self.assertNotEqual(challenge(base), challenge({**base, "origin": "https://127.0.0.1:1"}))


class PeerEndpoint(unittest.TestCase):
    """LightWorkClient.verified_peer_endpoint reads the whole /v1/status reply."""

    def endpoint(self, packet, actors=(ACTOR,)):
        return LightWorkClient.verified_peer_endpoint(packet, CERTIFICATE, GENESIS, HEAD, ANCHOR, actors, verify)

    def test_a_reply_that_is_not_an_object_is_refused(self):
        for packet in ([], [1], "status", 1, None, True):
            with self.subTest(packet=packet):
                self.assertIsNone(self.endpoint(packet))

    def test_a_status_without_identity_is_refused(self):
        self.assertIsNone(self.endpoint({"schema": "x"}))

    def test_an_unhashable_actor_is_refused(self):
        value = {**identity(pin=CERTIFICATE_PIN), "actor": [ACTOR]}
        self.assertIsNone(self.endpoint({"work_identity": value}, actors=frozenset({ACTOR})))

    def test_an_origin_that_is_not_https_is_refused(self):
        value = identity(origin="http://127.0.0.1:30330", pin=CERTIFICATE_PIN)
        self.assertIsNone(self.endpoint({"work_identity": value}))

    def test_a_good_reply_is_accepted(self):
        value = identity(origin="https://127.0.0.1:30330", pin=CERTIFICATE_PIN)
        self.assertEqual(self.endpoint({"work_identity": value}), ("https://127.0.0.1:30330", CERTIFICATE_PIN))


def make_certificate():
    """A throwaway self-signed certificate, or None when cryptography is not installed."""
    try:
        from cryptography import x509
        from cryptography.hazmat.primitives import hashes, serialization
        from cryptography.hazmat.primitives.asymmetric import ec
        from cryptography.x509.oid import NameOID
    except ImportError:
        return None
    import datetime
    key = ec.generate_private_key(ec.SECP256R1())
    name = x509.Name([x509.NameAttribute(NameOID.COMMON_NAME, "work-peer.test")])
    now = datetime.datetime.now(datetime.timezone.utc)
    certificate = (x509.CertificateBuilder().subject_name(name).issuer_name(name).public_key(key.public_key())
                   .serial_number(x509.random_serial_number()).not_valid_before(now - datetime.timedelta(days=1))
                   .not_valid_after(now + datetime.timedelta(days=1)).sign(key, hashes.SHA256()))
    return (certificate.public_bytes(serialization.Encoding.DER),
            certificate.public_bytes(serialization.Encoding.PEM),
            key.private_bytes(serialization.Encoding.PEM, serialization.PrivateFormat.PKCS8,
                              serialization.NoEncryption()))


MADE = make_certificate()
if MADE is None:
    # Without cryptography the endpoint tests still run on a hand-built certificate.
    sys.path.insert(0, str(Path(__file__).resolve().parent))
    from test_certificate_key_pin import certificate as _built  # noqa: E402
    CERTIFICATE = _built()
else:
    CERTIFICATE = MADE[0]
CERTIFICATE_PIN = certificate_key_pin(CERTIFICATE)


class Peer:
    """A TLS server on 127.0.0.1 that answers every request with one fixed HTTP reply."""

    def __init__(self, status, body):
        folder = tempfile.mkdtemp()
        certificate, key = Path(folder) / "cert.pem", Path(folder) / "key.pem"
        certificate.write_bytes(MADE[1])
        key.write_bytes(MADE[2])
        self.context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        self.context.load_cert_chain(certificate, key)
        self.listener = socket.create_server(("127.0.0.1", 0))
        self.port = self.listener.getsockname()[1]
        self.reply = (f"HTTP/1.1 {status} X\r\nContent-Type: application/json\r\nContent-Length: {len(body)}\r\n"
                      f"Connection: close\r\n\r\n").encode() + body
        self.thread = threading.Thread(target=self.serve, daemon=True)
        self.thread.start()

    def serve(self):
        while True:
            try:
                connection, _ = self.listener.accept()
            except OSError:
                return
            try:
                with self.context.wrap_socket(connection, server_side=True) as tls:
                    data = b""
                    while b"\r\n\r\n" not in data:
                        chunk = tls.recv(4096)
                        if not chunk:
                            break
                        data += chunk
                    tls.sendall(self.reply)
            except (OSError, ssl.SSLError):
                pass

    def close(self):
        self.listener.close()


@unittest.skipIf(MADE is None, "cryptography is not installed")
class Probe(unittest.TestCase):
    def probe(self, status, body, port=None):
        peer = Peer(status, body)
        self.addCleanup(peer.close)
        return probe_native_work_peer("127.0.0.1", port or peer.port, genesis=GENESIS, head=HEAD, anchor=ANCHOR,
                                      actors=(ACTOR,), verify=verify, timeout=5.0), peer.port

    def status_body(self, port, **changes):
        import json
        value = identity(origin=f"https://127.0.0.1:{port}", pin=CERTIFICATE_PIN)
        return json.dumps({"work_identity": {**value, **changes}}).encode()

    def test_a_real_peer_is_found(self):
        # The port is only known once the peer listens, so the first peer serves a reply for the second's port.
        probe = Peer(200, b"{}")
        self.addCleanup(probe.close)
        port = probe.port
        body = self.status_body(port)
        probe.reply = (f"HTTP/1.1 200 OK\r\nContent-Length: {len(body)}\r\nConnection: close\r\n\r\n").encode() + body
        found = probe_native_work_peer("127.0.0.1", port, genesis=GENESIS, head=HEAD, anchor=ANCHOR,
                                       actors=(ACTOR,), verify=verify, timeout=5.0)
        self.assertIsNotNone(found)
        (origin, pin), pem = found
        self.assertEqual((origin, pin), (f"https://127.0.0.1:{port}", CERTIFICATE_PIN))
        self.assertTrue(pem.startswith("-----BEGIN CERTIFICATE-----"))

    def test_hostile_replies_give_none(self):
        bodies = {"list": b"[]", "string": b'"x"', "deep": b"[" * 16384, "not json": b"<html>",
                  "bad utf-8": b"\xff\xfe", "too long": b" " * 16385, "no identity": b"{}"}
        for name, body in bodies.items():
            with self.subTest(reply=name):
                found, _ = self.probe(200, body)
                self.assertIsNone(found)

    def test_an_error_status_gives_none(self):
        found, _ = self.probe(503, b"{}")
        self.assertIsNone(found)

    def test_an_identity_for_another_port_gives_none(self):
        found, _ = self.probe(200, self.status_body(1))
        self.assertIsNone(found)

    def test_unusable_addresses_give_none(self):
        for host, port in (("0.0.0.0", 30330), ("224.0.0.1", 30330), ("127.0.0.1", 0), ("127.0.0.1", 65536)):
            with self.subTest(host=host, port=port):
                self.assertIsNone(probe_native_work_peer(host, port, genesis=GENESIS, head=HEAD, anchor=ANCHOR,
                                                         actors=(ACTOR,), verify=verify))


class ProbePacing(unittest.TestCase):
    """Hostile-peer audit M1: a neighbour's port 30330 is not knocked on every two seconds."""

    def setUp(self):
        from gold_gateway_server import GoldGateway, PROBE_KEEP_SECONDS, PROBE_RETRY_SECONDS, PROBE_UNVERIFIED_SECONDS
        self.gateway = GoldGateway.__new__(GoldGateway)
        self.keep, self.retry, self.unverified = PROBE_KEEP_SECONDS, PROBE_RETRY_SECONDS, PROBE_UNVERIFIED_SECONDS
        self.calls = []

    def probe(self, result):
        def run():
            self.calls.append(result)
            if isinstance(result, Exception):
                raise result
            return result
        return run

    def test_a_closed_port_is_asked_again_only_after_the_retry_delay(self):
        paced = self.gateway._paced_probe
        for index, error in enumerate((ConnectionRefusedError(), TimeoutError(), OSError("unreachable"))):
            host = "10.0.0.%d" % (index + 1)
            self.assertIsNone(paced(host, "head-a", self.probe(error), now=100.0))
            self.assertIsNone(paced(host, "head-b", self.probe("found"), now=100.0 + self.retry - 1))
            self.assertEqual(paced(host, "head-b", self.probe("found"), now=100.0 + self.retry), "found")
        self.assertEqual(len(self.calls), 6)

    def test_an_unverified_answer_is_asked_again_soon(self):
        """A found peer one block behind fails once at the new head; it must come back in seconds."""
        paced = self.gateway._paced_probe
        self.assertEqual(paced("10.0.0.4", "head-a", self.probe("peer"), now=0.0), "peer")
        self.assertIsNone(paced("10.0.0.4", "head-b", self.probe(None), now=1.0))
        self.assertIsNone(paced("10.0.0.4", "head-b", self.probe("peer-b"), now=1.0 + self.unverified - 1))
        self.assertEqual(paced("10.0.0.4", "head-b", self.probe("peer-b"), now=1.0 + self.unverified), "peer-b")
        self.assertIsNone(paced("10.0.0.5", "head-a", self.probe(ValueError("bad reply")), now=0.0))
        self.assertEqual(paced("10.0.0.5", "head-a", self.probe("peer"), now=self.unverified), "peer")
        self.assertLess(self.unverified, self.retry)

    def test_a_found_peer_is_kept_for_its_head_and_checked_again_later(self):
        paced = self.gateway._paced_probe
        self.assertEqual(paced("10.0.0.3", "head-a", self.probe("peer"), now=0.0), "peer")
        self.assertEqual(paced("10.0.0.3", "head-a", self.probe("other"), now=self.keep - 1), "peer")
        self.assertEqual(len(self.calls), 1)
        self.assertEqual(paced("10.0.0.3", "head-b", self.probe("peer-b"), now=self.keep - 1), "peer-b")
        self.assertEqual(paced("10.0.0.3", "head-b", self.probe("again"), now=2 * self.keep), "again")
        self.assertEqual(len(self.calls), 3)

    def test_a_busy_known_peer_is_asked_again_soon(self):
        paced = self.gateway._paced_probe
        self.assertEqual(paced("10.0.0.6", "head-a", self.probe("peer"), now=0.0), "peer")
        self.assertIsNone(paced("10.0.0.6", "head-b", self.probe(ConnectionResetError()), now=1.0))
        self.assertEqual(paced("10.0.0.6", "head-b", self.probe("peer-b"), now=1.0 + self.unverified), "peer-b")

    def test_an_issuer_free_chain_probes_nobody(self):
        from gold_chain_rules import RULE_TABLE
        free = [genesis for genesis, rules in RULE_TABLE if rules.self_reservation][0]
        gateway = self.gateway
        gateway.genesis = free
        gateway.work_signer = object()
        gateway._head = lambda: {"ready": True, "head_hash": "ab" * 32}

        def never(*args, **kwargs):
            raise AssertionError("no plan read and no probe on an issuer-free chain")
        gateway.gold_plan_at = never
        gateway.discover_native_work()
        self.assertEqual(gateway.native_work_peers, ("ab" * 32, []))

    def test_memory_stays_bounded(self):
        from gold_gateway_server import PROBE_MEMORY
        for index in range(PROBE_MEMORY * 3):
            self.gateway._paced_probe("10.1.%d.%d" % divmod(index, 256), "head", self.probe(None), now=float(index))
        self.assertLessEqual(len(self.gateway._work_probes), PROBE_MEMORY)


class DiscoveryThread(unittest.TestCase):
    def test_the_thread_survives_any_error(self):
        from gold_gateway_server import GoldGatewayServer

        stop = threading.Event()

        class Gateway:
            native_work_peers = "before"
            rounds = 0
            synced = 0

            def discover_native_work(self):
                Gateway.rounds += 1
                if Gateway.rounds == 1:
                    raise AttributeError("'list' object has no attribute 'get'")
                if Gateway.rounds == 2:
                    raise KeyError("x")
                stop.set()

            def sync_signed_active_work(self):
                Gateway.synced += 1
                if Gateway.synced == 1:
                    raise TypeError("x")

        server = type("Server", (), {"gateway": Gateway()})()
        original_wait = stop.wait
        stop.wait = lambda seconds: original_wait(0)
        GoldGatewayServer._discover_work_peers(server, stop)
        self.assertEqual(Gateway.rounds, 3)
        self.assertEqual(Gateway.synced, 3)


if __name__ == "__main__":
    unittest.main(verbosity=1)
