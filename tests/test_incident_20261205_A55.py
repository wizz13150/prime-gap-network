"""Network Work, transition from an expired lease to valid data."""
import unittest

from incident_updates_probe import run_probe


class A55(unittest.TestCase):
    def test_expired_then_incomplete_then_restored(self):
        ticket = dict(ticket_number="14", start="150000000000000000000", end="150000250000000000000")
        details = [[], [dict(ticket, start="")], [ticket]]
        pages = [dict(leases=items, reports=[dict(report_root="d" * 64)]) for items in details]
        expired, incomplete, restored = run_probe('aux', pages=pages)
        self.assertEqual(expired['Lease'], 'Ticket no longer leased')
        self.assertNotIn('Positions', expired)
        self.assertEqual(incomplete['Owned interval'], 'Unavailable')
        self.assertNotIn('Positions', incomplete)
        self.assertEqual(restored['Owned interval'], '[150000000000000000000, 150000250000000000000)')
        self.assertTrue(restored['Positions'])


    def test_expired_lease_in_current_qt_widget_ignoring_only_visual_wraps(self):
        # Exercise the unchanged widget with a nonuniform digest so any
        # reordering, truncation or changed nibble is visible in the test.
        from pathlib import Path
        import subprocess
        import tempfile
        import incident_native as qt
        original = (qt.TESTS / "network_work_expired_lease_test.cpp").read_text(encoding="utf-8-sig")
        uniform = "QString(64,'d')"
        self.assertEqual(original.count(uniform), 4)
        digest = "0123456789abcdef" + "5c" * 24
        with tempfile.TemporaryDirectory() as d:
            folder = Path(d)
            source = folder / "expired.cpp"
            source.write_text(original.replace(uniform, 'QStringLiteral("' + digest + '")'), encoding='utf-8')
            exe, env = qt.build(source, folder, [qt.ROOT/'src/booking/decimal_range.cpp',
                                               qt.ROOT/'src/ui/scientific_coverage_presentation.cpp'])
            subprocess.run([exe], cwd=d, env=env, check=True, timeout=60)
