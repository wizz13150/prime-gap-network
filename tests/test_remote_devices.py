"""Two computers of one person over a small PGN network: how they meet, what each may do, and everything that is refused."""
import json
from pathlib import Path
import random
import secrets
import sqlite3
import sys
import tempfile
import unittest
from types import SimpleNamespace
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
for part in ('runtime_host', 'gold'):
    sys.path.insert(0, str(ROOT / 'src/engine' / part))

import remote_device_service as service
from remote_device_service import ACCESS_OFF, DeviceService
from remote_device_wire import (ACCEPT, ALPN, CIRCUIT_BYTES, CIRCUIT_SECONDS, CLOSE, DATA, FRAGMENT, HEADER, LOCAL,
                                LOCAL_CIRCUIT_BYTES, LOCAL_CIRCUIT_SECONDS, MAX_APP, MAX_DEPTH, MAX_DOCUMENT, MAX_FIELDS,
                                OFFER, OPEN, REGISTER, SIZE, DeviceRelay, PinnedTLS, Pulse, canonical, frame,
                                parse_canonical, parse_frame)
from remote_devices import DeviceStore

NETWORK = '55' * 32
A_CARD, B_CARD = 'a1' * 16, 'b2' * 16
ALEX, WIZZ = '0014' + 'aa' * 20, '0014' + 'bb' * 20


class World:
    """Computers joined by Core connections; every frame passes through `wire`, where a test may read or change it."""

    def __init__(self, test):
        self.test, self.now, self.date = test, 1000.0, 1_800_000_000.0
        self.nodes, self.links, self.queue, self.seen = {}, {}, [], []
        self.wire = lambda source, target, raw: raw

    def add(self, name, subject='', cards=(), directory=None):
        directory = directory or Path(self.test.enterContext(tempfile.TemporaryDirectory()))
        node = type('Node', (), {})()
        node.events, node.card_times, node.directory, node.peers = [], [], directory, {}
        node.name, node.silent, node.paused, node.said = name, False, False, self.now

        def emit(value):
            node.events.append(json.loads(canonical(value)))
            if value['event'] == 'cards':
                node.card_times.append(self.now)

        node.service = DeviceService(directory, NETWORK, lambda peer, raw: self.send(name, peer, raw),
                                     emit, elapsed=lambda: self.now, wall=lambda: self.date)
        self.nodes[name] = node
        self.test.addCleanup(node.service.close)
        node.service.command(dict(op='me', name=name, subject=subject))
        node.cards = [dict(id=card, name=label, mining=False, stopping=False, view=dict(speed=42)) for card, label in cards]
        self.publish(node)
        return node

    @staticmethod
    def publish(node):
        node.service.command(json.loads(canonical(dict(op='cards', cards=node.cards))))

    def join(self, first, second):
        for here, there in ((first, second), (second, first)):
            self.nodes[here].peers[len(self.nodes[here].peers) + 1] = there

    def send(self, source, peer, raw):
        target = self.nodes[source].peers.get(peer)
        if target is None or target not in self.nodes:
            return False
        self.queue.append((source, target, raw))
        return True

    def skip_time(self, seconds):
        self.now += seconds
        self.date += seconds
        self.run(0.05)

    def run(self, seconds):
        end = self.now + seconds
        step = 0.05 if seconds <= 1 else 0.1
        while self.now < end:
            self.now += step
            self.date += step
            for name, node in tuple(self.nodes.items()):
                if node.paused:
                    continue
                if not node.silent and self.now - node.said >= 1:  # Horizon says its cards every second
                    node.said = self.now
                    self.publish(node)
                node.service.tick(tuple(node.peers))
            for _ in range(6):
                if not self.queue:
                    break
                moving, self.queue = self.queue, []
                for source, target, raw in moving:
                    raw = self.wire(source, target, raw)
                    if raw is None or target not in self.nodes or self.nodes[target].paused:
                        continue
                    self.seen.append(raw)
                    peer = next(key for key, value in self.nodes[target].peers.items() if value == source)
                    self.nodes[target].service.receive(peer, raw)
                    self.nodes[target].service.turn()

    def restart(self, name):
        node = self.nodes[name]
        node.service.close()
        events, peers, cards, subject = node.events, node.peers, node.cards, node.service.subject
        fresh = self.add(name, subject, directory=node.directory)
        fresh.peers, fresh.cards = peers, cards
        self.publish(fresh)
        return fresh


def last(node, kind):
    return next((each for each in reversed(node.events) if each['event'] == kind), None)


def streams(node, device):
    return {link: exchange.tls for link, exchange in node.service.exchanges.items()
            if exchange.device == device and exchange.tls is not None and exchange.tls.authenticated}


class RemoteOpenCLCardTokens(unittest.TestCase):
    def test_opencl_tokens_follow_the_existing_card_rights_and_order_journal(self):
        tokens = (A_CARD, 'opencl-uuid-00000001-0000-0000-0000-000000000001', 'opencl-pci-0000-03-1f-7')
        computer = 'd1' * 32
        store = DeviceStore(':memory:', NETWORK)
        self.addCleanup(store.close)
        store.db.execute('INSERT INTO links VALUES (?,?,?,?,?,?,0,1)', (computer, b'', b'', 'Peer', '', 1))
        store.allow(computer, [(token, True) for token in tokens])
        self.assertEqual(store.rights(computer), dict.fromkeys(tokens, True))
        worker = DeviceService.__new__(DeviceService)
        events = []
        worker.store, worker.emit, worker.off = store, events.append, lambda: False
        worker.elapsed = worker.wall = lambda: 10
        worker.revisions, worker.cards, worker.settling = {}, {}, {}
        worker.cards_frame = 0
        worker._cards([dict(id=token, name='Test GPU') for token in tokens])
        self.assertEqual(tuple(worker.cards), tokens)
        for index, token in enumerate(tokens):
            service.card_row(dict(worker.cards[token], command=True, revision=worker.revisions[token]))
            for offset, action in enumerate(('start', 'stop', 'recover')):
                order = dict(id=f'{3 * index + offset:032x}', card=token, action=action, revision=worker.revisions[token])
                self.assertEqual(worker._obey(computer, order)['state'], 'asked')
                self.assertEqual((events[-1]['card'], events[-1]['action']), (token, action))
                self.assertEqual(store.order(order['id'])['card'], token)
        store.allow(computer, [(tokens[-1], False)])
        self.assertEqual(worker._obey(computer, dict(order, id='e1' * 16))['state'], 'refused')
        self.assertEqual(len(events), 9)
        for invalid in ('OPENCL-PCI-0000-03-1f-7', 'opencl-pci-0000:03:1f.7', 'opencl-pci-0000-03-20-0'):
            with self.assertRaises(ValueError):
                DeviceService._check_order(dict(order, card=invalid))


    def test_existing_peers_keep_cuda_card_updates_and_orders(self):
        self.assertEqual(list(ALPN.items()), [('pgn-dev/5', 5), ('pgn-dev/4', 4), ('pgn-dev/3', 3), ('pgn-dev/2', 2)])
        pci = 'opencl-pci-0000-03-1f-7'
        tokens = (A_CARD, pci)
        computer = 'd1' * 32
        for version in (2, 3, 4):
            with self.subTest(version=version):
                rights = dict.fromkeys(tokens, True)
                sender = DeviceService.__new__(DeviceService)
                wire = []
                sender.store = SimpleNamespace(rights=lambda _: rights)
                sender._write = lambda _, value: wire.append(value)
                sender.elapsed = lambda: 10
                sender.revisions, sender.cards, sender.outgoing = {}, {}, {}
                sender.cards_frame = sender.state_seq = 0
                sender._cards([dict(id=token, name='Test GPU') for token in tokens])
                tls = SimpleNamespace(version=version, outgoing=SimpleNamespace(pending=0))
                outgoing = service.Exchange(10, computer, False, tls=tls)
                incoming = service.Exchange(10, computer, True, tls=tls)
                receiver = DeviceService.__new__(DeviceService)
                receiver._write = lambda *_: None
                sender._publish(outgoing, 10)
                full = wire.pop()
                receiver._snapshot(incoming, full, 10)
                visible = set(tokens if version == 4 else (A_CARD,))
                self.assertEqual(set(outgoing.granted), visible)
                self.assertEqual(set(incoming.seen_cards), visible)

                # Revoking the new card never adds it to a legacy card update.
                rights[pci] = False
                sender._publish(outgoing, 12)
                if version == 4:
                    revoke = wire.pop()
                    self.assertEqual(revoke['revoke'], [pci])
                    receiver._snapshot(incoming, revoke, 12)
                    self.assertFalse(incoming.seen_cards[pci]['command'])
                self.assertEqual(wire, [])
                self.assertTrue(incoming.seen_cards[A_CARD]['command'])

                # A session may rotate after an order has entered the queue.
                orders = [dict(id=f'{index:032x}', card=card, action='start', revision=sender.revisions[card])
                          for index, card in enumerate(tokens)]
                sender.outgoing[computer] = {order['id']: dict(order=order, since=10, sent=False) for order in orders}
                sender._send_orders(outgoing, 12)
                self.assertEqual({order['card'] for order in wire.pop()['orders']}, visible)
                if version < 4:
                    with self.assertRaises(ValueError):
                        receiver._receive_orders(incoming, dict(kind='order', lease=1, orders=orders), 12)


