"""C24. The same published profile can label two miners while a third declines."""
import hashlib
import unittest
from incident_mode_view import ranking


class RankedNames(unittest.TestCase):
    def test_only_confirmed_names_request_the_two_signatures_and_the_binding(self):
        offered = ranking()['publish']
        self.assertEqual(offered['count'], 2)
        accepted, second, declined = offered['actors']
        for miner in (accepted, second):
            self.assertEqual((miner['confirmed'], miner['steps']), ('OrioleTest', 'NSP'))
        self.assertEqual((declined['confirmed'], declined['reads'], declined['steps']), ('', 0, ''))
        self.assertEqual(len({entry['id'] for entry in offered['actors']}), 3)

    def test_clean_peer_groups_only_the_consented_miners_and_keeps_every_position(self):
        peer = ranking()['peer']
        self.assertTrue(peer['clean'])
        self.assertEqual(len(peer['ranking']), 2)
        self.assertEqual(peer['table'], [
            {key: row[key] for key in ('id', 'display', 'positions')} for row in peer['ranking']])
        shared, private = peer['ranking']
        profile = '0014' + 'c' * 40
        profile_id = hashlib.sha256(('PGN/SOCIAL/ACTIVITY-PROFILE/1\n' + profile).encode()).hexdigest()
        self.assertEqual((shared['profile'], shared['id']), (profile, profile_id))
        self.assertEqual(shared['aliases'], [f'0014{n:040x}' for n in (1, 2)])
        self.assertTrue(shared['display'].startswith('OrioleTest · '))
        self.assertEqual((shared['positions'], private['positions']), ('20', '3'))
        self.assertEqual(private['aliases'], [f'0014{3:040x}'])
        self.assertEqual(private['profile'], '')
        self.assertEqual(private['id'], ranking()['publish']['actors'][2]['id'])
        self.assertEqual(private['display'], 'Miner ' + private['id'][:8] + '…' + private['id'][-6:])
