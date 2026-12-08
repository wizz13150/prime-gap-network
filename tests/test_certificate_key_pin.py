"""The gateway pin parser: the SHA-256 of a certificate's public key (SPKI) bytes, nothing else.

Every light miner checks the pin of wizz:8443 and alex:8443 with this parser (light_work_client),
and a gateway advertises its own pin with it (gold_gateway_server). It reads bytes received from
the network, so a malformed certificate must give a clean refusal, never a wrong pin or a crash.
(Code audit I13: this parser had no test.)

Run against another copy of the engine: PGN_GOLD_SOURCE=<folder> python test_certificate_key_pin.py
"""
from hashlib import sha256
import os
from pathlib import Path
import sys
import unittest

SOURCE = Path(os.environ.get("PGN_GOLD_SOURCE") or Path(__file__).resolve().parents[1] / "src/engine/gold")
sys.path[:0] = [str(SOURCE), str(SOURCE.parents[1] / "protocol"), str(SOURCE.parent / "runtime_host")]

from light_work_client import WorkConnectionError, certificate_key_pin  # noqa: E402


def der(tag, content):
    """One DER element, with the short or long length form as DER requires."""
    size = len(content)
    if size < 128:
        return bytes([tag, size]) + content
    raw = size.to_bytes((size.bit_length() + 7) // 8, "big")
    return bytes([tag, 0x80 | len(raw)]) + raw + content


SPKI = der(0x30, der(0x30, der(0x06, bytes.fromhex("2a8648ce3d0201")) + der(0x06, bytes.fromhex("2a8648ce3d030107")))
           + der(0x03, b"\x00\x04" + bytes(range(64))))


def certificate(*, version=True, spki=SPKI, padding=b"", extensions=b"", outer_tail=b""):
    """A certificate with the X.509 layout the parser walks: version, serial, algorithm,
    issuer, validity, subject, then the public key."""
    fields = (der(0xA0, der(0x02, b"\x02")) if version else b"") + der(0x02, b"\x01\x23")
    fields += der(0x30, der(0x06, bytes.fromhex("2a8648ce3d040302")))
    fields += der(0x30, der(0x31, der(0x30, der(0x06, b"\x55\x04\x03") + der(0x0C, b"issuer" + padding))))
    fields += der(0x30, der(0x17, b"261208000000Z") + der(0x17, b"270130000000Z"))
    fields += der(0x30, der(0x31, der(0x30, der(0x06, b"\x55\x04\x03") + der(0x0C, b"wizz.example"))))
    tbs = der(0x30, fields + spki + extensions)
    return der(0x30, tbs + der(0x30, der(0x06, bytes.fromhex("2a8648ce3d040302"))) + der(0x03, b"\x00sig") + outer_tail)


class CertificateKeyPin(unittest.TestCase):
    def test_pin_is_the_hash_of_the_public_key_bytes(self):
        self.assertEqual(certificate_key_pin(certificate()), sha256(SPKI).hexdigest())

    def test_same_key_same_pin_whatever_else_changes(self):
        """A renewed certificate with the same key keeps its pin: only the SPKI counts."""
        renewed = certificate(padding=b"-renewed", extensions=der(0xA3, der(0x30, b"")))
        self.assertEqual(certificate_key_pin(renewed), certificate_key_pin(certificate()))

    def test_another_key_gives_another_pin(self):
        other = der(0x30, der(0x30, der(0x06, bytes.fromhex("2a8648ce3d0201"))) + der(0x03, b"\x00\x04" + bytes(64)))
        self.assertNotEqual(certificate_key_pin(certificate(spki=other)), certificate_key_pin(certificate()))

    def test_version_1_certificate_without_the_version_field(self):
        self.assertEqual(certificate_key_pin(certificate(version=False)), sha256(SPKI).hexdigest())

    def test_long_length_form(self):
        """A name over 127 bytes uses the long length form at several levels."""
        long = certificate(padding=b"x" * 300)
        self.assertEqual(certificate_key_pin(long), sha256(SPKI).hexdigest())

    def test_a_real_certificate_when_cryptography_is_available(self):
        try:
            from datetime import datetime, timedelta, timezone
            from cryptography import x509
            from cryptography.hazmat.primitives import hashes, serialization
            from cryptography.hazmat.primitives.asymmetric import ec
            from cryptography.x509.oid import NameOID
        except ImportError:
            self.skipTest("cryptography is not installed")
        key = ec.generate_private_key(ec.SECP256R1())
        name = x509.Name([x509.NameAttribute(NameOID.COMMON_NAME, "wizz.example")])
        now = datetime.now(timezone.utc)
        real = (x509.CertificateBuilder().subject_name(name).issuer_name(name).public_key(key.public_key())
                .serial_number(x509.random_serial_number()).not_valid_before(now)
                .not_valid_after(now + timedelta(days=1)).sign(key, hashes.SHA256()))
        spki = key.public_key().public_bytes(serialization.Encoding.DER,
                                             serialization.PublicFormat.SubjectPublicKeyInfo)
        self.assertEqual(certificate_key_pin(real.public_bytes(serialization.Encoding.DER)),
                         sha256(spki).hexdigest())

    def assertRefused(self, data):
        with self.assertRaises(WorkConnectionError):
            certificate_key_pin(data)

    def test_empty_and_truncated_input_is_refused(self):
        good = certificate()
        self.assertRefused(b"")
        self.assertRefused(b"\x30")
        for cut in (1, 2, 10, len(good) // 2, len(good) - 1):
            self.assertRefused(good[:cut])

    def test_trailing_bytes_after_the_certificate_are_refused(self):
        self.assertRefused(certificate() + b"\x00")

    def test_not_a_sequence_is_refused(self):
        good = certificate()
        self.assertRefused(b"\x31" + good[1:])

    def test_a_missing_field_is_refused(self):
        """Without the serial number every later field shifts: the walk must notice."""
        fields = der(0x30, der(0x06, bytes.fromhex("2a8648ce3d040302")))
        broken = der(0x30, der(0x30, fields + SPKI) + der(0x03, b"\x00sig"))
        self.assertRefused(broken)

    def test_a_key_that_is_not_a_sequence_is_refused(self):
        self.assertRefused(certificate(spki=der(0x04, b"not a key")))

    def test_invalid_length_encodings_are_refused(self):
        good = certificate()
        self.assertRefused(b"\x30\x80" + good[2:])          # indefinite length (count 0)
        self.assertRefused(b"\x30\x85" + b"\x00" * 5 + good[2:])  # count over 4 bytes
        self.assertRefused(b"\x30\x84\xff\xff\xff\xff" + good[2:])  # longer than the data

    def test_every_single_byte_change_gives_a_refusal_or_a_pin_never_a_crash(self):
        good = certificate()
        for index in range(len(good)):
            for value in (0x00, 0x30, 0x80, 0x84, 0xFF):
                mutated = good[:index] + bytes([value]) + good[index + 1:]
                try:
                    pin = certificate_key_pin(mutated)
                except WorkConnectionError:
                    continue
                self.assertRegex(pin, r"^[0-9a-f]{64}$")


if __name__ == "__main__":
    unittest.main()