class RemoteDevices(unittest.TestCase):
    def world(self, relay=True):
        world = World(self)
        world.alex = world.add('ALEX', ALEX)
        world.wizz = world.add('WIZZ', WIZZ, [(A_CARD, 'RTX 3090'), (B_CARD, 'RTX 3060')])
        if relay:
            world.add('stranger')
            world.join('ALEX', 'stranger')
            world.join('WIZZ', 'stranger')
        else:
            world.join('ALEX', 'WIZZ')
        return world

    def meet(self, world, first='ALEX', second='WIZZ'):
        first, second = world.nodes[first], world.nodes[second]
        for node in (first, second):
            node.service.command(dict(op='add'))
        first.service.command(dict(op='join', code=last(second, 'state')['code']))
        world.run(4)
        return first, second

    def pair(self, world, rights=((A_CARD, True),), first='ALEX', second='WIZZ', reverse=()):
        first, second = self.meet(world, first, second)
        self.assertEqual([last(node, 'state')['step'] for node in (first, second)], ['compare', 'compare'])
        for node in (first, second):
            node.service.command(dict(op='compared', same=True))
        first.service.command(dict(op='allow', cards=[dict(id=card, see=True, command=command) for card, command in reverse]))
        second.service.command(dict(op='allow', cards=[dict(id=card, see=True, command=command) for card, command in rights]))
        world.run(8)
        self.assertEqual([last(node, 'state')['step'] for node in (first, second)], ['linked', 'linked'])
        for node in (first, second):
            node.service.command(dict(op='finish'))
        return first.service.me, second.service.me

    def look(self, world, seconds=4):
        world.alex.service.command(dict(op='watch', on=True))
        world.run(seconds)
        return {row['id']: row for row in (last(world.alex, 'cards') or dict(cards=[]))['cards']}

    def ask(self, world, action, card=A_CARD, seconds=4):
        world.alex.service.command(dict(op='order', device=world.wizz.service.me, card=card, action=action, id='local'))
        world.run(seconds)
        return [each for each in world.wizz.events if each['event'] == 'order']

    # ---- The extra corpus of the other computer ----------------------------------------------------------------------
    @staticmethod
    def corpus_seen(node):
        return {row['name']: row['corpus'] for row in last(node, 'state')['computers']}

    def test_a_linked_computer_says_whether_it_keeps_the_extra_corpus(self):
        world = self.world()
        self.pair(world)
        self.look(world)
        self.assertIsNone(self.corpus_seen(world.alex)['WIZZ'])  # Horizon has not said it yet: unknown, never "off"
        kept = dict(state='on', lists=1200, audited=1500)
        world.wizz.service.command(dict(op='corpus', corpus=kept))
        world.run(2)
        self.assertEqual(self.corpus_seen(world.alex), dict(ALEX=None, WIZZ=kept))
        self.assertIsNone(self.corpus_seen(world.wizz)['ALEX'])
        sent = []
        write = world.wizz.service._write
        world.wizz.service._write = lambda exchange, value: (sent.append(value), write(exchange, value))
        for lists in range(1201, 1221):  # one more list a second
            world.wizz.service.command(dict(op='corpus', corpus=dict(kept, lists=lists)))
            world.run(1)
        said = [each for each in sent if type(each) is dict and each['kind'] == 'corpus']
        self.assertLessEqual(len(said), 5)
        world.run(5)
        self.assertEqual(self.corpus_seen(world.alex)['WIZZ']['lists'], 1220)
        world.wizz.service.command(dict(op='remove', device=world.alex.service.me))
        world.run(4)
        self.assertNotIn('WIZZ', self.corpus_seen(world.alex))
        self.assertEqual(world.alex.service.corpora, {})

    def test_what_a_computer_said_of_its_corpus_ends_with_its_run(self):
        world = self.world()
        self.pair(world)
        self.look(world)
        world.wizz.service.command(dict(op='corpus', corpus=dict(state='on', lists=1200, audited=1500)))
        world.run(2)
        self.assertEqual(self.corpus_seen(world.alex)['WIZZ']['lists'], 1200)
        world.wizz = world.restart('WIZZ')  # opened again, and this time it does not speak of an extra corpus
        world.run(40)
        shown = {row['name']: row for row in last(world.alex, 'state')['computers']}['WIZZ']
        self.assertTrue(shown['online'])
        self.assertIsNone(shown['corpus'])

    def test_a_late_greeting_of_the_old_run_takes_nothing_back(self):
        world = self.world()
        self.pair(world)
        self.look(world)
        alex, wizz = world.alex.service, world.wizz.service.me
        old = next(each for each in alex.exchanges.values() if each.device == wizz and each.peer_meta)
        said = dict(state='on', lists=1200, audited=1500)
        alex.corpora[wizz] = 'f' * 16, said  # the new run has already greeted and spoken
        alex._heard(old, dict(old.peer_meta, name='WIZZ 2'), world.now)
        self.assertEqual(alex.corpora[wizz], ('f' * 16, said))

    def test_a_first_greeting_that_arrives_after_the_new_run_takes_nothing_back(self):
        world = self.world()
        self.pair(world)
        self.look(world)
        alex, wizz = world.alex.service, world.wizz.service.me
        link, new = next((link, each) for link, each in alex.exchanges.items() if each.device == wizz and each.peer_meta)
        said = dict(state='on', lists=1200, audited=1500)
        alex._message(link, new, dict(kind='corpus', corpus=said), world.now)
        old = service.Exchange(new.opened - 5, wizz, False, tls=new.tls)  # opened by the previous run, never read until now
        late = dict(new.peer_meta, epoch='a' * 16)
        alex._heard(old, late, world.now)
        self.assertEqual(alex.corpora[wizz], (new.peer_meta['epoch'], said))
        alex._message(('late', 1), old, dict(kind='corpus', corpus=dict(said, lists=3)), world.now)
        self.assertEqual(alex.corpora[wizz][1], said)
        before = service.Exchange(new.opened - 5, wizz, False, tls=SimpleNamespace(version=2))  # the same, from Beta 150
        alex._heard(before, dict(late), world.now)
        self.assertEqual(alex.corpora[wizz], (new.peer_meta['epoch'], said))
        alex.corpora.pop(wizz)  # it came back in a version without an extra corpus
        alex._message(('late', 1), old, dict(kind='corpus', corpus=said), world.now)
        self.assertNotIn(wizz, alex.corpora)

    def test_a_computer_still_in_beta_150_keeps_its_link_and_says_nothing_of_the_corpus(self):
        for behind in ('ALEX', 'WIZZ'):
            world = self.world()
            older = world.nodes[behind].service.credential

            def spoken(credential, pem, *, server):
                with patch.dict('remote_device_wire.ALPN', {'pgn-dev/2': 2} if credential is older else {}, clear=credential is older):
                    return PinnedTLS(credential, pem, server=server)

            with patch.object(service, 'PinnedTLS', spoken):
                self.pair(world)
                world.wizz.service.command(dict(op='corpus', corpus=dict(state='on', lists=1, audited=2)))
                self.assertEqual(self.look(world, 40)[A_CARD]['view'], dict(speed=42))
                self.assertEqual({tls.version for tls in streams(world.alex, world.wizz.service.me).values()}, {2})
                self.assertIsNone(self.corpus_seen(world.alex)['WIZZ'])
                self.assertEqual(len(self.ask(world, 'start')), 1)

    def test_an_extra_corpus_that_says_more_than_its_state_closes_the_exchange(self):
        good = dict(state='on', lists=1, audited=None)
        self.assertEqual(service.corpus_row(good), good)
        for bad in (None, [], dict(good, folder='D:/corpus'), dict(good, state='gone'), dict(good, lists=-1), dict(good, lists=True),
                    dict(good, audited=2**60), dict(good, lists='5')):
            with self.assertRaises(ValueError, msg=str(bad)):
                service.corpus_row(bad)
        world = self.world()
        self.pair(world)
        self.look(world)
        before = set(streams(world.alex, world.wizz.service.me))
        exchange = next(each for each in world.wizz.service.exchanges.values() if each.device == world.alex.service.me)
        exchange.tls.write(dict(kind='corpus', corpus=dict(good, folder='D:/corpus')))
        world.run(0.5)
        self.assertTrue(before - set(streams(world.alex, world.wizz.service.me)))
        self.assertIsNone(self.corpus_seen(world.alex)['WIZZ'])

    # ---- Meeting -----------------------------------------------------------------------------------------------------
    def test_a_code_and_a_compared_number_link_two_computers_through_a_stranger(self):
        world = self.world()
        alex, wizz = self.meet(world)
        numbers = [last(node, 'state')['number'] for node in (alex, wizz)]
        self.assertEqual(numbers[0], numbers[1])
        self.assertRegex(numbers[0], r'^\d{3} \d{3} \d{3}$')
        self.assertEqual((last(alex, 'state')['other'], last(wizz, 'state')['other']), ('WIZZ', 'ALEX'))
        self.assertEqual(wizz.service.store.links(), {})  # nothing is written before both have compared and chosen

    def test_the_relay_reads_neither_names_nor_cards(self):
        world = self.world()
        self.pair(world)
        self.look(world)
        wire = b''.join(world.seen)
        for secret in (b'ALEX', b'WIZZ', b'RTX', ALEX.encode(), A_CARD.encode()):
            self.assertNotIn(secret, wire)

    def test_two_computers_connected_to_each_other_need_nobody_else(self):
        world = self.world(relay=False)
        self.pair(world)
        self.assertEqual(self.look(world)[A_CARD]['view'], dict(speed=42))

    def test_a_computer_in_between_shows_two_different_numbers(self):
        world = self.world()
        spy = world.add('spy')
        first, second = world.alex, world.wizz
        spies = [DeviceService(Path(self.enterContext(tempfile.TemporaryDirectory())), NETWORK, lambda *_: False, lambda _: None,
                               elapsed=lambda: world.now, wall=lambda: world.date) for _ in range(2)]
        self.addCleanup(lambda: [each.close() for each in spies])
        for node in (first, second):
            node.service.command(dict(op='add'))
        # The spy knows both codes. It meets ALEX as if it were WIZZ, and WIZZ as if it were ALEX.
        numbers = []
        for node, here in ((first, spies[0]), (second, spies[1])):
            here.command(dict(op='add'))
            exchange_with(self, world, node.service, here)
            numbers.append((node.service.meeting.number, here.meeting.number))
        self.assertEqual(numbers[0][0], numbers[0][1])
        self.assertNotEqual(numbers[0][0], numbers[1][0])
        first.service.command(dict(op='compared', same=False))
        self.assertEqual((first.service.meeting.step, first.service.store.links()), ('failed', {}))
        self.assertIn('differ', last(first, 'state')['problem'])

    def test_a_number_chosen_after_the_other_one_is_refused(self):
        world = self.world()
        honest = service.commitment
        self.addCleanup(setattr, service, 'commitment', honest)
        service.commitment = lambda network, home, guest, nonce: honest(network, home, guest, secrets.token_hex(32))
        alex, wizz = self.meet(world)
        self.assertEqual(last(alex, 'state')['step'], 'code')

    def test_a_code_works_once_and_expires(self):
        world = self.world()
        alex, wizz = self.meet(world)
        third = world.add('third')
        world.join('third', 'stranger')
        third.service.command(dict(op='add'))
        third.service.command(dict(op='join', code=last(wizz, 'state')['code']))
        world.run(5)
        self.assertEqual(last(third, 'state')['step'], 'code')
        world.run(45)
        self.assertIn('Nobody answered', last(third, 'state')['problem'])
        world.skip_time(560)
        self.assertEqual(last(alex, 'state')['step'], 'failed')

    def test_the_code_of_this_computer_or_half_a_code_is_said_at_once(self):
        world = self.world()
        world.alex.service.command(dict(op='add'))
        world.alex.service.command(dict(op='join', code=last(world.alex, 'state')['code']))
        self.assertIn('this computer', last(world.alex, 'state')['problem'])
        world.alex.service.command(dict(op='join', code='AB-12'))
        self.assertIn('not complete', last(world.alex, 'state')['problem'])
        self.assertEqual(service.read_code('o1il-abcd'), '0111ABCD')

    def test_one_person_who_agrees_alone_links_nothing(self):
        world = self.world()
        alex, wizz = self.meet(world)
        wizz.service.command(dict(op='compared', same=True))
        wizz.service.command(dict(op='allow', cards=[dict(id=A_CARD, see=True, command=True)]))
        world.run(5)
        self.assertEqual(last(wizz, 'state')['step'], 'waiting')
        self.assertEqual(len(last(wizz, 'state')['computers']), 1)
        world.skip_time(605)
        self.assertEqual((last(wizz, 'state')['step'], wizz.service.store.links()), ('failed', {}))

    def test_giving_up_while_waiting_links_nothing(self):
        world = self.world()
        alex, wizz = self.meet(world)
        for node in (alex, wizz):
            node.service.command(dict(op='compared', same=True))
        wizz.service.command(dict(op='allow', cards=[]))
        wizz.service.command(dict(op='cancel'))
        alex.service.command(dict(op='allow', cards=[]))
        world.run(40)
        self.assertEqual((alex.service.store.links(), wizz.service.store.links()), ({}, {}))

    def test_a_card_of_another_computer_cannot_be_allowed(self):
        world = self.world()
        alex, wizz = self.meet(world)
        wizz.service.command(dict(op='compared', same=True))
        with self.assertRaises(ValueError):
            wizz.service.command(dict(op='allow', cards=[dict(id='cc' * 16, see=True)]))
        self.assertEqual(wizz.service.store.links(), {})

    # ---- Seeing ------------------------------------------------------------------------------------------------------
    def test_only_the_allowed_cards_are_seen_and_only_while_somebody_looks(self):
        world = self.world()
        self.pair(world, rights=((A_CARD, False),))
        world.run(25)
        self.assertIsNone(last(world.alex, 'cards')['cards'][0]['view'])
        cards = self.look(world)
        self.assertEqual(set(cards), {A_CARD})
        self.assertEqual((cards[A_CARD]['name'], cards[A_CARD]['view'], cards[A_CARD]['command']), ('RTX 3090', dict(speed=42), False))
        self.assertIsNone(last(world.wizz, 'order'))

    def test_a_right_that_is_withdrawn_disappears_in_an_open_session(self):
        world = self.world()
        alex, wizz = self.pair(world)
        self.assertTrue(self.look(world))
        before, = streams(world.alex, wizz)
        world.wizz.service.command(dict(op='allow', device=alex, cards=[]))
        world.run(0.9)
        self.assertEqual(last(world.alex, 'cards')['cards'], [])
        self.assertIn(before, streams(world.alex, wizz))
        self.assertEqual(self.ask(world, 'stop'), [])

    def test_a_minute_of_watching_has_one_tls_handshake_and_five_second_pulses(self):
        for relay in (False, True):
            with self.subTest(relay=relay):
                world = self.world(relay)
                _, wizz = self.pair(world)
                world.run(2)
                world.alex.card_times.clear()
                completed = []
                handshake = PinnedTLS.handshake

                def count(tls):
                    ready = tls.authenticated
                    result = handshake(tls)
                    if result and not ready:
                        completed.append(tls)
                    return result

                with patch.object(PinnedTLS, 'handshake', count):
                    self.assertTrue(self.look(world))
                    world.run(60)
                    if not relay:
                        world.run(CIRCUIT_SECONDS - 55)  # bypassing a third party also bypasses its shorter lifetime
                self.assertEqual(len(completed), 2)  # one completion at each end of the circuit
                self.assertEqual(len(streams(world.alex, wizz)), 1)
                times = world.alex.card_times
                self.assertGreaterEqual(len(times), 12)
                gaps = [b - a for a, b in zip(times, times[1:])]
                self.assertLessEqual(max(gaps), 5.2)
                self.assertGreaterEqual(min(gaps[1:]), 4.9)
                self.assertTrue(all(row['age_ms'] < 2000 and len(row['cards']) == 1 for row in world.alex.events
                                    if row['event'] == 'cards' and row['cards'] and row['cards'][0]['view']))
                world.alex.service.command(dict(op='watch', on=False))
                world.run(0.9)
                self.assertFalse(streams(world.alex, wizz))

    def test_card_changes_reconstruct_complete_views_and_remove_fields(self):
        world = self.world()
        self.pair(world, rights=((A_CARD, True), (B_CARD, False)))
        first, second = world.wizz.cards
        first['view'].update(busy=92, work=dict(done='1000', total='9000', old='yes'))
        world.publish(world.wizz)
        self.assertEqual(set(self.look(world)), {A_CARD, B_CARD})
        del first['view']['busy']
        del first['view']['work']['old']
        first['view']['work']['done'] = '1100'
        world.wizz.cards = [first]
        world.publish(world.wizz)
        world.run(1.1)
        cards = last(world.alex, 'cards')['cards']
        self.assertEqual(len(cards), 1)
        self.assertEqual(cards[0]['view'], dict(speed=42, work=dict(done='1100', total='9000')))
        world.wizz.cards.append(second)
        world.publish(world.wizz)
        world.run(1.1)
        cards = {row['id']: row for row in last(world.alex, 'cards')['cards']}
        self.assertEqual(set(cards), {A_CARD, B_CARD})
        self.assertEqual(cards[B_CARD]['view'], dict(speed=42))

    def test_both_know_who_the_other_is(self):
        world = self.world()
        self.pair(world)
        self.assertEqual((last(world.alex, 'linked')['subject'], last(world.wizz, 'linked')['subject']), (WIZZ, ALEX))
        self.assertEqual([row['name'] for row in last(world.wizz, 'state')['computers']], ['WIZZ', 'ALEX'])

    def test_another_relay_takes_over(self):
        world = self.world()
        world.add('second')
        world.join('ALEX', 'second')
        world.join('WIZZ', 'second')
        self.pair(world)
        self.look(world)
        used = world.alex.service.home_relay[world.wizz.service.me]
        world.nodes.pop(world.alex.peers[used]).service.close()
        world.alex.events.clear()
        self.assertTrue(self.look(world, 30))

    def test_registration_is_sparse_and_a_restarted_core_neighbour_gets_it_immediately(self):
        world = self.world()
        _, wizz = self.pair(world)
        self.assertTrue(self.look(world))
        registered = []

        def watch(source, target, raw):
            if (source, target, parse_frame(raw)[0]) == ('WIZZ', 'stranger', REGISTER):
                registered.append(world.now)
            return raw

        with patch.object(world, 'wire', watch):
            world.run(60)
            self.assertTrue(1 <= len(registered) <= 4)
            self.assertTrue(all(b - a >= 15 for a, b in zip(registered, registered[1:])))
            world.restart('stranger')
            for node in (world.alex, world.wizz):
                old_peer, = node.peers
                node.peers[old_peer + 1] = node.peers.pop(old_peer)
            before = world.now
            old, = streams(world.alex, wizz)
            world.run(4)
        self.assertLess(registered[-1] - before, 0.3)
        self.assertGreater(registered[-1], before)
        self.assertNotIn(old, streams(world.alex, wizz))
        self.assertEqual(last(world.alex, 'cards')['cards'][0]['view'], dict(speed=42))

    def test_a_core_neighbour_is_preferred_even_with_a_third_party(self):
        world = self.world()
        world.join('ALEX', 'WIZZ')
        _, wizz = self.pair(world)
        self.assertTrue(self.look(world))
        self.assertFalse(world.nodes['stranger'].service.relay.circuits)
        self.assertTrue(any(LOCAL in (circuit.client[0], circuit.host[0]) for node in (world.alex, world.wizz)
                            for circuit in node.service.relay.circuits.values()))
        self.assertEqual(len(streams(world.alex, wizz)), 1)

    def test_the_foreign_relay_rolls_over_before_spending_its_budget(self):
        world = self.world()
        _, wizz = self.pair(world)
        rng = random.Random(27)
        self.assertTrue(self.look(world))
        old, = streams(world.alex, wizz)
        world.alex.card_times.clear()
        budgets = []
        relay = world.nodes['stranger'].service.relay
        close = relay._close

        def record(circuit, **kwargs):
            budgets.append((world.now, circuit.expires, tuple(circuit.used)))
            return close(circuit, **kwargs)

        with patch.object(relay, '_close', record):
            for count in range(55):
                world.wizz.cards[0]['view']['work'] = dict(count=count, sample=rng.randbytes(2300).hex())
                world.publish(world.wizz)
                world.run(1.05)
                self.assertLess(last(world.alex, 'cards')['age_ms'], 2000)
        self.assertNotIn(old, streams(world.alex, wizz))
        self.assertTrue(budgets)
        self.assertGreater(max(max(used) for _, _, used in budgets), CIRCUIT_BYTES // 3)
        self.assertTrue(all(now < expires and max(used) <= CIRCUIT_BYTES for now, expires, used in budgets))
        times = world.alex.card_times
        self.assertTrue(all(b - a <= 1.25 for a, b in zip(times, times[1:])))
        self.assertEqual(last(world.alex, 'cards')['cards'][0]['view']['work']['count'], 54)

    def test_the_foreign_relay_also_rolls_over_a_quiet_session_before_its_deadline(self):
        world = self.world()
        _, wizz = self.pair(world)
        self.assertTrue(self.look(world))
        old, = streams(world.alex, wizz)
        world.alex.card_times.clear()
        world.alex.events.clear()
        world.run(CIRCUIT_SECONDS + 4)
        self.assertNotIn(old, streams(world.alex, wizz))
        self.assertEqual(len(streams(world.alex, wizz)), 1)
        times = world.alex.card_times
        self.assertGreaterEqual(len(times), CIRCUIT_SECONDS // 5)
        self.assertTrue(all(b - a <= 5.2 for a, b in zip(times, times[1:])))
        self.assertTrue(all(row['age_ms'] < 2000 and row['cards'][0]['view'] == dict(speed=42)
                            for row in world.alex.events if row['event'] == 'cards'))

    def test_a_staged_replacement_cannot_restore_a_card_revoked_on_the_old_stream(self):
        world = self.world()
        _, wizz = self.pair(world)
        self.assertTrue(self.look(world))
        here = world.alex.service
        active = here.exchanges[here.sessions[wizz]]
        staged = service.Exchange(world.now, wizz, server=False, tls=active.tls, peer_meta=dict(active.peer_meta))
        seq = active.seq + 1
        with patch.object(here, '_write'):
            here._snapshot(staged, dict(kind='full', seq=seq, cards=list(active.seen_cards.values()), age_ms=0), world.now)
        revoked = dict(kind='revoke', seq=seq + 1, base=active.seen_base, drop=[A_CARD], revoke=[])
        here._snapshot(active, revoked, world.now)
        here._present(active, world.now)
        self.assertEqual(last(world.alex, 'cards')['cards'], [])
        emitted = len(world.alex.events)
        here._present(staged, world.now)
        self.assertEqual(here.remote[wizz], {})
        self.assertEqual(len(world.alex.events), emitted)

    def test_relay_enforces_time_and_byte_limits_per_direction(self):
        for client, duration, budget in ((1, CIRCUIT_SECONDS, CIRCUIT_BYTES),
                                         (LOCAL, LOCAL_CIRCUIT_SECONDS, LOCAL_CIRCUIT_BYTES)):
            with self.subTest(client=client):
                now, sent = 0, []
                relay = DeviceRelay(lambda peer, data: sent.append((peer, parse_frame(data))) or True, elapsed=lambda: now)
                token, tag, body = b'c' * 16, b't' * 16, b'x' * FRAGMENT

                def open_circuit():
                    relay.receive(2, frame(REGISTER, tag))
                    relay.receive(client, frame(OPEN, token, tag))
                    host = sent[-1][1][1]
                    relay.receive(2, frame(ACCEPT, host))
                    return host

                host = open_circuit()
                for sequence in range(budget // FRAGMENT):
                    relay.receive(client, frame(DATA, token, body, sequence))
                    relay.receive(2, frame(DATA, host, body, sequence))
                self.assertEqual(relay.circuits[client, token].used, [budget, budget])
                relay.receive(2, frame(DATA, host, b'x', budget // FRAGMENT))
                self.assertFalse(relay.circuits)
                self.assertEqual([row[1][0] for row in sent[-2:]], [CLOSE, CLOSE])
                open_circuit()
                relay.receive(client, HEADER.pack(1, DATA, token, 0))
                self.assertFalse(relay.circuits)
                open_circuit()
                now = duration - 0.01
                relay.expire()
                self.assertTrue(relay.circuits)
                now = duration
                relay.expire()
                self.assertFalse(relay.circuits)

    def test_both_watch_each_other_and_a_third_device_stays_independent(self):
        world = self.world()
        world.alex.cards = [dict(id=B_CARD, name='RTX 3060 ALEX', mining=False, stopping=False, view=dict(busy=21))]
        world.publish(world.alex)
        world.srv = world.add('SRV')
        world.join('SRV', 'stranger')
        alex, wizz = self.pair(world, reverse=((B_CARD, False),))
        self.pair(world, first='SRV', second='WIZZ')
        for node in (world.alex, world.wizz, world.srv):
            node.service.command(dict(op='watch', on=True))
        world.run(8)
        self.assertEqual(world.alex.service.remote[wizz][A_CARD]['view'], dict(speed=42))
        self.assertEqual(world.wizz.service.remote[alex][B_CARD]['view'], dict(busy=21))
        self.assertEqual(world.srv.service.remote[wizz][A_CARD]['view'], dict(speed=42))
        world.alex.service.command(dict(op='watch', on=False))
        world.wizz.cards[0]['view']['speed'] = 43
        world.publish(world.wizz)
        world.run(1.1)
        self.assertEqual(world.wizz.service.remote[alex][B_CARD]['view'], dict(busy=21))
        self.assertEqual(world.srv.service.remote[wizz][A_CARD]['view'], dict(speed=43))

    # ---- Orders ------------------------------------------------------------------------------------------------------
    def test_start_and_stop_reach_the_card_once(self):
        world = self.world()
        _, wizz = self.pair(world)
        self.look(world)
        stream, = streams(world.alex, wizz)
        orders = self.ask(world, 'start', seconds=0.25)
        self.assertEqual([(each['card'], each['action'], each['name']) for each in orders], [(A_CARD, 'start', 'ALEX')])
        self.assertEqual(world.wizz.service.store.order(orders[0]['id'])['state'], 'asked')
        world.wizz.service.command(dict(op='order_result', id=orders[0]['id'], done=True, reason='Mining'))
        world.run(0.25)
        self.assertEqual((last(world.alex, 'receipt')['id'], last(world.alex, 'receipt')['state']), ('local', 'done'))
        self.assertIn(stream, streams(world.alex, wizz))
        world.wizz.cards[0].update(mining=True)
        world.publish(world.wizz)
        world.run(4)
        self.assertTrue(last(world.alex, 'cards')['cards'][0]['mining'])
        self.assertEqual([each['action'] for each in self.ask(world, 'stop')], ['start', 'stop'])

    def test_an_order_decided_on_an_old_state_is_refused_until_the_card_is_current(self):
        world = self.world()
        self.pair(world)
        self.look(world)
        world.wizz.cards[0].update(mining=True)
        world.publish(world.wizz)
        for action in ('start', 'stop'):
            world.alex.service.command(dict(op='order', device=world.wizz.service.me, card=A_CARD, action=action, id=action))
        world.run(0.25)
        self.assertIsNone(last(world.wizz, 'order'))
        refused = {row['id']: row['reason'] for row in world.alex.events if row['event'] == 'receipt'}
        self.assertTrue(all('changed meanwhile' in refused[action] for action in ('start', 'stop')))
        world.run(1.1)
        self.assertEqual([each['action'] for each in self.ask(world, 'stop', seconds=0.25)], ['stop'])

    def test_lists_are_rebuilt_there_only_where_it_is_allowed(self):
        world = self.world()
        _, wizz = self.pair(world)
        self.look(world)
        orders = self.ask(world, 'recover', seconds=0.25)
        self.assertEqual([(each['card'], each['action'], each['name']) for each in orders], [(A_CARD, 'recover', 'ALEX')])
        world.wizz.service.command(dict(op='order_result', id=orders[0]['id'], done=True, reason='Rebuilding.'))
        world.run(0.25)
        self.assertEqual((last(world.alex, 'receipt')['state'], last(world.alex, 'receipt')['reason']), ('done', 'Rebuilding.'))
        here = world.alex.service.me
        self.assertTrue(world.wizz.service.store.rights(here)[A_CARD])
        world.wizz.service.store.allow(here, [(A_CARD, False)])
        order = dict(id='e2' * 16, card=A_CARD, action='recover', revision=world.wizz.service.revisions[A_CARD])
        self.assertEqual(world.wizz.service._obey(here, order)['state'], 'refused')

    def test_a_computer_of_an_older_version_is_never_asked_to_rebuild(self):
        world = self.world()
        older = world.wizz.service.credential

        def spoken(credential, pem, *, server):
            with patch.dict('remote_device_wire.ALPN', {'pgn-dev/4': 4} if credential is older else {}, clear=credential is older):
                return PinnedTLS(credential, pem, server=server)

        with patch.object(service, 'PinnedTLS', spoken):
            self.pair(world)
            self.look(world, 40)
            self.assertEqual(self.ask(world, 'recover'), [])
            self.assertEqual((last(world.alex, 'receipt')['state'], last(world.alex, 'receipt')['reason']),
                             ('refused', 'Update Horizon on that computer first.'))
            self.assertEqual([each['action'] for each in self.ask(world, 'stop')], ['stop'])
        with self.assertRaises(ValueError):
            DeviceService._check_order(dict(id='e3' * 16, card=A_CARD, action='recover', revision='00' * 8), recover=False)

    def test_an_order_without_a_watcher_opens_an_exchange(self):
        world = self.world()
        _, wizz = self.pair(world)
        self.assertTrue(self.look(world))
        world.alex.service.command(dict(op='watch', on=False))
        world.run(1)
        self.assertFalse(streams(world.alex, wizz))
        self.assertEqual([each['action'] for each in self.ask(world, 'stop', seconds=2)], ['stop'])

    def test_core_poll_is_quiet_for_a_session_and_fast_while_an_order_is_pending(self):
        world = self.world()
        _, wizz = self.pair(world)
        self.assertTrue(self.look(world))
        here = world.alex.service

        class EndOfSecond(Exception):
            pass

        class SimulatedCore:
            def __init__(self):
                self.polls = []

            def call(self, operation, args=None):
                if operation == 'getpeerinfo':
                    return [dict(id=peer, services=hex(service.SERVICE_BIT)) for peer in world.alex.peers]
                if operation == 'pgndevicepoll':
                    self.polls.append(world.now)
                    return []
                if operation == 'pgndevicesend':
                    return True
                raise AssertionError(operation)

        def measure():
            start = world.now
            rpc = SimulatedCore()

            def sleep(seconds):
                world.now += seconds
                if world.now - start >= 1 - 1e-8:
                    raise EndOfSecond

            with (patch.object(service, 'DeviceService', return_value=here), patch.object(here, 'close'),
                  patch.object(service.threading, 'Thread'), patch.object(service.time, 'sleep', sleep),
                  patch.object(service, 'elapsed_seconds', lambda: world.now), self.assertRaises(EndOfSecond)):
                service.serve(rpc, world.alex.directory, NETWORK, (), here.emit)
            return rpc.polls

        calm = measure()
        self.assertTrue(1 <= len(calm) <= 10)
        self.assertTrue(all(b - a >= 0.099 for a, b in zip(calm, calm[1:])))
        here.command(dict(op='order', device=wizz, card=A_CARD, action='stop', id='local'))
        pending = measure()
        self.assertGreater(len(pending), 10)
        self.assertTrue(any(0.019 <= b - a <= 0.021 for a, b in zip(pending, pending[1:])))

    def test_a_horizon_that_stopped_talking_does_not_look_alive_elsewhere(self):
        world = self.world()
        self.pair(world)
        self.look(world)
        self.assertLess(last(world.alex, 'cards')['age_ms'], 2000)
        world.wizz.silent = True
        world.run(20)
        self.assertGreater(last(world.alex, 'cards')['age_ms'], 15000)
        # A start would wait in the pipe and act minutes after the click: it is refused. A stop may wait.
        self.assertEqual(self.ask(world, 'start'), [])
        self.assertIn('does not answer', last(world.alex, 'receipt')['reason'])
        self.assertEqual([each['action'] for each in self.ask(world, 'stop')], ['stop'])

    def test_the_owner_reads_what_was_asked_last(self):
        world = self.world()
        alex, _ = self.pair(world)
        self.look(world)
        order, = self.ask(world, 'start')
        world.wizz.service.command(dict(op='order_result', id=order['id'], done=True))
        world.run(1)
        row = next(each for each in last(world.wizz, 'state')['computers'] if each['id'] == alex)
        self.assertEqual((row['subject'], row['asked']['card'], row['asked']['action'], row['asked']['state']), (ALEX, A_CARD, 'start', 'done'))

    def test_a_card_that_may_only_be_seen_obeys_nothing(self):
        world = self.world()
        alex, _ = self.pair(world, rights=((A_CARD, False), (B_CARD, True)))
        self.look(world)
        self.assertEqual(self.ask(world, 'stop'), [])
        self.assertEqual(last(world.alex, 'receipt')['state'], 'refused')
        # Even from a program that skips the check of its own side.
        revision = world.wizz.service.revisions[A_CARD]
        for card in (A_CARD, 'cc' * 16):
            answer = world.wizz.service._obey(alex, dict(id=secrets.token_hex(16), card=card, action='stop', revision=revision))
            self.assertEqual(answer['state'], 'refused')
        self.assertIsNone(last(world.wizz, 'order'))

    def test_nothing_but_start_and_stop_is_an_order(self):
        world = self.world()
        alex, _ = self.pair(world)
        good = dict(id=secrets.token_hex(16), card=A_CARD, action='start', revision=world.wizz.service.revisions[A_CARD])
        for change in (dict(action='power'), dict(action='fan'), dict(action=''), dict(action=2), dict(path='C:/x.exe'),
                       dict(card='../x'), dict(card=A_CARD + '0'), dict(id='x'), dict(revision=None)):
            with self.subTest(change), self.assertRaises(ValueError):
                world.wizz.service._obey(alex, dict(good, **change))
        self.assertIsNone(last(world.wizz, 'order'))

    def test_the_same_order_again_has_one_effect_even_after_a_restart(self):
        world = self.world()
        alex, _ = self.pair(world)
        order = dict(id=secrets.token_hex(16), card=A_CARD, action='stop', revision=world.wizz.service.revisions[A_CARD])
        self.assertEqual([world.wizz.service._obey(alex, order)['state'] for _ in range(3)], ['asked'] * 3)
        self.assertEqual(sum(each['event'] == 'order' for each in world.wizz.events), 1)
        world.wizz = world.restart('WIZZ')
        self.assertEqual(world.wizz.service._obey(alex, order)['state'], 'unknown')  # never guessed, never given again
        self.assertIsNone(last(world.wizz, 'order'))
        self.assertEqual(world.wizz.service._obey('ee' * 32, order)['state'], 'refused')

    def test_orders_do_not_reach_horizon_if_the_journal_cannot_be_written(self):
        world = self.world()
        alex, _ = self.pair(world)
        target = world.wizz.service
        with patch.object(target.store, 'open_order', side_effect=sqlite3.OperationalError('disk is full')):
            for action in ('start', 'stop'):
                order = dict(id=secrets.token_hex(16), card=A_CARD, action=action, revision=target.revisions[A_CARD])
                self.assertEqual(target._obey(alex, order)['state'], 'refused')
        self.assertIsNone(last(world.wizz, 'order'))

    def test_an_order_for_a_computer_that_is_off_is_given_up(self):
        world = self.world()
        self.pair(world)
        self.look(world)
        node = world.nodes.pop('WIZZ')
        world.alex.service.command(dict(op='order', device=node.service.me, card=A_CARD, action='start', id='local'))
        world.run(50)
        receipt = last(world.alex, 'receipt')
        if receipt['state'] == 'unknown':
            self.assertIn('No answer', receipt['reason'])
        else:
            self.assertEqual(receipt['state'], 'refused')
            self.assertIn('Nothing was asked', receipt['reason'])
        world.nodes['WIZZ'] = node
        world.run(30)
        self.assertIsNone(last(node, 'order'))

    # ---- Taking away -------------------------------------------------------------------------------------------------
    def test_stop_all_holds_without_a_network_and_after_a_restart(self):
        world = self.world()
        _, wizz = self.pair(world)
        self.assertTrue(self.look(world))
        old, = streams(world.alex, wizz)
        (world.wizz.directory / ACCESS_OFF).touch()  # Horizon writes it itself, whatever the state of this service
        world.run(0.9)
        self.assertEqual(last(world.alex, 'cards')['cards'], [])  # its last word
        self.assertNotIn(old, streams(world.alex, wizz))
        heard = len(world.alex.card_times)
        world.run(5)
        self.assertEqual(len(world.alex.card_times), heard)
        self.assertEqual(self.ask(world, 'stop'), [])
        world.wizz = world.restart('WIZZ')
        world.alex.events.clear()
        self.assertEqual(self.look(world, 30), {})
        self.assertTrue(last(world.wizz, 'state')['off'])
        (world.wizz.directory / ACCESS_OFF).unlink()
        self.assertTrue(self.look(world, 30))

    def test_a_removed_computer_gets_nothing_and_is_told(self):
        world = self.world()
        alex, wizz = self.pair(world)
        self.look(world)
        old, = streams(world.alex, wizz)
        world.wizz.service.command(dict(op='remove', device=alex))
        self.assertEqual(last(world.wizz, 'unlinked')['subject'], ALEX)
        world.alex.events.clear()
        world.run(0.9)
        self.assertNotIn(old, streams(world.alex, wizz))
        world.run(30)
        self.assertFalse(any(row['cards'] for row in world.alex.events if row['event'] == 'cards'))
        self.assertEqual(last(world.alex, 'unlinked')['subject'], WIZZ)
        self.assertEqual((world.alex.service.store.links(), world.wizz.service.store.untold(world.date)), ({}, {}))
        self.pair(world)  # and it can be added again
        world.run(30)
        self.assertEqual(len(world.wizz.service.store.links()), 1)

    def test_a_removal_reaches_the_other_computers_and_an_old_one_does_not_undo_a_new_link(self):
        world = self.world()
        world.add('laptop')
        world.join('laptop', 'stranger')
        self.pair(world)
        self.pair(world, rights=(), first='laptop', second='ALEX')
        self.pair(world, rights=((A_CARD, True),), first='laptop', second='WIZZ')
        laptop = world.nodes['laptop'].service.me
        gone = world.nodes.pop('laptop')
        world.alex.service.command(dict(op='remove', device=laptop))
        world.run(30)
        self.assertNotIn(laptop, world.wizz.service.store.links())
        world.nodes['laptop'] = gone
        world.run(60)
        self.assertEqual(gone.service.store.links(), {})
        self.pair(world, rights=((A_CARD, True),), first='laptop', second='WIZZ')
        world.run(60)
        self.assertIn(laptop, world.wizz.service.store.links())

    def three(self):
        world = self.world()
        world.srv = world.add('SRV', '0014' + 'cc' * 20)
        world.join('SRV', 'stranger')
        _, wizz = self.pair(world)
        alex, srv = self.pair(world, rights=(), first='ALEX', second='SRV')
        self.pair(world, rights=(), first='SRV', second='WIZZ')
        return world, alex, wizz, srv

    def test_removing_one_computer_keeps_the_others_together(self):
        world, alex, wizz, srv = self.three()
        world.alex.service.command(dict(op='remove', device=srv))
        world.run(90)
        links = [set(node.service.store.links()) for node in (world.alex, world.wizz, world.srv)]
        self.assertEqual(links, [{wizz}, {alex}, set()])

    def test_a_removed_computer_takes_nothing_away(self):
        world, alex, wizz, srv = self.three()
        world.alex.service.command(dict(op='remove', device=srv))
        world.srv.service.store.removals = lambda: [[wizz, world.date - 1]]
        world.run(30)
        self.assertIn(wizz, world.alex.service.store.links())

    def test_a_removal_with_a_wrong_date_acts_once(self):
        world, alex, wizz, srv = self.three()
        world.srv.service._remove(wizz, world.date + 3e8)
        self.assertLessEqual(dict(world.srv.service.store.removals())[wizz], world.date)
        world.run(40)
        self.assertNotIn(wizz, world.alex.service.store.links())
        self.pair(world)
        world.run(90)
        self.assertIn(wizz, world.alex.service.store.links())
        self.assertIn(alex, world.wizz.service.store.links())
        self.assertIn(srv, world.alex.service.store.links())

    def test_a_linked_computer_does_not_change_its_chat_profile(self):
        world = self.world()
        self.pair(world)
        world.wizz.service.command(dict(op='me', name='WIZZ', subject='0014' + 'dd' * 20))
        world.run(30)
        self.assertEqual([row['subject'] for row in last(world.alex, 'state')['computers']], [ALEX, WIZZ])

    def test_a_clock_put_back_does_not_keep_a_computer_present(self):
        world = self.world()
        _, wizz = self.pair(world)
        self.look(world)
        present = lambda: next(row['online'] for row in last(world.alex, 'state')['computers'] if row['id'] == wizz)
        self.assertTrue(present())
        world.nodes.pop('WIZZ')
        world.date -= 86400
        world.run(70)
        self.assertFalse(present())

    # ---- Hostile neighbours ------------------------------------------------------------------------------------------
    def test_bad_messages_close_an_authenticated_stream_and_the_next_starts_full(self):
        world = self.world()
        alex, wizz = self.pair(world)
        self.assertTrue(self.look(world))

        def raw(tls, body):
            tls.session.write(SIZE.pack(len(body)) + body)

        def flood(tls):
            for _ in range(64):
                tls.write(Pulse(0))

        depth = b'[' * (MAX_DEPTH + 1) + b'0' + b']' * (MAX_DEPTH + 1)
        fields = b'[' + b'0,' * MAX_FIELDS + b'0]'
        for document in (depth, fields):
            with self.assertRaisesRegex(ValueError, 'too complex'):
                parse_canonical(document, MAX_DOCUMENT)
        bad = {
            'wrong base': lambda tls: tls.write(dict(kind='delta', base=10**9, seq=999999, age_ms=0,
                                                    add={}, change={}, drop=[A_CARD])),
            'oversize': lambda tls: tls.session.write(SIZE.pack(MAX_APP + 1)),
            'depth': lambda tls: raw(tls, depth),
            'field count': lambda tls: raw(tls, fields),
            'cadence': flood,
        }
        for label, inject in bad.items():
            with self.subTest(label=label):
                old, = streams(world.alex, wizz)
                sender, = streams(world.wizz, alex).values()
                inject(sender)
                world.run(0.4)
                self.assertNotIn(old, streams(world.alex, wizz))
                self.assertIn(wizz, world.alex.service.store.links())
                world.alex.events.clear()
                world.run(16)
                self.assertEqual(last(world.alex, 'cards')['cards'][0]['view'], dict(speed=42))
                self.assertEqual(len(streams(world.alex, wizz)), 1)

    def test_cut_empty_reordered_repeated_and_altered_frames_close_a_live_stream(self):
        world = self.world()
        _, wizz = self.pair(world)
        self.assertTrue(self.look(world))
        for name in ('cut', 'empty', 'reordered', 'repeated', 'altered'):
            with self.subTest(name=name):
                old = world.alex.service.sessions[wizz]
                changed = []

                def wire(source, target, raw):
                    kind, token, sequence, body = parse_frame(raw)
                    if (source, target, kind, token) != ('stranger', 'ALEX', DATA, old[1]) or changed:
                        return raw
                    changed.append(raw)
                    if name == 'cut':
                        return frame(DATA, token, body[:-1], sequence)
                    if name == 'empty':
                        return raw[:HEADER.size]
                    if name == 'reordered':
                        return frame(DATA, token, body, sequence + 1)
                    if name == 'repeated':
                        world.queue.append((source, target, raw))
                        return raw
                    return frame(DATA, token, body[:-1] + bytes([body[-1] ^ 1]), sequence)

                with patch.object(world, 'wire', wire):
                    world.wizz.cards[0]['view']['speed'] += 1
                    world.publish(world.wizz)
                    world.run(2 if name != 'cut' else 8)
                    self.assertTrue(changed)
                    self.assertNotIn(old, streams(world.alex, wizz))
                    self.assertIn(wizz, world.alex.service.store.links())
                world.run(16)
                self.assertEqual(last(world.alex, 'cards')['cards'][0]['view'], world.wizz.cards[0]['view'])
                self.assertEqual(len(streams(world.alex, wizz)), 1)

    def test_a_network_that_stalls_for_seconds_neither_ends_the_session_nor_empties_the_screen(self):
        world = self.world()
        _, wizz = self.pair(world)
        self.assertTrue(self.look(world))
        old, = streams(world.alex, wizz)
        held, wire = [], world.wire

        def stalled(source, target, raw):
            if target == 'ALEX' and raw is not None:
                held.append((source, target, raw))
                return None
            return wire(source, target, raw)

        world.alex.events.clear()
        with patch.object(world, 'wire', stalled):
            for speed in range(100, 105):
                world.wizz.cards[0]['view']['speed'] = speed
                world.publish(world.wizz)
                world.run(1)
        self.assertGreater(len(held), 3)
        world.queue[:0] = held  # in their order, before what follows them
        world.run(2)
        self.assertIn(old, streams(world.alex, wizz))
        self.assertEqual(last(world.alex, 'cards')['cards'][0]['view'], world.wizz.cards[0]['view'])
        self.assertTrue(all(row['cards'] for row in world.alex.events if row['event'] == 'cards'))

    def test_an_order_never_leaves_after_the_view_that_was_clicked_is_grey(self):
        for cut, arrives in ((4, True), (20, False)):
            world = self.world()
            self.pair(world)
            self.assertTrue(self.look(world))
            wire = world.wire
            world.wizz.events.clear()
            world.wire = lambda source, target, raw: None
            world.alex.service.command(dict(op='order', device=next(iter(world.alex.service.store.links())), card=A_CARD, action='stop', id='late'))
            world.run(cut)
            world.wire = wire
            world.run(40)
            self.assertEqual(any(row['event'] == 'order' for row in world.wizz.events), arrives, cut)

    def test_stop_all_remote_access_ends_every_session_whatever_the_node_does(self):
        world = self.world()
        self.pair(world)
        self.assertTrue(self.look(world))
        here = world.wizz.service
        (here.directory / service.ACCESS_OFF).touch()
        with patch.object(here, 'core_send', side_effect=service.CoreRpcUnavailable('silent')):
            for _ in range(3):
                try:
                    here.tick(here.peers[1:])
                except service.CoreRpcUnavailable:
                    pass
        self.assertFalse(here.exchanges)
        self.assertFalse(here.sessions)

    def test_a_stolen_private_profile_gives_nothing(self):
        """Somebody else types the private profile code of this person: the same public identity, on a computer of theirs."""
        world = self.world()
        alex, wizz = self.pair(world)
        thief = world.add('THIEF', ALEX, [('c3' * 16, 'RTX')])
        world.join('THIEF', 'stranger')
        world.join('THIEF', 'WIZZ')
        world.alex.events.clear()
        world.wizz.events.clear()

        def tries():
            thief.service.command(dict(op='watch', on=True))
            for device in (wizz, alex):
                for action in ('start', 'stop'):
                    thief.service.command(dict(op='order', device=device, card=A_CARD, action=action, id='x'))
            world.run(20)
            self.assertFalse([row for row in world.wizz.events if row['event'] in ('order', 'linked')])
            self.assertFalse([row for row in thief.events if row['event'] == 'cards'])
            self.assertFalse([row for row in thief.events if row['event'] == 'receipt' and row['state'] != 'refused'])
            self.assertNotIn(thief.service.me, world.wizz.service.store.links())
        tries()
        # Worse: they also have the secret and the certificate of the link. The key of a linked computer is still missing.
        real = world.alex.service.store.links()[wizz]
        thief.service.store.link(real.pem, real.secret, 'WIZZ', WIZZ, [], world.date)
        tries()

    def test_a_silent_peer_times_out_and_can_wake_into_a_fresh_snapshot(self):
        world = self.world()
        _, wizz = self.pair(world)
        self.assertTrue(self.look(world))
        old, = streams(world.alex, wizz)
        last_data = world.alex.card_times[-1]
        world.wizz.paused = True
        world.run(25)
        self.assertNotIn(old, streams(world.alex, wizz))
        self.assertTrue(all(at <= last_data or not row['cards'] or row['age_ms'] >= 15000
                            for at, row in zip(world.alex.card_times, (row for row in world.alex.events if row['event'] == 'cards'))))
        world.wizz.cards[0]['view']['speed'] = 77
        world.wizz.paused = False
        world.run(16)
        self.assertEqual(last(world.alex, 'cards')['cards'][0]['view'], dict(speed=77))
        self.assertLess(last(world.alex, 'cards')['age_ms'], 2000)
        self.assertEqual(len(streams(world.alex, wizz)), 1)

    def test_no_greeting_stops_the_service(self):
        for server in (True, False):
            world = self.world()
            for greeting in (dict(v=1, certificate=1), dict(v=1, certificate=[]), dict(v=1, certificate='x'), dict(v=1, certificate=None),
                             [], 1, 'x', None, dict(v=1, certificate='\u00e9'), dict(v=[], certificate='')):
                with self.subTest(greeting=greeting, server=server):
                    here, token, value = world.wizz.service, bytes([7]) * 16, greeting
                    here.command(dict(op='add'))
                    if server:
                        here.receive(1, frame(OFFER, token, here.meeting.tag))
                    else:
                        here.command(dict(op='join', code='ABCD-EFGH'))
                        here.tick((1,))
                        token = next(link[1] for link in here.exchanges if link[0] == 1)
                        here.receive(1, frame(ACCEPT, token))
                        value = dict(greeting, commitment='00' * 32) if type(greeting) is dict else greeting
                    body = canonical(value)
                    here.receive(1, frame(DATA, token, SIZE.pack(len(body)) + body))
                    self.assertNotIn((1, token), here.exchanges)
                    self.assertEqual(here.meeting.step, 'code')

    def test_a_message_of_a_linked_computer_with_wrong_values_ends_its_own_circuit_only(self):
        world = self.world()
        alex, wizz = self.pair(world)
        honest = world.wizz.service._greeting
        for change in (dict(removed=[[wizz, 10**30]]), dict(removed=[[wizz, -1]]), dict(removed=[[wizz]]), dict(removed=[1]), dict(removed={}),
                       dict(removed=[[[], 1]]), dict(name=[]), dict(subject=[]), dict(v=2), dict(sender=[]), dict(extra=1)):
            with self.subTest(change):
                world.wizz.service._greeting = lambda link, exchange, change=change: dict(honest(link, exchange), **change)
                world.run(6)
                self.assertIn(wizz, world.alex.service.store.links())
        world.wizz.service._greeting = honest
        self.assertTrue(self.look(world, 40))

    def test_a_disk_that_refuses_ends_one_circuit(self):
        world = self.world()
        self.pair(world)
        honest = world.alex.service.store.heard

        def full(*_):
            raise sqlite3.OperationalError('database or disk is full')
        world.alex.service.store.heard = full
        world.run(20)
        world.alex.service.store.heard = honest
        self.assertTrue(self.look(world, 40))

    def test_a_neighbour_that_accepts_everything_or_stops_halfway_changes_nothing(self):
        for halfway in (False, True):
            with self.subTest(halfway=halfway):
                world = self.world()
                self.pair(world)
                evil = world.add('evil')
                world.join('ALEX', 'evil')
                if halfway:  # it carries the handshake faithfully, then nothing more
                    world.join('WIZZ', 'evil')
                    passed = []

                    def wire(source, target, raw):
                        if 'evil' in (source, target) and parse_frame(raw)[0] == DATA:
                            passed.append(raw)
                            return raw if len(passed) % 8 < 4 else None
                        return raw
                    world.wire = wire
                else:
                    evil.service.receive = lambda peer, raw: parse_frame(raw)[0] == OPEN and world.send('evil', peer, frame(ACCEPT, parse_frame(raw)[1]))
                    evil.service.tick = lambda peers: None
                world.alex = world.restart('ALEX')
                self.assertTrue(self.look(world, 30))
                self.assertTrue(self.ask(world, 'stop', seconds=30))
                self.assertIn(last(world.alex, 'state')['computers'][1]['online'], (True,))

    def test_one_neighbour_never_takes_every_place(self):
        world, alex, wizz, srv = self.three()
        here = world.wizz.service
        tag = service.inbound_tag(here.store.links()[alex].secret, wizz)
        other = service.inbound_tag(here.store.links()[srv].secret, wizz)
        here.exchanges.clear()
        here.offers.clear()
        here.core_send = lambda peer, raw: True
        followed = here.peers
        here.peers = (8, 9)
        for k in range(40):
            here.receive(9, frame(OFFER, bytes([k]) * 16, tag))
        self.assertEqual(len(here.exchanges), service.MAX_OFFERS)
        here.receive(9, frame(OFFER, b'x' * 16, other))
        self.assertNotIn((9, b'x' * 16), here.exchanges)
        here.receive(8, frame(OFFER, b'x' * 16, other))
        self.assertIn((8, b'x' * 16), here.exchanges)
        # The same computer, offered without end by one neighbour, is still met through another one.
        here.receive(8, frame(OFFER, b'y' * 16, tag))
        self.assertIn((8, b'y' * 16), here.exchanges)
        # A neighbour this computer does not follow costs nothing, whatever it sends and however long.
        here.peers = followed
        here.exchanges.clear()
        here.offers.clear()
        with patch.object(service, 'PinnedTLS', wraps=service.PinnedTLS) as prepared:
            for k in range(40):
                here.receive(77, frame(OFFER, bytes([k]) * 16, tag))
                here.tick(followed[1:])
        self.assertFalse([call for call in prepared.call_args_list if call.kwargs.get('server')])

    def test_the_code_is_known_by_a_relay_before_everything_else(self):
        world = self.world()
        self.pair(world)
        here = world.wizz.service
        tried = []

        def watch(source, target, raw):
            kind, tag, _, _ = parse_frame(raw)
            if source == 'WIZZ' and kind == REGISTER:
                tried.append(tag)
            return raw

        here.command(dict(op='add'))
        with patch.object(world, 'wire', watch):
            world.run(0.3)
        self.assertEqual(tried[0], here.meeting.tag)

    def test_what_a_computer_writes_is_never_a_layout(self):
        world = self.world()
        world.wizz.service.command(dict(op='me', name='<img src=//x>&\nWIZZ', subject=WIZZ))
        self.pair(world)
        self.assertEqual(last(world.alex, 'state')['computers'][1]['name'], 'img src=//xWIZZ')

    def test_altered_replayed_and_reordered_frames_give_nothing(self):
        for name in ('altered', 'replayed', 'reordered'):
            with self.subTest(name=name):
                world = self.world()
                self.pair(world)
                world.alex.events.clear()
                replayed = set()

                def wire(source, target, raw):
                    kind, token, sequence, body = parse_frame(raw)
                    if source != 'stranger' or kind != DATA:
                        return raw
                    if name == 'altered':
                        return raw[:-1] + bytes([raw[-1] ^ 1])
                    if name == 'replayed':
                        if raw not in replayed:
                            replayed.add(raw)
                            world.queue.append((source, target, raw))
                        return raw
                    return frame(DATA, token, body, sequence + 1)

                world.wire = wire
                self.look(world, 20)
                self.assertFalse(any(row['cards'] for row in world.alex.events if row['event'] == 'cards'))

    def test_noise_changes_nothing(self):
        world = self.world()
        self.pair(world)
        for size in (0, 1, 21, 22, 23, 38, 200, 4118, 5000):
            for kind in (0, REGISTER, OPEN, OFFER, ACCEPT, DATA, CLOSE, 9):
                world.wizz.service.receive(1, (bytes([1, kind]) + secrets.token_bytes(5000))[:size])
        self.assertTrue(self.look(world, 6))

    def test_a_stranger_who_knows_the_tag_is_not_let_in(self):
        world = self.world()
        alex, wizz = self.pair(world)
        secret = world.wizz.service.store.links()[alex].secret
        impostor = world.add('impostor')
        world.join('impostor', 'stranger')
        impostor.service.store.link(world.wizz.service.credential.pem, secret, 'x', '', [], world.date)
        # Its certificate is not the one that was compared; TLS refuses it whatever it says.
        world.wire = lambda source, target, raw: None if source == 'impostor' and parse_frame(raw)[0] == REGISTER else raw
        tag = service.inbound_tag(secret, wizz)
        before = len(world.wizz.events)
        world.run(0.2)
        for _ in range(4):
            impostor.service.next_open.clear()
            impostor.service._open(wizz, tag, world.now)
            world.run(2)
        self.assertIsNone(last(impostor, 'cards'))
        self.assertFalse(any(each['event'] in ('order', 'linked') for each in world.wizz.events[before:]))

    def test_everything_survives_a_restart_and_the_key_is_not_readable(self):
        world = self.world()
        self.pair(world)
        for name in ('ALEX', 'WIZZ'):
            setattr(world, name.lower(), world.restart(name))
        self.assertTrue(self.look(world, 10))
        self.assertIn(b'ENCRYPTED PRIVATE KEY', (world.wizz.directory / 'device.pem').read_bytes())

    def test_another_network_does_not_open_this_register(self):
        world = self.world()
        with self.assertRaises(ValueError):
            DeviceStore(world.wizz.directory / 'devices.sqlite3', '66' * 32)


def exchange_with(test, world, home, guest):
    """A guest that reaches `home` directly, as a computer in between would."""
    to_home, to_guest = [], []
    home._send, guest._send = (lambda peer, raw: to_guest.append(raw) or True), (lambda peer, raw: to_home.append(raw) or True)
    token = b'g' * 16
    guest.exchanges[1, token] = service.Exchange(world.now, None, server=False)
    home._receive(1, frame(OFFER, token, home.meeting.tag))
    for _ in range(60):
        while to_home or to_guest:
            if to_guest:
                guest._receive(1, to_guest.pop(0))
            if to_home:
                home._receive(1, to_home.pop(0))
        for side in (home, guest):
            for link, each in tuple(side.exchanges.items()):
                side._flush(link, each)
    test.assertEqual((home.meeting.step, guest.meeting.step), ('compare', 'compare'))


if __name__ == '__main__':
    unittest.main()
