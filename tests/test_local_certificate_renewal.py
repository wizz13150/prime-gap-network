"""The app's own loopback certificate is renewed before it expires, with the same key (S71, point 3).

It was written once, at the first start, for 825 days and never again: past that date the app
refuses its own gateway (horizon_light_configuration.h checks the expiry) and the Light Miner can no
longer reach its node. The gateway now renews it at start, 60 days before the end, signed by the same
key, so the key pin held by the app and by miners does not change.

Run against another copy of the engine: PGN_GOLD_SOURCE=<folder> python test_local_certificate_renewal.py
"""
from datetime import datetime, timedelta, timezone
from http.server import BaseHTTPRequestHandler, HTTPServer
import json
import os
import ssl
import threading
from pathlib import Path
import sys
import tempfile
from types import SimpleNamespace
import unittest

SOURCE = Path(os.environ.get("PGN_GOLD_SOURCE") or Path(__file__).resolve().parents[1] / "src/engine/gold")
sys.path[:0] = [str(SOURCE), str(SOURCE.parents[1] / "protocol"), str(SOURCE.parent / "runtime_host")]

from cryptography import x509  # noqa: E402
from cryptography.hazmat.primitives import serialization  # noqa: E402
from cryptography.hazmat.primitives.asymmetric import ec  # noqa: E402

import gold_gateway_server as gateway  # noqa: E402
import light_work_client as client  # noqa: E402
from light_work_client import certificate_key_pin  # noqa: E402


def expiry(path):
    certificate = x509.load_pem_x509_certificate(path.read_bytes())
    return getattr(certificate, "not_valid_after_utc", None) or certificate.not_valid_after.replace(tzinfo=timezone.utc)


def pin(path):
    certificate = x509.load_pem_x509_certificate(path.read_bytes())
    return certificate_key_pin(certificate.public_bytes(serialization.Encoding.DER))


class LocalCertificateRenewal(unittest.TestCase):
    def setUp(self):
        self.folder = tempfile.TemporaryDirectory()
        self.root = Path(self.folder.name)
        self.key = ec.generate_private_key(ec.SECP256R1())
        (self.root / "gateway-key.pem").write_bytes(self.key.private_bytes(
            serialization.Encoding.PEM, serialization.PrivateFormat.PKCS8, serialization.NoEncryption()))
        self.config = SimpleNamespace(owned=True, state_root=self.root,
                                      tls_cert=self.root / "gateway-cert.pem", tls_key=self.root / "gateway-key.pem")

    def tearDown(self):
        self.folder.cleanup()

    def issued(self, when):
        """A certificate written by the first start at `when`, exactly as provision_owned_work writes it."""
        self.config.tls_cert.write_bytes(gateway._local_certificate(self.key, when))
        return self.config.tls_cert.read_bytes()

    def test_renewed_sixty_days_before_the_end_with_the_same_key(self):
        now = datetime.now(timezone.utc)
        self.issued(now - timedelta(days=gateway.LOCAL_CERTIFICATE_DAYS - 59))
        before = pin(self.config.tls_cert)
        self.assertTrue(gateway.renew_owned_certificate(self.config, now))
        self.assertEqual(pin(self.config.tls_cert), before)
        left = expiry(self.config.tls_cert) - now
        self.assertGreater(left, timedelta(days=gateway.LOCAL_CERTIFICATE_DAYS - 1))
        renewed = x509.load_pem_x509_certificate(self.config.tls_cert.read_bytes())
        names = renewed.extensions.get_extension_for_class(x509.SubjectAlternativeName).value
        self.assertEqual([str(ip) for ip in names.get_values_for_type(x509.IPAddress)], ["127.0.0.1"])

    def test_an_expired_certificate_is_renewed_too(self):
        now = datetime.now(timezone.utc)
        self.issued(now - timedelta(days=gateway.LOCAL_CERTIFICATE_DAYS + 30))
        self.assertTrue(gateway.renew_owned_certificate(self.config, now))
        self.assertGreater(expiry(self.config.tls_cert), now + timedelta(days=800))

    def test_a_young_certificate_is_left_alone(self):
        now = datetime.now(timezone.utc)
        written = self.issued(now - timedelta(days=100))
        self.assertFalse(gateway.renew_owned_certificate(self.config, now))
        self.assertEqual(self.config.tls_cert.read_bytes(), written)

    def test_only_the_apps_own_profile_is_touched(self):
        now = datetime.now(timezone.utc)
        written = self.issued(now - timedelta(days=gateway.LOCAL_CERTIFICATE_DAYS))
        for change in ({"owned": False}, {"tls_cert": self.root / "other-cert.pem"}):
            config = SimpleNamespace(**{**vars(self.config), **change})
            if config.tls_cert != self.config.tls_cert:
                config.tls_cert.write_bytes(written)
            self.assertFalse(gateway.renew_owned_certificate(config, now))
        self.assertEqual(self.config.tls_cert.read_bytes(), written)

    def test_a_certificate_of_another_key_is_refused(self):
        now = datetime.now(timezone.utc)
        other = ec.generate_private_key(ec.SECP256R1())
        self.config.tls_cert.write_bytes(gateway._local_certificate(other, now - timedelta(days=gateway.LOCAL_CERTIFICATE_DAYS)))
        written = self.config.tls_cert.read_bytes()
        with self.assertRaises(ValueError):
            gateway.renew_owned_certificate(self.config, now)
        self.assertEqual(self.config.tls_cert.read_bytes(), written)


