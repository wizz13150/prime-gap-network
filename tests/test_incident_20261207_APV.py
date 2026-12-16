"""APV. The table owns the stage even when only the latest 64 reports are live."""
import unittest
from incident_work_screen import readings, embedded


class AuditRail(unittest.TestCase):
    def test_exact_two_older_assignments_are_violet_in_table_and_rendered_rail(self):
        frame = readings()
        live = frame['activity']['live_audits']['rows']
        self.assertEqual(len(live), 64)
        self.assertEqual({int(r['request_id'], 16) for r in live}, set(range(503, 567)))
        cells = frame['cells']
        self.assertEqual(len(cells), 66)
        for n in (431, 502, 561, 562):
            with self.subTest(ticket=n):
                cell = cells[f'Ticket {n}']
                self.assertEqual(cell['id'], f'{n:064x}')
                self.assertEqual(cell['stage'], 'Audits assigned')
                for field in ('color', 'bar', 'pixel'):
                    self.assertEqual(cell[field], '#ba9aee')
        self.assertEqual(cells['Ticket 512']['stage'], 'Awaiting audits')
        self.assertEqual(cells['Ticket 512']['pixel'], '#e6bd64')

    def test_embedded_markers_obey_the_table_even_if_native_stage_is_older_or_missing(self):
        markers = embedded()
        def violet(key):
            return sorted(int(row['request'], 16) for row in markers[key]
                          if row['stage'] == 'audits_assigned' and row['color'] == '#ba9aee')
        self.assertEqual(violet('withoutTable'), [561, 562])  # historical two-dot regression
        self.assertEqual(violet('current'), [431, 502, 561, 562])
        self.assertEqual(len(markers['current']), 66)
        self.assertEqual(len({r['request'] for r in markers['current']}), 66)
