"""Offline qualification of the Corpus peers with the real wire and scheduler."""

from collections import Counter, defaultdict, deque
from pathlib import Path
from queue import Queue
from threading import Event
from time import perf_counter
import unittest
from unittest.mock import patch

from extra_corpus_miner import RetainedMinerReports
from extra_corpus_sharing import _share_connection
from extra_corpus_replication import ALL, Replication
from extra_corpus_store import ReportIdentity
from extra_corpus_wire import MINER_SERVICE, NODE_SERVICE, chunks, decode, encode, encode_report, peer_roles


GENESIS = '1' * 64


def key(number):
    return ReportIdentity(GENESIS, f'{number:064x}', '0014' + '3' * 40, '2' * 64)


def exact(index):
    return ((105, 2000),) if not index else ()


class Inventory:
    def __init__(self, reports):
        self.reports = {report: report for report in reports}

    def is_current(self, _):
        return True


class Store:
    def __init__(self, initial):
        self.saved = {report: ALL for report in initial}

    def durable_inventory(self):
        return self.saved.copy()

    def read_verified_centile(self, report, index, verify):
        if index in self.saved.get(report, ()) and verify(report, index, exact(index)):
            return exact(index)
        return None

    def write_received_centile(self, report, index, gaps, verify):
        if not verify(report, index, gaps):
            return 'invalid'
        self.saved[report] = self.saved.get(report, frozenset()) | {index}
        return 'saved'


class Bench:
    def __init__(self, reports, genesis=GENESIS):
        self.now = 0
        self.genesis = genesis
        self.live = {1: NODE_SERVICE, 2: NODE_SERVICE}
        self.inbox = defaultdict(deque)
        self.count = Counter()
        self.filter = lambda sender, target, payload: [payload]
        self.inventory = Inventory(reports)
        self.nodes = []

    def inject(self, sender, target, payload):
        self.inbox[target].append(dict(peer=sender, payload=payload))

    def node(self, sender, initial=(), check=lambda report, index, gaps: gaps == exact(index)):
        class Core:
            def call(_, method, params):
                if method == 'pgncorpuspoll':
                    return self.inbox[sender].popleft() if self.inbox[sender] else None
                if method != 'pgncorpussend':
                    raise AssertionError(method)
                peer, payload = params
                if peer not in self.live:
                    return False
                self.count[sender, peer, decode(payload)['t']] += 1
                for frame in self.filter(sender, peer, payload):
                    self.inject(sender, peer, frame)
                return True

        store = Store(initial)
        node = Replication(Core(), self.genesis, clock=lambda: self.now, reference=lambda rpc, report: report,
                           verify=check, peers=lambda rpc, names: {p: role for p, role in self.live.items() if p != sender})
        node.bind(self.inventory, store)
        self.nodes.append((sender, node, store))
        return node, store

    def advance(self, steps):
        for _ in range(steps):
            self.now += .05
            for peer, node, store in self.nodes:
                if peer in self.live:
                    node.step(store)