GENESIS = client.PRIVATE_FRESH_GOLD_GENESIS


class _Status(BaseHTTPRequestHandler):
    def do_GET(self):
        body = json.dumps({"schema": "TEST_STATUS", "genesis": GENESIS, "head_hash": "ab" * 32,
                           "head_height": 1, "ready": True}).encode()
        self.send_response(200)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def log_message(self, *args):
        pass


class RunningMinerSeesTheRenewal(unittest.TestCase):
    """Audit of 3e9f1fb: a miner started before the renewal must keep reaching its gateway after it.

    OpenSSL trusts a self-signed certificate only as the exact copy it loaded, so the miner reloads its
    trust file when a verification fails and the file changed. The key pin is still checked."""

    def setUp(self):
        self.folder = tempfile.TemporaryDirectory()
        self.root = Path(self.folder.name)
        self.trust = self.root / "gateway-cert.pem"
        self.server = None

    def tearDown(self):
        self.stop()
        self.folder.cleanup()

    def serve(self, key, certificate_pem):
        self.stop()
        (self.root / "k.pem").write_bytes(key.private_bytes(serialization.Encoding.PEM, serialization.PrivateFormat.PKCS8,
                                                            serialization.NoEncryption()))
        (self.root / "c.pem").write_bytes(certificate_pem)
        context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        context.load_cert_chain(self.root / "c.pem", self.root / "k.pem")
        self.server = HTTPServer(("127.0.0.1", getattr(self, "port", 0)), _Status)
        self.port = self.server.server_address[1]
        self.server.socket = context.wrap_socket(self.server.socket, server_side=True)
        threading.Thread(target=self.server.serve_forever, daemon=True).start()

    def stop(self):
        if self.server is not None:
            self.server.shutdown()
            self.server.server_close()
            self.server = None

    def ask(self, miner, pin):
        return miner._exchange_at(("127.0.0.1", self.port, pin), "GET", "/v1/status", "TEST_STATUS", None)

    def test_a_running_miner_follows_a_renewal_with_the_same_key(self):
        key = ec.generate_private_key(ec.SECP256R1())
        now = datetime.now(timezone.utc)
        old = gateway._local_certificate(key, now - timedelta(days=800))
        self.trust.write_bytes(old)
        self.serve(key, old)
        pin = certificate_key_pin(x509.load_pem_x509_certificate(old).public_bytes(serialization.Encoding.DER))
        miner = client.LightWorkClient(f"https://127.0.0.1:{self.port}", GENESIS, pin, ca_file=str(self.trust))
        self.assertTrue(self.ask(miner, pin)["ready"])
        renewed = gateway._local_certificate(key, now)
        self.trust.write_bytes(renewed)
        self.serve(key, renewed)
        self.assertTrue(self.ask(miner, pin)["ready"])
        self.assertTrue(self.ask(miner, pin)["ready"])

    def test_an_unchanged_file_is_not_a_reason_to_trust_a_new_certificate(self):
        key = ec.generate_private_key(ec.SECP256R1())
        now = datetime.now(timezone.utc)
        old = gateway._local_certificate(key, now)
        self.trust.write_bytes(old)
        self.serve(key, old)
        pin = certificate_key_pin(x509.load_pem_x509_certificate(old).public_bytes(serialization.Encoding.DER))
        miner = client.LightWorkClient(f"https://127.0.0.1:{self.port}", GENESIS, pin, ca_file=str(self.trust))
        self.serve(key, gateway._local_certificate(key, now))
        with self.assertRaises(client.WorkServiceUnavailable):
            self.ask(miner, pin)

    def test_a_new_key_in_the_file_still_fails_the_pin(self):
        key, other = ec.generate_private_key(ec.SECP256R1()), ec.generate_private_key(ec.SECP256R1())
        now = datetime.now(timezone.utc)
        old = gateway._local_certificate(key, now)
        self.trust.write_bytes(old)
        self.serve(key, old)
        pin = certificate_key_pin(x509.load_pem_x509_certificate(old).public_bytes(serialization.Encoding.DER))
        miner = client.LightWorkClient(f"https://127.0.0.1:{self.port}", GENESIS, pin, ca_file=str(self.trust))
        foreign = gateway._local_certificate(other, now)
        self.trust.write_bytes(foreign)
        self.serve(other, foreign)
        with self.assertRaises(client.WorkServiceUnavailable) as raised:
            self.ask(miner, pin)
        self.assertIn("pin differs", str(raised.exception))


if __name__ == "__main__":
    unittest.main()
