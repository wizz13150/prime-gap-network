"""Two computers of one person over a small PGN network: how they meet, what each may do, and everything that is refused."""
import json
from pathlib import Path
import secrets
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
for part in ('runtime_host', 'gold'):
    sys.path.insert(0, str(ROOT / 'src/engine' / part))

import remote_device_service as service
from remote_device_service import ACCESS_OFF, DeviceService
from remote_device_wire import ACCEPT, CLOSE, DATA, OFFER, OPEN, REGISTER, canonical, frame, parse_frame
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
        node.events, node.directory, node.peers, node.name = [], directory, {}, name
        node.service = DeviceService(directory, NETWORK, lambda peer, raw: self.send(name, peer, raw),
                                     lambda value: node.events.append(json.loads(canonical(value))),
                                     elapsed=lambda: self.now, wall=lambda: self.date)
        self.nodes[name] = node
        self.test.addCleanup(node.service.close)
        node.service.command(dict(op='me', name=name, subject=subject))
        node.cards = [dict(id=card, name=label, mining=False, stopping=False, view=dict(speed=42)) for card, label in cards]
        node.service.command(dict(op='cards', cards=node.cards))
        return node

    def join(self, first, second):
        for here, there in ((first, second), (second, first)):
            self.nodes[here].peers[len(self.nodes[here].peers) + 1] = there

    def send(self, source, peer, raw):
        target = self.nodes[source].peers.get(peer)
        if target is None or target not in self.nodes:
            return False
        self.queue.append((source, target, raw))
        return True

    def run(self, seconds):
        end = self.now + seconds
        while self.now < end:
            self.now += 0.05
            self.date += 0.05
            for name, node in tuple(self.nodes.items()):
                node.service.tick(tuple(node.peers))
            for _ in range(6):
                moving, self.queue = self.queue, []
                for source, target, raw in moving:
                    raw = self.wire(source, target, raw)
                    if raw is None or target not in self.nodes:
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
        fresh.service.command(dict(op='cards', cards=cards))
        return fresh


