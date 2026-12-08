"""The first-contact checker reads a release's bootstrap.json and judges each address."""
import datetime as dt
from pathlib import Path
import sys
import unittest
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
import check_first_contacts as checker

GENESIS = "7fb1c946a860bba3202a2ff1624bc13eb957d6221a73b168dd216cd2ccdb870b"


def descriptor(**changes):
    value = {"schema": checker.SCHEMA, "genesis": GENESIS, "tls": {"host": "alex.example", "port": 10000},
             "checkpoint": {"height": 5, "hash": "e8" * 32}, "fallbacks": [{"host": "wizz.example", "port": 443}]}
    value.update(changes)
    return value


class EntriesTest(unittest.TestCase):
    def test_main_entry_then_fallbacks_in_order(self):
        self.assertEqual(checker.entries(descriptor()), [("alex.example", 10000), ("wizz.example", 443)])
        self.assertEqual(checker.entries(descriptor(fallbacks=[])), [("alex.example", 10000)])

    def test_malformed_descriptors_are_refused(self):
        for bad in (descriptor(schema="OTHER"), descriptor(tls={"host": "", "port": 1}),
                    descriptor(tls={"host": "a", "port": 0}), descriptor(fallbacks=[{"host": "b", "port": "443"}]),
                    ["not", "a", "dict"]):
            with self.subTest(bad=bad), self.assertRaises(ValueError):
                checker.entries(bad)


class CheckTest(unittest.TestCase):
    def test_days_left(self):
        now = dt.datetime(2026, 12, 8, tzinfo=dt.timezone.utc)
        self.assertAlmostEqual(checker.days_left("Jan 30 00:00:00 2027 GMT", now), 53.0, places=3)

    def test_unreachable_address_fails_with_its_reason(self):
        with mock.patch.object(checker.socket, "create_connection", side_effect=ConnectionRefusedError(111, "refused")):
            report = checker.check("alex.example", 10000, 1.0, 20)
        self.assertFalse(report["ok"])
        self.assertIn("unreachable", report["reason"])

    def test_certificate_close_to_expiry_fails(self):
        soon = (dt.datetime.now(dt.timezone.utc) + dt.timedelta(days=5)).strftime("%b %d %H:%M:%S %Y GMT")
        later = (dt.datetime.now(dt.timezone.utc) + dt.timedelta(days=60)).strftime("%b %d %H:%M:%S %Y GMT")
        for not_after, ok in ((soon, False), (later, True)):
            tls = mock.MagicMock()
            tls.__enter__.return_value.getpeercert.return_value = {"notAfter": not_after}
            tls.__enter__.return_value.version.return_value = "TLSv1.3"
            context = mock.MagicMock()
            context.wrap_socket.return_value = tls
            with mock.patch.object(checker.socket, "create_connection", return_value=mock.MagicMock()):
                report = checker.check("alex.example", 10000, 1.0, 20, context=context)
            with self.subTest(ok=ok):
                self.assertIs(report["ok"], ok)
                context.wrap_socket.assert_called_once()
                self.assertEqual(context.wrap_socket.call_args.kwargs["server_hostname"], "alex.example")

    def test_wrong_host_certificate_fails(self):
        error = checker.ssl.SSLCertVerificationError("hostname mismatch")
        error.verify_message = "Hostname mismatch"
        context = mock.MagicMock()
        context.wrap_socket.side_effect = error
        with mock.patch.object(checker.socket, "create_connection", return_value=mock.MagicMock()):
            report = checker.check("alex.example", 10000, 1.0, 20, context=context)
        self.assertFalse(report["ok"])
        self.assertIn("not valid for this host", report["reason"])


if __name__ == "__main__":
    unittest.main()
