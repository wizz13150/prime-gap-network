"""R19. Observe only the paired adapter, before and after the first inventory."""
import unittest
from incident_paired_view import readings

GPU = 'GPU-aaaaaaaa-aaaa-aaaa-aaaa-aaaaaaaaaaaa'
LABEL = 'Selected adapter · Orchid'


class PairedMiningView(unittest.TestCase):
    def test_existing_worker_attaches_in_both_orders_without_another_start(self):
        for order, states in readings().items():
            with self.subTest(order=order):
                self.assertEqual((states['commands'], states['links']), (0, 0))
                for key, positions in [('attached', '250'), ('again', '620')]:
                    card = states[key]
                    self.assertEqual(card['selected'], [GPU])
                    self.assertEqual((card['device'], card['ticket']), (GPU, 'a' * 64))
                    self.assertEqual((card['phase'], card['position']), ('Searching', positions))
                    self.assertEqual(card['cards'], [{'id': GPU, 'name': LABEL, 'active': True}])
                    self.assertEqual(card['description'], LABEL + ': MINING')
                    self.assertEqual(card['dot'], '#69efc5')
                    rate, = card['rates']
                    self.assertEqual((rate['id'], rate['positions_per_second']), (GPU, 6000))
                    self.assertTrue(rate['counter_fresh'])

    def test_link_loss_recovery_and_stop_preserve_position_without_live_speed(self):
        for order, states in readings().items():
            with self.subTest(order=order):
                for key, phase, positions in [('lost', 'Reconnecting', '250'),
                                              ('beforeNewSample', 'Waiting for current telemetry', '250'),
                                              ('stopped', 'Paused', '620')]:
                    card = states[key]
                    self.assertEqual((card['phase'], card['position']), (phase, positions))
                    self.assertEqual(card['selected'], [GPU])
                    self.assertEqual((card['device'], card['ticket']), (GPU, 'a' * 64))
                    self.assertFalse(card['cards'][0]['active'])
                    self.assertNotIn('positions_per_second', card['rates'][0])
                self.assertFalse(states['beforeNewSample']['rates'][0]['counter_fresh'])
                self.assertEqual(states['stopped']['dot'], '#ef6b72')
                self.assertEqual(states['stopped']['description'], LABEL + ': INACTIVE')

    def test_unknown_activity_has_its_own_badge_and_explanation(self):
        for order, states in readings().items():
            phases = {'lost': 'Reconnecting', 'beforeNewSample': 'Waiting for current telemetry'}
            if order == 'late':
                phases['waiting'] = 'Starting'
            for key, phase in phases.items():
                with self.subTest(order=order, key=key):
                    card = states[key]
                    if key == 'waiting':
                        step = card['startup_step']
                        self.assertTrue(step['visible'])
                        self.assertEqual(step['active'], 'network')
                        self.assertGreaterEqual(step['step_elapsed_s'], 0)
                        self.assertEqual(card['phase'], f"Joining the network · {step['step_elapsed_s']} s")
                    else:
                        self.assertEqual(card['phase'], phase)
                    self.assertEqual(card['dot'], '#ffad4a')
                    self.assertEqual(card['tip'], LABEL + ': ' + phase.upper())
                    self.assertEqual(card['description'], card['tip'])
                    self.assertFalse(card['cards'][0]['active'])