def last(node, kind):
    return next((each for each in reversed(node.events) if each['event'] == kind), None)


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

    def pair(self, world, rights=((A_CARD, True),), first='ALEX', second='WIZZ'):
        first, second = self.meet(world, first, second)
        self.assertEqual([last(node, 'state')['step'] for node in (first, second)], ['compare', 'compare'])
        for node in (first, second):
            node.service.command(dict(op='compared', same=True))
        first.service.command(dict(op='allow', cards=[]))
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
        world.run(560)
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
        world.run(605)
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

    def test_a_right_that_is_withdrawn_stops_at_the_next_reading(self):
        world = self.world()
        alex, wizz = self.pair(world)
        self.assertTrue(self.look(world))
        world.wizz.service.command(dict(op='allow', device=alex, cards=[]))
        self.assertEqual(self.look(world), {})
        self.assertEqual(self.ask(world, 'stop'), [])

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

    # ---- Orders ------------------------------------------------------------------------------------------------------
    def test_start_and_stop_reach_the_card_once(self):
        world = self.world()
        self.pair(world)
        self.look(world)
        orders = self.ask(world, 'start')
        self.assertEqual([(each['card'], each['action'], each['name']) for each in orders], [(A_CARD, 'start', 'ALEX')])
        world.wizz.service.command(dict(op='order_result', id=orders[0]['id'], done=True, reason='Mining'))
        world.run(3)
        self.assertEqual((last(world.alex, 'receipt')['id'], last(world.alex, 'receipt')['state']), ('local', 'done'))
        world.wizz.cards[0].update(mining=True)
        world.wizz.service.command(dict(op='cards', cards=world.wizz.cards))
        world.run(4)
        self.assertTrue(last(world.alex, 'cards')['cards'][0]['mining'])
        self.assertEqual([each['action'] for each in self.ask(world, 'stop')], ['start', 'stop'])

    def test_a_start_decided_on_an_old_state_is_refused_and_a_stop_is_not(self):
        world = self.world()
        self.pair(world)
        self.look(world)
        world.wizz.cards[0].update(mining=True)
        world.wizz.service.command(dict(op='cards', cards=world.wizz.cards))
        self.assertEqual(self.ask(world, 'start', seconds=1.5), [])
        self.assertIn('changed meanwhile', last(world.alex, 'receipt')['reason'])
        world.wizz.cards[0].update(mining=False)
        world.wizz.service.command(dict(op='cards', cards=world.wizz.cards))
        self.assertEqual([each['action'] for each in self.ask(world, 'stop', seconds=1.5)], ['stop'])

    def test_a_horizon_that_stopped_talking_does_not_look_alive_elsewhere(self):
        world = self.world()
        self.pair(world)
        self.look(world)
        self.assertGreaterEqual(last(world.alex, 'cards')['age_ms'], 4000)  # said once, before they were linked
        world.wizz.service.command(dict(op='cards', cards=world.wizz.cards))
        world.run(3)
        self.assertLess(last(world.alex, 'cards')['age_ms'], 4000)
        world.run(20)
        self.assertGreater(last(world.alex, 'cards')['age_ms'], 15000)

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

    def test_an_order_for_a_computer_that_is_off_is_given_up(self):
        world = self.world()
        self.pair(world)
        self.look(world)
        node = world.nodes.pop('WIZZ')
        world.alex.service.command(dict(op='order', device=node.service.me, card=A_CARD, action='start', id='local'))
        world.run(50)
        self.assertIn('Nothing was asked', last(world.alex, 'receipt')['reason'])
        world.nodes['WIZZ'] = node
        world.run(30)
        self.assertIsNone(last(node, 'order'))

    # ---- Taking away -------------------------------------------------------------------------------------------------
    def test_stop_all_holds_without_a_network_and_after_a_restart(self):
        world = self.world()
        self.pair(world)
        self.assertTrue(self.look(world))
        (world.wizz.directory / ACCESS_OFF).touch()  # Horizon writes it itself, whatever the state of this service
        self.assertEqual(self.look(world), {})
        self.assertEqual(self.ask(world, 'stop'), [])
        world.wizz = world.restart('WIZZ')
        self.assertEqual(self.look(world, 30), {})
        self.assertTrue(last(world.wizz, 'state')['off'])
        (world.wizz.directory / ACCESS_OFF).unlink()
        self.assertTrue(self.look(world, 30))

    def test_a_removed_computer_gets_nothing_and_is_told(self):
        world = self.world()
        alex, wizz = self.pair(world)
        self.look(world)
        world.wizz.service.command(dict(op='remove', device=alex))
        self.assertEqual(last(world.wizz, 'unlinked')['subject'], ALEX)
        world.alex.events.clear()
        world.run(30)
        self.assertIsNone(last(world.alex, 'cards'))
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

    def test_altered_replayed_and_reordered_frames_give_nothing(self):
        world = self.world()
        self.pair(world)
        for name in ('altered', 'replayed', 'reordered'):
            with self.subTest(name):
                world.alex.events.clear()
                held = []

                def wire(source, target, raw, name=name):
                    if source != 'stranger' or parse_frame(raw)[0] != DATA:
                        return raw
                    if name == 'altered':
                        return raw[:-1] + bytes([raw[-1] ^ 1])
                    if name == 'replayed':
                        world.queue.append((source, target, raw))
                        return raw
                    held.append(raw)
                    return held.pop(0) if len(held) > 1 else None

                world.wire = wire
                self.look(world, 20)
                self.assertIsNone(last(world.alex, 'cards'))
                world.wire = lambda source, target, raw: raw
                world.run(16)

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
        impostor.service._inbound = lambda *_: []
        tag = service.inbound_tag(secret, wizz)
        before = len(world.wizz.events)
        for _ in range(4):
            impostor.service.next_open.clear()
            impostor.service._open(wizz, tag, (1,), world.now)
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
