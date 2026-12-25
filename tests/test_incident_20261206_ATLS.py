"""Public Work answers 502 while the provider certificate is expired."""
from datetime import timedelta, timezone
from cryptography import x509
from incident_audits_tls import LocalLink, Reply, gateway, work


class InternalCertificate(LocalLink):
    def test_expired_upstream_then_renewed(self):
        upstream = gateway._local_certificate(self.ephemeral, self.now - timedelta(days=900))
        failures = []

        def reverse_proxy():
            cert = x509.load_pem_x509_certificate(upstream)
            try:
                expires = cert.not_valid_after_utc
            except AttributeError:
                expires = cert.not_valid_after.replace(tzinfo=timezone.utc)
            if expires < self.now:
                failures.append(expires)
                return Reply(502, b"")
            return self.ready()

        self.response = reverse_proxy
        with self.assertRaises(work.WorkConnectionError) as caught:
            self.ask()
        self.assertEqual(caught.exception.observation['http_status'], 502)
        self.assertEqual(len(failures), 1)
        self.assertEqual(len(self.attempts), 1)
        upstream = gateway._local_certificate(self.ephemeral, self.now)
        self.assertTrue(self.ask()['ready'])
        self.assertEqual(self.attempts[0], self.attempts[1])
        self.assertEqual(len(failures), 1)
