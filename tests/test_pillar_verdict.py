"""M15. A green subset cannot stand in for all recorded incidents."""
import csv
from pathlib import Path
import tempfile
import unittest

from incident_verdict import report


class Coverage(unittest.TestCase):
    def run_report(self, code, status=None, referenced=False):
        with tempfile.TemporaryDirectory() as work:
            here=Path(work)
            for name in ('INCIDENTS.md','base-62031cb.txt','lancer.sh'):
                (here/name).write_text('synthetic', encoding='utf8')
            name='test_incident_20261208_'+code+'.py'
            row='|08|'+code+'|'
            files={name:dict(file=name, verdict=status, origin='courant', seconds=1,
                             events={name[:-3]+'.Class.method': (status,'')})} if status else {}
            ids={code:name} if status else {}
            refs={code:[(name,'Class.method')] if referenced else []}
            result=report(here,files,{code:row},refs,{} if referenced else ids,set(),{},'test','',set(),here,here)
            with (here/'incidents.tsv').open(encoding='utf-8-sig', newline='') as stream:
                total=list(csv.reader(stream,delimiter='\t'))[1][4]
            md=(here/'VERDICTS.md').read_text(encoding='utf8')
            self.assertIn(total,md)
            if status:
                self.assertIn(name,md)
            return result,total

    def test_uncovered_is_incomplete_even_outside_priority(self):
        self.assertEqual(self.run_report('ARB'),(1,'NON COUVERT'))

    def test_hardware_evidence_cannot_be_inferred_from_a_cpu_control(self):
        self.assertEqual(self.run_report('AGC','OK'),(1,'PARTIEL'))
        self.assertEqual(self.run_report('F08','OK'),(1,'PARTIEL'))
        self.assertEqual(self.run_report('C18','OK'),(1,'PARTIEL'))

    def test_partial_evidence_does_not_hide_a_failure(self):
        for state,rc in (('XFAIL',2),('SAUT',1),('ERREUR',1),('XPASS',1)):
            self.assertEqual(self.run_report('AGC',state),(rc,state))

    def test_additional_local_incidents_are_named_in_the_report(self):
        self.assertEqual(self.run_report('D39','OK'),(0,'OK'))

    def test_synthetic_stops_do_not_explain_the_original_interruption(self):
        for code in ('AD0','C09'):
            self.assertEqual(self.run_report(code,'OK',referenced=True),(1,'PARTIEL'))
