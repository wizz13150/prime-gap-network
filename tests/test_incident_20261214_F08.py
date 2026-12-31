"""F08. Older devices stay observable with the two current images. No hardware run."""
import unittest

from incident_gpu_compatibility import observe, prepare


class OlderDeviceAdmission(unittest.TestCase):
    def test_older_cards_are_seen_and_never_started_on_both_architectures(self):
        facts = observe()
        for key, cc in [('pascal','6.1'),('volta','7.0'),('turing','7.5'),('unknown','N/A')]:
            with self.subTest(model=key):
                device = facts['devices'][key]
                self.assertEqual(device['compute_capability'],cc)
                self.assertIsNone(device['implementation_architecture'])
                self.assertEqual(facts['reported'][key]['uuid'],device['id'])
                self.assertFalse(facts['reported'][key]['supported_cc'])
                self.assertFalse(any(facts['admission'][key].values()))
                self.assertEqual(facts['light'][key],dict(gpu='',arch='',buttons=[]))
        self.assertEqual(facts['reported']['volta']['shared_optin_bytes'],98304)
        self.assertEqual(facts['light']['legacy'],dict(gpu='',arch='',buttons=[]))

    def test_larger_or_preferred_incompatible_device_never_gets_a_button(self):
        facts = observe()
        ids = {key:row['id'] for key,row in facts['devices'].items()}
        self.assertEqual(facts['light']['mixed'],dict(gpu=ids['ada'],arch='89',buttons=[ids['ada']]))
        resumed = facts['light']['voltaResume']
        self.assertEqual(resumed['gpu'],ids['blackwell'])
        self.assertEqual(resumed['arch'],'120')
        self.assertCountEqual(resumed['buttons'],[ids[k] for k in ['ampere','ada','blackwell']])

    def test_full_node_reports_each_unsupported_uuid_without_starting_work(self):
        cases = ['volta','turing','pascal','unknown']
        sample = prepare(cases)
        self.assertEqual(sample['profiles'],[])
        self.assertFalse(sample['mining_started'])
        self.assertFalse(sample['allocation_requested'])
        ids = [observe()['devices'][k]['id'] for k in cases]
        self.assertEqual([row['id'] for row in sample['unsupported']],ids)
        for name,row in zip(cases,sample['unsupported']):
            # Turing has an engine of its own; this folder does not hold it.
            self.assertIn('engine file is missing' if name=='turing' else 'No qualified optimized image',row['reason'])
