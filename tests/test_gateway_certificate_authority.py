"""A public gateway whose certificate key changed stays reachable when a public authority vouches for it.

7 December (task TL): the light miners pin the SPKI of each public gateway's certificate. On port 8443 that is
Tailscale's Let's Encrypt certificate; when Tailscale renews it with a new key, every miner would refuse the
gateway until a new release. Now a configured gateway at a public DNS name is accepted either by its pinned key,
as before, or by a certificate that passes full standard verification (trusted authority, complete chain, not
expired, exact host name). IP and localhost gateways stay pin-only.

Everything runs on this computer: a local authority stands in for the public ones, and the gateway's public name
is routed to 127.0.0.1. The generated keys are deleted at the end.
"""
from http.client import HTTPSConnection
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import json
import os
from pathlib import Path
import shutil
import socket
import ssl
import subprocess
import sys
import tempfile
import threading
import unittest
from unittest import mock

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / "src/engine/gold"), str(ROOT / "src/protocol"), str(ROOT / "src/engine/runtime_host")]

import light_work_client as client  # noqa: E402

GENESIS = client.PRIVATE_FRESH_GOLD_GENESIS
PUBLIC_HOST = "gateway.pgn-ci.net"
OTHER_HOST = "other.pgn-ci.net"
WRONG_PIN = "0" * 64


def openssl_program():
    for candidate in (shutil.which("openssl"), "C:/Program Files/Git/mingw64/bin/openssl.exe",
                      "C:/Program Files/Git/usr/bin/openssl.exe"):
        if candidate and Path(candidate).is_file():
            return candidate
    raise AssertionError("OpenSSL is required to generate the local test authorities")


class Authorities:
    """Two local authorities and the server certificates they sign."""

    def __init__(self, folder):
        self.folder = folder
        self.openssl = openssl_program()
        self.trusted = self._authority("trusted")
        self.rogue = self._authority("rogue")

    def _run(self, *arguments):
        answer = subprocess.run([self.openssl, *map(str, arguments)], capture_output=True, timeout=30, cwd=self.folder)
        if answer.returncode:
            raise RuntimeError(answer.stderr.decode(errors="replace")[-800:])

    def _config(self, name, extensions):
        path = self.folder / f"{name}.cnf"
        path.write_text("[req]\ndistinguished_name=dn\nprompt=no\n[dn]\nCN=" + name + "\n[ext]\n" + extensions,
                        encoding="ascii")
        return path

    def _authority(self, name):
        config = self._config(name, "basicConstraints=critical,CA:TRUE\nkeyUsage=critical,keyCertSign,cRLSign\n"
                                    "subjectKeyIdentifier=hash\n")
        key, certificate = self.folder / f"{name}.key", self.folder / f"{name}.pem"
        self._run("req", "-x509", "-newkey", "rsa:2048", "-nodes", "-days", "3", "-config", config,
                  "-extensions", "ext", "-keyout", key, "-out", certificate)
        return key, certificate

    def leaf(self, name, names, authority, expired=False):
        """A server certificate and key, signed by the given authority."""
        authority_key, authority_certificate = authority
        alternatives = ",".join(names)
        config = self._config(name, f"basicConstraints=critical,CA:FALSE\nkeyUsage=critical,digitalSignature,"
                                    f"keyEncipherment\nextendedKeyUsage=serverAuth\nsubjectAltName={alternatives}\n"
                                    f"subjectKeyIdentifier=hash\nauthorityKeyIdentifier=keyid\n")
        key, request, certificate = (self.folder / f"{name}{suffix}" for suffix in (".key", ".csr", ".pem"))
        self._run("req", "-new", "-newkey", "rsa:2048", "-nodes", "-config", config, "-keyout", key, "-out", request)
        if not expired:
            self._run("x509", "-req", "-in", request, "-CA", authority_certificate, "-CAkey", authority_key,
                      "-CAcreateserial", "-days", "2", "-sha256", "-extfile", config, "-extensions", "ext",
                      "-out", certificate)
            return certificate, key
        # Only "openssl ca" sets past dates on OpenSSL 3.2.
        database = self.folder / f"{name}-index.txt"
        database.write_text("", encoding="ascii")
        (self.folder / f"{name}-serial").write_text("1000\n", encoding="ascii")
        signing = self.folder / f"{name}-ca.cnf"
        signing.write_text(
            "[ca]\ndefault_ca=own\n[own]\n"
            f"database={database.name}\nnew_certs_dir=.\nserial={name}-serial\ndefault_md=sha256\n"
            "policy=any\nunique_subject=no\n[any]\ncommonName=supplied\n", encoding="ascii")
        self._run("ca", "-batch", "-config", signing, "-cert", authority_certificate, "-keyfile", authority_key,
                  "-in", request, "-out", certificate, "-notext", "-startdate", "20200101000000Z",
                  "-enddate", "20200201000000Z", "-extfile", config, "-extensions", "ext")
        return certificate, key


