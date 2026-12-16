"""A new neighbour joins at H23. H22 was available before a single H23 read failed."""
import unittest
from unittest.mock import patch

import test_ticket_h22_relay as t


class LateNeighbour(unittest.TestCase):
    def run_mesh(self, fail_once):
        case = t.Provenance('test_exact_packet_on_normal_relay_after_producer_disappears')
        self.addCleanup(case.doCleanups)
        case.setUp()
        network = {}
        node = t.wire(case.b, network, 1)
        node.relay.publish_kinds()
        self.assertEqual(node.relay.relay.snapshot()['pieces'], 1)
        failed = []
        next_block = f'{23:064x}'

        def chain(peer, source):
            read = peer._call

            def observe(method, args):
                if method == 'getblockheader' and args == [next_block]:
                    if source and fail_once and not failed:
                        failed.append(next_block)
                        raise t.f.CoreObservationError('single transient H23 header read')
                    return dict(hash=next_block, height=23, previousblockhash=t.B, confirmations=1)
                return read(method, args)
            return observe

        for peer in (case.b, case.c):
            peer.advance(23, case.root)
            self.enterContext(patch.object(peer, '_call', chain(peer, peer is case.b)))

        for _ in range(3):
            node.relay.publish_kinds()
        self.assertEqual(len(failed), int(fail_once))
        self.assertEqual(case.b.local_count(), 6)
        dest = t.wire(case.c, network, 2)
        node.core.links, dest.core.links = [2], [1]
        for _ in range(12):
            node.pump()
            dest.pump()
        self.assertEqual((node.relay.stats['errors'], dest.relay.stats['errors']), (0, 0))
        return node.relay.relay.snapshot()['pieces'], case.c.local_count()

    def test_control_h23(self):
        self.assertEqual(self.run_mesh(False), (1, 6))

    def test_h23_after_one_header_failure(self):
        self.assertEqual(self.run_mesh(True), (1, 6))


    def test_suspend_then_recover_or_detach_without_lending_the_packet(self):
        for returning in (True,False):
            with self.subTest(returning=returning):
                case = t.Provenance('test_exact_packet_on_normal_relay_after_producer_disappears')
                self.addCleanup(case.doCleanups)
                case.setUp()
                node = t.wire(case.b,{},1)
                relay, inventory = node.relay,node.relay.relay
                relay.publish_kinds()
                cache = node.kind("placed-batch")._candidates
                size = cache.bytes
                self.assertGreater(size,0)
                case.b.advance(23,case.root)
                tip = case.b.tip
                read = case.b._call
                unavailable = True

                def observe(method,args):
                    if method == "getblockheader" and args == [tip]:
                        if unavailable:
                            raise t.f.CoreObservationError("missing tip")
                        return dict(hash=tip,height=23,confirmations=1,
                                    previousblockhash=t.B if returning else t.f.FORK)
                    if method == "getblockhash" and args == [22]:
                        return t.B if returning else t.f.FORK
                    return read(method,args)

                with patch.object(case.b,"_call",observe):
                    for _ in range(3):
                        relay.publish_kinds()
                        self.assertEqual(relay.reannounce(["placed-batch"]),0)
                        self.assertEqual(inventory.snapshot()["pieces"],0)
                        self.assertEqual(cache.bytes,size)
                    unavailable = False
                    relay.publish_kinds()
                    self.assertEqual(relay.reannounce(["placed-batch"]),int(returning))
                    self.assertEqual(cache.bytes,size if returning else 0)
                    self.assertEqual(relay.stats["errors"],0)

    def test_unready_head_then_depth_passed(self):
        case = t.Provenance('test_exact_packet_on_normal_relay_after_producer_disappears')
        self.addCleanup(case.doCleanups)
        case.setUp()
        node = t.wire(case.b,{},1)
        relay = node.relay
        relay.publish_kinds()
        cache = node.kind("placed-batch")._candidates
        size = cache.bytes
        with patch.object(case.b,"_head",return_value=dict(case.b._head(),ready=False)):
            relay.publish_kinds()
            self.assertEqual(relay.reannounce(["placed-batch"]),0)
            self.assertEqual(cache.bytes,size)
        case.b.advance(167,case.root)
        relay.publish_kinds()
        self.assertEqual(relay.reannounce(["placed-batch"]),0)
        self.assertEqual(cache.bytes,0)


    def test_bad_ancestor_answer_on_skipped_height_is_not_a_fork(self):
        case = t.Provenance('test_exact_packet_on_normal_relay_after_producer_disappears')
        self.addCleanup(case.doCleanups)
        case.setUp()
        node = t.wire(case.b,{},1)
        relay = node.relay
        relay.publish_kinds()
        case.b.advance(24,case.root)
        read = case.b._call

        def incomplete(method,args):
            if method == 'getblockhash' and args == [22]:
                return None
            return read(method,args)

        with patch.object(case.b,'_call',incomplete):
            relay.publish_kinds()
            self.assertEqual(relay.reannounce(["placed-batch"]),0)
        relay.publish_kinds()
        self.assertEqual(relay.reannounce(["placed-batch"]),1)
        self.assertEqual(relay.stats["errors"],0)


if __name__ == '__main__':
    unittest.main()
