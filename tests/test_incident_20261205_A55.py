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
        # The original executable compares the *displayed* digest byte for byte.
        # It is run separately, unchanged, to retain the historical result.
        from pathlib import Path
        import subprocess
        import tempfile
        import incident_native as qt
        original=(qt.TESTS/'network_work_expired_lease_test.cpp').read_text(encoding="utf-8-sig")
        getter='return item->text(1);'
        self.assertEqual(original.count(getter),1)
        with tempfile.TemporaryDirectory() as d:
            folder=Path(d)
            source=folder/'expired.cpp'
            source.write_bytes(original.replace(getter,
                'return item->text(1).remove(QChar(0x200B));').encode())
            exe,env=qt.build(source,folder,[qt.ROOT/'src/booking/decimal_range.cpp',
                                           qt.ROOT/'src/ui/scientific_coverage_presentation.cpp'])
            subprocess.run([exe],cwd=d,env=env,check=True,timeout=60)
