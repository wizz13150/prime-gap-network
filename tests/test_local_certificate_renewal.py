"""The app's own loopback certificate is renewed before it expires, with the same key (S71, point 3).

It was written once, at the first start, for 825 days and never again: past that date the app
refuses its own gateway (horizon_light_configuration.h checks the expiry) and the Light Miner can no
longer reach its node. The gateway now renews it at start, 60 days before the end, signed by the same
key, so the key pin held by the app and by miners does not change.

Run against another copy of the engine: PGN_GOLD_SOURCE=<folder> python test_local_certificate_renewal.py
"""
from datetime import datetime, timedelta, timezone
import os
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


if __name__ == "__main__":
    unittest.main()