def pin_of(certificate):
    return client.certificate_key_pin(ssl.PEM_cert_to_DER_cert(Path(certificate).read_text(encoding="ascii")))


class StatusHandler(BaseHTTPRequestHandler):
    def do_GET(self):
        body = json.dumps({"schema": "PGN_LIGHT_STATUS_V1", "genesis": GENESIS, "head_hash": "a" * 64,
                           "head_height": 7, "ready": True}).encode()
        self.send_response(200)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(body)))
        self.send_header("Connection", "close")
        self.end_headers()
        self.wfile.write(body)

    def log_message(self, *ignored):
        pass


class Gateway:
    """A local TLS gateway presenting one certificate chain."""

    def __init__(self, certificate, key):
        context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        context.load_cert_chain(str(certificate), str(key))
        self.server = ThreadingHTTPServer(("127.0.0.1", 0), StatusHandler)
        self.server.socket = context.wrap_socket(self.server.socket, server_side=True)
        self.port = self.server.server_address[1]
        self.thread = threading.Thread(target=self.server.serve_forever, daemon=True)
        self.thread.start()

    def close(self):
        self.server.shutdown()
        self.server.server_close()
        self.thread.join(5)


class Routed(HTTPSConnection):
    """Reach the gateway's public name on this computer; TLS still sees and checks that name."""

    connections = []

    def __init__(self, host, port, **named):
        super().__init__(host, port, **named)
        Routed.connections.append(named.get("context"))
        self._create_connection = lambda address, *rest, **more: socket.create_connection(
            ("127.0.0.1", address[1]), *rest, **more)


def pin_only_context():
    """A pinned path that checks nothing but the pin, as some peers use: the public check must stand alone."""
    context = ssl.SSLContext(ssl.PROTOCOL_TLS_CLIENT)
    context.check_hostname = False
    context.verify_mode = ssl.CERT_NONE
    return context