class ReplicationTests(unittest.TestCase):
    def test_current_native_role_overrides_version_services(self):
        class Core:
            def call(self, *_):
                return [dict(id=1, services=f'{NODE_SERVICE:x}', pgncorpus=0),
                        dict(id=2, services='0', pgncorpus=1),
                        dict(id=3, services=f'{MINER_SERVICE:x}'),
                        dict(id=4, services='0', pgncorpus=2)]

        self.assertEqual(peer_roles(Core()), {2: NODE_SERVICE, 3: MINER_SERVICE, 4: MINER_SERVICE})

    def test_each_node_says_what_the_other_holds_and_what_moved(self):
        first, second = key(1), key(2)
        bench = Bench([first, second])
        giver, _ = bench.node(1, [first])
        taker, store = bench.node(2)
        self.assertEqual(taker.nodes(), [])
        bench.advance(200)
        self.assertEqual(store.saved, {first: ALL})
        self.assertEqual([(row['id'], row['lists']) for row in taker.nodes()], [('1', 1)])
        self.assertEqual([(row['peer'], row['ticket'], row['outgoing']) for row in taker.transfers()], [('1', first, False)])
        self.assertEqual([(row['peer'], row['ticket'], row['outgoing']) for row in giver.transfers()], [('2', first, True)])
        self.assertIsNone(taker.nodes()[0]['incoming'])  # it arrived more than five seconds ago
        bench.live.pop(1)
        bench.advance(100)
        self.assertEqual((taker.nodes(), taker.transfers()), ([], []))

    def test_a_node_that_tells_its_lists_again_is_still_known(self):
        # Two nodes with thousands of lists never finish telling them together: Recovery waited and its card did nothing.
        reports = [key(number) for number in range(1, 201)]
        bench = Bench(reports)
        node, _ = bench.node(1, reports[:-1])
        bench.node(2, reports[:-1])
        bench.advance(200)
        absent = reports[-1]
        self.assertEqual(node.source(absent, discovery=True), (None, set()))
        again = encode(dict(t='have', v=[], e=987654321, p=0, n=300))
        bench.inject(2, 1, again)
        bench.advance(2)
        self.assertEqual(node.pages[2][:2], (987654321, 300))
        self.assertEqual(node.source(absent, discovery=True), (None, set()))
        self.assertEqual([row['lists'] for row in node.nodes()], [199])

    def test_a_node_that_tells_its_lists_slowly_is_waited_for_fifteen_seconds(self):
        reports = [key(1), key(2)]
        bench = Bench(reports)
        bench.filter = lambda sender, target, payload: [] if decode(payload)['t'] == 'have' else [payload]
        node, _ = bench.node(1, [])
        bench.node(2, [])
        for page in range(14):
            bench.inject(2, 1, encode(dict(t='have', v=[], e=5, p=page, n=300)))
            bench.advance(20)
        self.assertEqual(node.source(reports[0], discovery=True), ('available', set(ALL)))
        bench.inject(2, 1, encode(dict(t='have', v=[], e=5, p=14, n=300)))
        bench.advance(40)
        self.assertEqual(node.source(reports[0], discovery=True), (None, set()))

    def test_the_address_of_a_connection_is_kept_without_its_port(self):
        class Core:
            def call(self, *_):
                return [dict(id=1, services='0', pgncorpus=1, addr='192.0.2.7:31569'),
                        dict(id=2, services='0', pgncorpus=1, addr='[2001:db8::1]:31569')]

        names = {9: 'left'}
        peer_roles(Core(), names)
        self.assertEqual(names, {1: '192.0.2.7', 2: '2001:db8::1'})

    def test_loss_then_duplicates(self):
        report = key(1)
        bench = Bench([report])
        bench.node(1, [report])
        _, store = bench.node(2)

        def faulty(sender, target, payload):
            if decode(payload)['t'] == 'data':
                return [] if bench.count[1, 2, 'data'] == 1 else [payload, payload]
            return [payload]

        bench.filter = faulty
        bench.advance(500)
        self.assertEqual(store.saved, {report: ALL})
        self.assertEqual(bench.count[2, 1, 'ask'], 2)

    def test_bad_source_and_disconnection_both_fall_back_to_miner(self):
        for disconnect in (False, True):
            with self.subTest(disconnect=disconnect):
                report = key(1)
                bench = Bench([report])
                bench.live[3] = MINER_SERVICE
                bench.node(1, [report])
                _, store = bench.node(2)

                def faulty(sender, target, payload):
                    frame = decode(payload)
                    if sender == 1 and frame['t'] == 'data':
                        if disconnect:
                            bench.live.pop(1, None)
                            return []
                        frame['v'][0][1] = [['999', 2000]]
                        return [encode(frame)]
                    if target == 3 and frame['t'] == 'ask':
                        self.assertGreater(bench.count[2, 1, 'ask'], 0)
                        for reply in chunks('data', report, [(i, exact(i)) for i in frame['i']], frame['q']):
                            bench.inject(3, 2, reply)
                    return [payload]

                bench.filter = faulty
                bench.advance(450)
                self.assertEqual(store.saved, {report: ALL})
                self.assertEqual(bench.count[2, 1, 'ask'], 1)
                self.assertEqual(bench.count[2, 3, 'ask'], 1)

    def test_reversed_push_before_audit_and_miner_departure(self):
        canonical = key(1)
        report = ReportIdentity(GENESIS, canonical.physical_request, 'ab' * 500, canonical.a2)
        gaps = tuple((101 + i * 2, 2000) for i in range(225))
        bench = Bench([])
        bench.live[3] = MINER_SERVICE
        node, store = bench.node(2, check=lambda report, index, actual: actual == gaps)
        frames = list(chunks('push', report, [(5, gaps)]))
        for frame in reversed(frames + frames[-1:]):
            bench.inject(3, 2, frame)
        bench.advance(10)
        self.assertEqual(store.saved, {})
        del bench.live[3]
        bench.advance(80)
        node.bind(Inventory([report]), store)
        bench.advance(10)
        self.assertEqual(store.saved, {report: {5}})

    def test_4200_ticket_catch_up(self):
        reports = [key(n) for n in range(1, 4201)]
        bench = Bench(reports)
        bench.node(1, reports)
        replica, store = bench.node(2)
        started = perf_counter()
        steps = 0
        while len(store.saved) != len(reports) or replica.pending:
            bench.advance(10)
            steps += 10
            self.assertLess(steps, 40000, (len(store.saved), len(replica.pending),
                                          bench.count[2, 1, 'ask'], bench.count[1, 2, 'data']))
        self.assertEqual(store.saved, {report: ALL for report in reports})
        self.assertEqual(bench.count[2, 1, 'ask'], len(reports))
        print(f'Corpus catch-up: {len(reports)} tickets, {len(reports) * 100} centiles, '
              f'{bench.count[1, 2, "data"]} data frames, {steps} simulated ticks, '
              f'{perf_counter() - started:.3f} s wall time')


class MinerLaneTests(unittest.TestCase):
    def test_receipt_without_staged_report_cannot_push(self):
        reports = RetainedMinerReports(GENESIS, ())
        unposted = dict(genesis=GENESIS, request=key(1).physical_request, staged_parent=None)
        with patch('extra_corpus_miner.read_state', return_value=unposted):
            self.assertIsNone(reports._read(Path('.'), Path(unposted['request'] + '.json')))

    def test_miner_pushes_first_and_only_answers_an_incoming_request(self):
        report = key(1)
        inbox = Queue()
        stop = Event()
        frames = []

        class Reports:
            def next_push(self):
                return report

            def frames(self, kind, identity):
                return chunks(kind, identity, [(0, exact(0))])

            def reply(self, identity, indices, token):
                return chunks('data', identity, [(i, exact(i)) for i in indices], token)

        class Connection:
            closed = Event()

            def send_corpus(self, frame):
                frames.append(decode(frame))
                if len(frames) == 1:
                    inbox.put_nowait(encode(dict(t='ask', r=encode_report(report), i=[1], q=7)).encode('ascii'))
                else:
                    stop.set()

        _share_connection(Connection(), inbox, Reports(), stop)
        self.assertEqual([frame['t'] for frame in frames], ['push', 'data'])
        self.assertEqual(frames[1]['q'], 7)
