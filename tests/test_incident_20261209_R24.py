"""R24. Names on the mining header, Chat and Miners. Only accepted activity ranks."""
import unittest
from incident_work_views import names


class PublicNames(unittest.TestCase):
    def test_confirmed_profile_node_without_activity_and_private_draft(self):
        views = names()['current']
        miner, node, draft = views['1'], views['2'], views['3']
        self.assertEqual((miner['name'], miner['observed']), ('PROFILE · IrisTest', 'IrisTest'))
        self.assertTrue(miner['address'])
        self.assertGreater(miner['links'], 0)
        self.assertEqual(miner['nodeReads'], 0)
        self.assertEqual((node['name'], node['observed']), ('PROFILE · CedarTest', 'CedarTest'))
        self.assertEqual((node['address'], node['links'], node['nodeReads']), ('', 0, 1))
        self.assertIn('not published', draft['name'])
        self.assertEqual(draft['observed'], '')
        self.assertEqual(views['signatures'], 0)

    def test_chat_and_rank_keep_their_ids_and_explain_anonymous_miners(self):
        reader = names()['current']['reader']
        self.assertTrue(reader['visible'])
        chat, ranks = reader['chat'], reader['ranking']
        self.assertEqual(set(chat), {'0014' + c*40 for c in '123'})
        self.assertEqual(chat['0014' + '1'*40], 'IrisTest')  # a chat line shows the name alone; its key stays on the item
        self.assertEqual(chat['0014' + '2'*40], 'CedarTest')
        self.assertEqual(chat['0014' + '3'*40], 'Miner 3333…3333')
        self.assertEqual(set(ranks), {'1'*64, '3'*64})
        self.assertTrue(ranks['1'*64]['text'].startswith('IrisTest · '))
        self.assertIn('IrisTest', ranks['1'*64]['paint'])
        self.assertNotIn('No public name', ranks['1'*64]['paint'])
        self.assertEqual(ranks['3'*64]['text'], 'Miner 33333333…333333')
        self.assertIn('No public name linked yet', ranks['3'*64]['paint'])
        self.assertNotIn('DraftOnly', str(reader))

    def test_changed_anchor_never_supplies_a_stale_verified_name(self):
        reader = names()['replaced']['reader']
        self.assertEqual(len(reader['chat']), 3)
        self.assertTrue(all(name.startswith('Miner ') for name in reader['chat'].values()))
        self.assertFalse(reader['visible'] and reader['ranking'])
        self.assertNotIn('IrisTest', str(reader))
        self.assertNotIn('CedarTest', str(reader))