class GatewayCertificateAuthority(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.temporary = tempfile.TemporaryDirectory(prefix="pgn-gateway-authority-")
        folder = Path(cls.temporary.name)
        cls.authorities = Authorities(folder)
        trusted, rogue = cls.authorities.trusted, cls.authorities.rogue
        local_names = ["DNS:" + PUBLIC_HOST, "DNS:localhost", "IP:127.0.0.1"]
        cls.good = cls.authorities.leaf("good", local_names, trusted)
        cls.renewed = cls.authorities.leaf("renewed", local_names, trusted)
        cls.wrong_host = cls.authorities.leaf("wrong-host", ["DNS:" + OTHER_HOST], trusted)
        cls.expired = cls.authorities.leaf("expired", local_names, trusted, expired=True)
        cls.untrusted = cls.authorities.leaf("untrusted", local_names, rogue)

    @classmethod
    def tearDownClass(cls):
        cls.temporary.cleanup()

    def setUp(self):
        client._key_changes_noted.clear()
        Routed.connections = []
        trusted_certificate = str(self.authorities.trusted[1])
        for target, value in (("HTTPSConnection", Routed),
                              ("public_authority_context", lambda: ssl.create_default_context(cafile=trusted_certificate))):
            patched = mock.patch.object(client, target, value)
            patched.start()
            self.addCleanup(patched.stop)

    def serve(self, leaf):
        gateway = Gateway(*leaf)
        self.addCleanup(gateway.close)
        return gateway

    def client(self, host, port, pin, *, pin_context=None, ca_file=None):
        light = client.LightWorkClient(f"https://{host}:{port}", GENESIS, pin, timeout=5, ca_file=ca_file)
        if pin_context is not None:
            light._tls_context = pin_context
        return light

    def status(self, light):
        return light._exchange_at(light.preferred_gateway, "GET", "/v1/status", "PGN_LIGHT_STATUS_V1", None)

    def refused(self, light):
        with self.assertRaises(client.WorkServiceUnavailable) as caught:
            self.status(light)
        self.assertEqual(str(caught.exception), "Work-service public-key pin differs")

    def test_the_pinned_key_is_accepted_as_before(self):
        gateway = self.serve(self.good)
        light = self.client(PUBLIC_HOST, gateway.port, pin_of(self.good[0]), ca_file=str(self.authorities.trusted[1]))
        with self.assertNoLogs("light_work_client"):
            self.assertTrue(self.status(light)["ready"])
        self.assertEqual(len(Routed.connections), 1)
        # A local gateway keeps working by its pin alone, under any certificate.
        local = self.client("127.0.0.1", gateway.port, pin_of(self.good[0]), pin_context=pin_only_context())
        self.assertTrue(self.status(local)["ready"])

    def test_a_renewed_key_vouched_for_by_a_public_authority_is_accepted_once_logged(self):
        gateway = self.serve(self.renewed)
        light = self.client(PUBLIC_HOST, gateway.port, pin_of(self.good[0]), ca_file=str(self.authorities.trusted[1]))
        with self.assertLogs("light_work_client", "WARNING") as logged:
            self.assertTrue(self.status(light)["ready"])
            self.assertTrue(self.status(light)["ready"])
            again = self.client(PUBLIC_HOST, gateway.port, pin_of(self.good[0]), pin_context=pin_only_context())
            self.assertTrue(self.status(again)["ready"])
        self.assertEqual(len(logged.records), 1)
        self.assertTrue(logged.records[0].getMessage().startswith(client.KEY_CHANGED_MESSAGE))
        self.assertEqual(client.KEY_CHANGED_MESSAGE, "Gateway certificate key changed; accepted by its public authority")
        # First exchange: pinned path, then the public check. Afterwards straight to the public check.
        public = light._public_tls
        self.assertIsNotNone(public)
        self.assertEqual(Routed.connections[:3], [light._tls_context, public, public])

    def test_a_certificate_for_another_host_is_refused(self):
        gateway = self.serve(self.wrong_host)
        self.refused(self.client(PUBLIC_HOST, gateway.port, WRONG_PIN, pin_context=pin_only_context()))

    def test_an_expired_certificate_is_refused(self):
        gateway = self.serve(self.expired)
        self.refused(self.client(PUBLIC_HOST, gateway.port, WRONG_PIN, pin_context=pin_only_context()))

    def test_an_untrusted_authority_is_refused(self):
        gateway = self.serve(self.untrusted)
        self.refused(self.client(PUBLIC_HOST, gateway.port, WRONG_PIN, pin_context=pin_only_context()))
        # Even when the pinned path itself trusts that authority.
        self.refused(self.client(PUBLIC_HOST, gateway.port, WRONG_PIN, ca_file=str(self.authorities.rogue[1])))

    def test_ip_and_localhost_gateways_stay_pin_only(self):
        gateway = self.serve(self.renewed)
        trusted = str(self.authorities.trusted[1])
        for host in ("127.0.0.1", "localhost"):
            with self.subTest(host=host), self.assertNoLogs("light_work_client"):
                for light in (self.client(host, gateway.port, pin_of(self.good[0]), ca_file=trusted),
                              self.client(host, gateway.port, pin_of(self.good[0]), pin_context=pin_only_context())):
                    self.refused(light)
                    self.assertIsNone(light._public_tls)  # The public check was never even prepared.
        self.assertEqual(len(Routed.connections), 4)

    def test_public_dns_names(self):
        for host in ("wizz.tail6acec6.ts.net", "alex.tail6acec6.ts.net", "gateway.pgn-ci.net"):
            self.assertTrue(client.public_dns_name(host), host)
        for host in ("127.0.0.1", "::1", "[::1]", "100.101.102.103", "localhost", "LOCALHOST", "node.localhost",
                     "gateway", "wizz.local", "box.internal", "printer.lan", "a.home.arpa", "1.2.3", "", None,
                     "bad_name.example.net"):
            self.assertFalse(client.public_dns_name(host), host)


if __name__ == "__main__":
    unittest.main()
