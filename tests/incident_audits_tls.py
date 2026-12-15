"""Socket-free TLS boundary. Use throwaway in-memory certificates, real pins and trust reload."""
from datetime import datetime, timedelta, timezone
from io import BytesIO
import json
import ssl
import unittest
from unittest.mock import patch

from cryptography import x509
from cryptography.hazmat.primitives import serialization
from cryptography.hazmat.primitives.asymmetric import ec
import gold_gateway_server as gateway
import light_work_client as work
from test_opening_place import CHAIN


class Reply(BytesIO):
    def __init__(self, status, body):
        super().__init__(body)
        self.length = len(body)
        self.status = status

    def getheader(self, name):
        return "application/json" if name == "Content-Type" else None


class LocalLink(unittest.TestCase):
    def setUp(self):
        self.now = datetime.now(timezone.utc)
        self.ephemeral = ec.generate_private_key(ec.SECP256R1())
        self.renew(800)
        self.pin = work.certificate_key_pin(self.der)
        self.endpoint = ("127.0.0.1", 8443, self.pin)
        self.enterContext(patch.object(work, "_read_trust", lambda path: self.pem))
        trusted = {}
        factory = ssl.create_default_context

        def remember(*args, **kwargs):
            context = factory(*args, **kwargs)
            trusted[context] = ssl.PEM_cert_to_DER_cert(kwargs["cadata"])
            return context

        self.trusted = trusted
        self.enterContext(patch.object(ssl, "create_default_context", remember))
        self.miner = work.LightWorkClient("https://127.0.0.1:8443", CHAIN, self.pin, ca_file="in-memory")
        self.attempts = []
        self.enterContext(patch.object(work, "HTTPSConnection", self.connect))
        self.response = self.ready

    def renew(self, age):
        self.pem = gateway._local_certificate(self.ephemeral, self.now-timedelta(days=age))
        self.der = x509.load_pem_x509_certificate(self.pem).public_bytes(serialization.Encoding.DER)

    def ready(self):
        return Reply(200, json.dumps(dict(schema="TEST", genesis=CHAIN, head_hash="ab"*32,
                                          head_height=81, ready=True)).encode())

    def ask(self):
        return self.miner._exchange_at(self.endpoint, "POST", "/v1/planned-work", "TEST", {})

    def connect(self, host, port, *, timeout, context):
        case = self

        class Channel:
            def connect(self):
                case.attempts.append(context)
                if case.der != case.trusted[context]:
                    raise ssl.SSLCertVerificationError('certificate renewed')
                self.sock = self

            def getpeercert(self, binary_form):
                return case.der

            def request(self, method, route, **kwargs):
                case.assertEqual((method, route), ("POST", "/v1/planned-work"))

            def getresponse(self):
                return case.response()

            def close(self):
                pass

        return Channel()
