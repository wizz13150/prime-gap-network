"""AGC. Ada source admission only. A real RTX 40 result is still required.

An RTX 40 is architecture 89 for Horizon and has its own image, made of sm_86 code (see test_rtx40_image.py)."""
import unittest

from incident_gpu_compatibility import build_plan, images, observe, prepare


class AdaSourceAdmission(unittest.TestCase):
    def test_device_info_admission_and_light_selection_agree(self):
        facts = observe()
        for key, capability, architecture in [('ampere','8.6',86),('ada','8.9',89),('blackwell','12.0',120)]:
            with self.subTest(model=key):
                row = facts['devices'][key]
                native = facts['reported'][key]
                self.assertEqual(row['compute_capability'],capability)
                self.assertEqual(row['implementation_architecture'],architecture)
                self.assertEqual((native['cc_major'], native['cc_minor']),tuple(map(int,capability.split('.'))))
                self.assertEqual(native['uuid'],row['id'])
                self.assertTrue(native['supported_cc'])
                self.assertEqual(facts['admission'][key],{'sm86':architecture in (86,89),'sm120':architecture==120})
                self.assertEqual(facts['light'][key],dict(gpu=row['id'],arch=str(architecture),buttons=[row['id']]))
        resumed = facts['light']['adaResume']
        self.assertEqual(resumed['gpu'],facts['devices']['ada']['id'])
        self.assertEqual(resumed['arch'],'89')

    def test_admission_checks_resources_after_a_capability_match(self):
        facts = observe()
        self.assertEqual(facts['reported']['ada']['shared_optin_bytes'],99024)
        self.assertTrue(facts['admission']['ada']['sm86'])
        for key in ['less','voltaBudget','unmapped','smallBlock']:
            with self.subTest(resources=key):
                self.assertTrue(facts['reported'][key]['supported_cc'])
                self.assertFalse(any(facts['admission'][key].values()))
        self.assertEqual(facts['reported']['less']['shared_optin_bytes'],99023)
        self.assertEqual(facts['reported']['voltaBudget']['shared_optin_bytes'],98304)

    def test_builder_never_qualifies_a_dry_run_and_runtime_pins_agree(self):
        plan, _ = build_plan()
        self.assertTrue(plan['dry_run'])
        self.assertFalse(plan['qualified'])
        self.assertEqual([row['architecture'] for row in plan['outputs']], [86,120])
        for row in plan['outputs']:
            arch = row['architecture']
            self.assertIn(f'-arch=sm_{arch}',row['command'])
            self.assertIn(f'-DPGN_RELEASE_BUILD_ARCH={arch}',row['command'])
            self.assertIn('search_worker.cu',row['command'])
        facts = observe()
        self.assertEqual(facts['source'],images.NATIVE_SOURCE)
        self.assertEqual(facts['pins']['0'*64],0)
        for arch in (86,120):
            self.assertEqual(facts['pins'][images.IMAGES['windows',arch]],arch)

    def test_full_node_rejects_missing_changed_and_unqualified_images(self):
        for kind, reason in [('absent','Missing/oversized portable module metadata'),
                             ('changed','Native image differs from module metadata'),
                             ('unqualified','Unqualified engine artifact')]:
            with self.subTest(artifact=kind), self.assertRaisesRegex(ValueError,reason):
                prepare(['ampere'],artifact=kind)
