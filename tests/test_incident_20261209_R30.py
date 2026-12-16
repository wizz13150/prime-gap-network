"""R30. Only measured reports may be green. Export the remaining valid fields."""
import io
import json
import sys
import unittest
import zipfile

from incident_diagnostic_views import SRC, readings


class ReportMeasurements(unittest.TestCase):
    def test_unmeasured_and_partly_measured_folders(self):
        rows = readings()['reports']
        for case in ('listing', 'absent', 'wrongTypes'):
            with self.subTest(case=case):
                for series in ('reports', 'audits'):
                    self.assertEqual(rows[case][series]['state'], 'Not measured')
        for case, known, missing in [('reportsOnly','reports','audits'),('auditsOnly','audits','reports')]:
            self.assertEqual(rows[case][known]['state'], 'OK')
            self.assertEqual(rows[case][missing]['state'], 'Not measured')

    def test_unreadable_file_and_missing_age_are_not_successes(self):
        rows = readings()['reports']
        self.assertEqual(rows['damage'], 'unreadable file')
        for case in ['unreadable', 'missingAge']:
            with self.subTest(case=case):
                self.assertEqual(rows[case]['reports']['state'], 'Not measured')
        self.assertEqual(rows['empty']['reports']['state'], 'OK')
        self.assertEqual(rows['good']['reports']['state'], 'OK')
        self.assertEqual(rows['old']['reports']['state'], 'To watch')
        self.assertEqual(rows['mixed']['reports']['state'], 'To watch')
        self.assertIn('unreadable', rows['mixed']['reports']['evidence'])
        self.assertIn('1 report(s)', rows['mixed']['reports']['evidence'])

    def test_export_keeps_verified_fields_and_drops_badly_named_field(self):
        sys.path.insert(0, str(SRC/'engine/runtime_host'))
        try:
            from horizon_diagnostics import export
        finally:
            sys.path.pop(0)
        sample = {'positions': '17000', 'phase': 'Paused', 'report_label': 'discard-me'}
        raw = {'schema': 'PGN_DIAGNOSTIC_CAPTURE_V1', 'samples': [sample, {'phase':'Unknown'}]}
        with zipfile.ZipFile(io.BytesIO(export(json.dumps(raw).encode()))) as archive:
            saved = json.loads(archive.read('diagnostics.json'))
        self.assertEqual(saved['removed_fields'], 1)
        self.assertEqual(saved['samples'], [{'positions':'17000', 'phase':'Paused'}, {'phase':'Unknown'}])
