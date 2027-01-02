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


SEEDS = """#pragma once
namespace pgn::core {
inline std::vector<uint8_t> PgnTestnetFirstContactSeeds()
{
    return {
        0x01,0x04, 0x39,0x81,0xc1,0xda, 0x7b,0x51, // 57.129.193.218:31569
        0x02,0x10, 0x20,0x01,0x0d,0xb8,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x01, 0x7b,0x51, // [2001:db8::1]:31569
    };
}
} // namespace pgn::core
"""


class CoreSeedsTest(unittest.TestCase):
    """Since plan 81 the first contacts are compiled into the Core; the checker reads them there."""

    def test_reads_ipv4_and_ipv6_records_in_order(self):
        self.assertEqual(checker.core_seeds(SEEDS), [("57.129.193.218", 31569), ("2001:db8::1", 31569)])

    def test_the_shipped_core_list_parses(self):
        shipped = Path(__file__).resolve().parents[1] / "wallet/riecoin-core-upstream-v2606/src/pgn/first_contact_seeds.h"
        if not shipped.exists():
            self.skipTest("Core sources absent")
        self.assertTrue(checker.core_seeds(shipped.read_text(encoding="utf-8")))

    def test_comments_never_count_as_bytes(self):
        text = SEEDS.replace("// 57.129.193.218:31569", "// 0x01,0x04 0xff")
        self.assertEqual(checker.core_seeds(text)[0], ("57.129.193.218", 31569))

    def test_malformed_lists_are_refused(self):
        for bad in ("no list here", SEEDS.replace("0x01,0x04, 0x39", "0x03,0x04, 0x39"),
                    SEEDS.replace("0x7b,0x51, // 57", "0x7b, // 57"),
                    "return {\n};", SEEDS.replace("0x7b,0x51, // 57", "0x00,0x00, // 57")):
            with self.subTest(bad=bad[:40]), self.assertRaises(ValueError):
                checker.core_seeds(bad)

    def test_a_contact_is_judged_by_its_tcp_answer_only(self):
        with mock.patch.object(checker.socket, "create_connection", return_value=mock.MagicMock()):
            self.assertTrue(checker.check_tcp("57.129.193.218", 31569, 1.0)["ok"])
        with mock.patch.object(checker.socket, "create_connection", side_effect=ConnectionRefusedError(111, "refused")):
            report = checker.check_tcp("57.129.193.218", 31569, 1.0)
        self.assertFalse(report["ok"])
        self.assertIn("unreachable", report["reason"])

    def test_one_host_passes_but_is_flagged_too_few(self):
        with mock.patch("builtins.open", mock.mock_open(read_data=SEEDS.encode())), \
                mock.patch.object(checker, "check_tcp", side_effect=lambda h, p, t: {"host": h, "port": p, "ok": True, "connect_seconds": 0.01}), \
                mock.patch("builtins.print") as printed:
            code = checker.main(["--core-seeds", "seeds.h", "--min-entries", "4"])
        self.assertEqual(code, 0)
        self.assertTrue(any("TOO FEW: 2 distinct host(s)" in str(call) for call in printed.call_args_list))

    def test_bootstrap_and_core_seeds_are_exclusive(self):
        for argv in ([], ["b.json", "--core-seeds", "s.h"]):
            with self.subTest(argv=argv), self.assertRaises(SystemExit), mock.patch("sys.stderr"):
                checker.main(argv)


if __name__ == "__main__":
    unittest.main()
