"""PGN-N15-2/3/5. Restart on a parent, then catch up past its child. No node."""
from unittest.mock import patch
import unittest
import test_h22_restart as r
import test_ticket_h22_relay as t


class Gap(unittest.TestCase):
    def setUp(self):
        c = self.c = r.Restart('test_new_neighbour_after_h23_restart')
        self.addCleanup(c.doCleanups)
        c.setUp()
        c.peer.height, c.peer.tip = 21, t.P
        read = c.peer._call
        def call(method, args):
            if method == 'getblockhash' and args == [21]:
                return t.P
            if method == 'getblockheader' and args == ['88'*32]:
                return dict(hash=args[0], height=20, previousblockhash='87'*32,
                            confirmations=c.peer.height-19)
            return read(method, args)
        self.enterContext(patch.object(c.peer, '_call', call))

    def observe(self, earlier_packet, middle):
        c = self.c
        relay = c.node.relay
        kind = c.node.kind('placed-batch')
        if earlier_packet:
            # The restart has already learned a genuine previous packet, unrelated to H22.
            c.peer.roots[t.P] = c.peer.batch.root
            packet = kind.encode(t.P,'88'*32,c.peer.batch.root,c.peer.rows)
            self.assertIs(kind.verify(packet), True)
            kind.deliver(packet)
        for _ in range(3):
            relay.publish_kinds()
        if middle:
            c.advance(22)
            c.unavailable = middle == 'unavailable'
            relay.publish_kinds()
            c.unavailable = False
        c.advance(23)
        for _ in range(4):
            relay.publish_kinds()
        c.fresh.roots[t.P] = c.peer.batch.root
        dest = t.wire(c.fresh,c.network,2)
        c.node.core.links,dest.core.links = [2],[1]
        for _ in range(12):
            c.node.pump()
            dest.pump()
        counts = c.peer.local_count(), c.fresh.local_count()
        print('H21-packet',earlier_packet,'middle',middle,'local/neighbor H22',counts,
              'relay errors',relay.stats['errors'],dest.relay.stats['errors'])
        self.assertEqual((relay.stats['errors'],dest.relay.stats['errors']), (0,0))
        self.assertEqual(counts, (6,6))

    def test_skip(self):
        self.observe(True, None)
    def test_missed_body(self):
        self.observe(True, 'unavailable')
    def test_normal(self):
        self.observe(True, 'seen')
    def test_no_prior_packet(self):
        self.observe(False, None)

class BusyHistory(unittest.TestCase):
    def test_busy_history_does_not_suspend_verified_tip(self):
        import sqlite3
        c = r.Restart('test_new_neighbour_after_h23_restart')
        self.addCleanup(c.doCleanups)
        c.setUp()
        c.advance(22)
        relay = c.node.relay
        with patch.object(c.peer.batches, 'candidate_parents',
                          side_effect=sqlite3.OperationalError('database is locked'), create=True):
            relay.publish_kinds()
            recovered = relay.reannounce(['placed-batch'])
            cache = c.node.kind('placed-batch')._candidates
            print('locked history, verified heights', sorted(cache.live), 'suspended', cache.suspended,
                  'published', recovered)
            self.assertIn(22, cache.live)
            self.assertEqual(recovered, 1)

if __name__ == '__main__':
    unittest.main()
