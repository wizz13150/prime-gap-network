"""The device service of this computer: one process, started and stopped by Horizon, that talks to nobody else.

    horizon-engine-host --remote-devices --directory D --network G --core-port P --core-credential C

Horizon writes one JSON object a line on its standard input (what the person in front of it did, and what its cards do) and
reads one a line on its standard output. There is no port and no file to write an order into. From the network it accepts
frames of the Core lane, from linked computers only, and two orders: start a card, stop it after its ticket.
"""
import argparse
from collections import deque
from dataclasses import dataclass, field
from hashlib import sha256
import json
import os
from pathlib import Path
import queue
import secrets
import sqlite3
import sys
import threading
import time

from horizon_core_rpc import CoreRpc, CoreRpcError, CoreRpcUnavailable
from remote_device_wire import (ACCEPT, CIRCUIT_BYTES, CIRCUIT_SECONDS, CLOSE, DATA, FRAGMENT, LOCAL, OFFER, OPEN, REGISTER,
                                SIZE, DeviceCredential, DeviceRelay, PinnedTLS, canonical, certificate_fingerprint,
                                elapsed_seconds, exact_fields, frame, hex_token, parse_canonical, parse_frame)
from remote_devices import ACTIONS, CONFIRM_SECONDS, DeviceStore, plain_name, plain_text

SERVICE_BIT = 1 << 27
MAX_PEERS = 8
MAX_OFFERS = 4          # by one neighbour at a time: it never takes the place of the others
REGISTER_INTERVAL = 5
WATCHED_INTERVAL, IDLE_INTERVAL, RETRY_INTERVAL = 2, 20, 4  # somebody looks at the other computer, nobody does, no answer
MEETING_INTERVAL = 1    # both persons are in front of their screens
ONLINE_SECONDS = 60
CODE_SECONDS = 600
ORDER_SECONDS = 45      # an order that cannot be delivered is given up: a card never starts long after the click
HORIZON_SECONDS = 5     # Horizon speaks every second; a longer silence, and a start would wait for it
LATEST_DATE = 2**53     # the last date that every computer writes alike
ALPHABET = '0123456789ABCDEFGHJKMNPQRSTVWXYZ'  # Crockford's: no letter that looks like a digit
ACCESS_OFF = 'remote-access-off'  # Horizon creates and removes this file itself: it needs neither this process nor the network
VIEW_MAX = 60000
AGE_MAX = 86_400_000


def read_code(typed):
    text = ''.join({'O': '0', 'I': '1', 'L': '1'}.get(letter, letter) for letter in str(typed).upper() if letter.isalnum())
    return text if len(text) == 8 and set(text) <= set(ALPHABET) else None


def meeting_tag(network, code):
    """Where two computers that share a code meet. The code gives no right: only the compared number does."""
    return sha256(b'PGN/device-meeting/1\0' + canonical([network, code])).digest()[:16]


def inbound_tag(secret, device):
    return sha256(b'PGN/device-inbound/1\0' + secret + bytes.fromhex(device)).digest()[:16]


def commitment(network, home, guest, nonce):
    return sha256(b'PGN/device-commitment/1\0' + canonical([network, home, guest, nonce])).hexdigest()


def compared_number(network, home, guest, home_nonce, guest_nonce):
    """Nine digits. The home computer is bound to its nonce before it reads the other one, so that a third computer in
    between has one chance in a thousand million, once (the numeric comparison of Bluetooth, RFC 6189 section 4.4)."""
    digest = sha256(b'PGN/device-number/1\0' + canonical([network, home, guest, home_nonce, guest_nonce])).digest()
    digits = '{:09d}'.format(int.from_bytes(digest[:8], 'big') % 10**9)
    return ' '.join((digits[:3], digits[3:6], digits[6:]))


def link_secret(network, home, guest, home_nonce, guest_nonce):
    return sha256(b'PGN/device-link/1\0' + canonical([network, home, guest, home_nonce, guest_nonce])).digest()


@dataclass
class Exchange:
    opened: float
    device: str | None                 # None: a meeting, nobody is known yet
    server: bool
    tls: PinnedTLS | None = None
    accepted: bool = False
    sent: int = 0
    received: int = 0
    bytes_in: int = 0
    pending: bytes = b''
    plain_in: bytearray = field(default_factory=bytearray)
    plain_out: bytes = b''
    nonce: str = ''
    commit: str = ''
    peer_pem: bytes = b''
    orders: tuple = ()
    asked: bool = False
    farewell: bool = False             # a computer removed here, that is told so and nothing else


@dataclass
class Meeting:
    code: str
    tag: bytes
    since: float
    step: str = 'code'                 # code, compare, allow, waiting, linked, failed
    typed: bytes | None = None         # the tag of the code typed here
    typed_since: float = 0
    peer_pem: bytes = b''
    secret: bytes = b''
    number: str = ''
    name: str = ''
    subject: str = ''
    device: str = ''
    problem: str = ''


class DeviceService:
    def __init__(self, directory, network, send, emit, *, elapsed=elapsed_seconds, wall=time.time):
        self.directory, self.network, self.emit = directory, network, emit
        self.elapsed, self.wall = elapsed, wall
        self.core_send = send
        self.store = DeviceStore(directory / 'devices.sqlite3', network)
        self.credential = DeviceCredential(directory)
        self.me = self.credential.device
        self.relay = DeviceRelay(self._send_from_relay, elapsed=elapsed)
        self.loopback = deque()
        self.exchanges = {}
        self.meeting = None
        self.name, self.subject = 'Computer', ''
        self.cards = {}                # card -> what Horizon says of it
        self.cards_at = 0              # when it said so: a Horizon that no longer answers must not look alive elsewhere
        self.revisions = {}
        self.watching = False
        self.forbidden = False         # the refusal said by Horizon, beside its file: it holds even on a disk that is full
        self.next_open, self.failures, self.home_relay = {}, {}, {}
        self.register_due = 0
        self.remote = {}               # what the other computers said last
        self.heard_at = {}             # and when, in elapsed time: no clock change makes one look present
        self.outgoing = {}             # device -> orders of this person, not yet settled
        self.settling = {}             # order -> when it was handed to Horizon
        self.last_state = None

    def close(self):
        self.store.close()

    # ---- What Horizon says -------------------------------------------------------------------------------------------
    def command(self, line):
        op = line.get('op')
        now = self.elapsed()
        if op == 'me':
            self.name = plain_name(line.get('name'))
            self.subject = line['subject'] if hex_token(line.get('subject'), 22) else ''
        elif op == 'cards':
            self._cards(line['cards'])
        elif op == 'watch':
            self.watching = line.get('on') is True
            if self.watching:
                self.next_open.clear()
        elif op == 'forbid':
            self.forbidden = line.get('on') is True
        elif op == 'add':
            code = ''.join(secrets.choice(ALPHABET) for _ in range(8))
            self.meeting = Meeting(code, meeting_tag(self.network, code), now)
            self.register_due = 0
        elif op == 'join':
            self._join(line.get('code'), now)
        elif op == 'compared':
            if self.meeting is not None and self.meeting.step == 'compare':
                if line.get('same') is True:
                    self.meeting.step = 'allow'
                else:
                    self._fail('The numbers differ: another computer answered instead of yours. Nothing was linked. Try again.')
        elif op == 'allow':
            self._allow(line, now)
        elif op == 'cancel':
            self._cancel()
        elif op == 'finish':
            self.meeting = None
        elif op == 'remove':
            self._remove(line.get('device'), self.wall())
        elif op == 'order':
            self._order(line, now)
        elif op == 'order_result':
            identity = line.get('id')
            if self.settling.pop(identity, None) is not None:
                self.store.settle_order(identity, 'done' if line.get('done') is True else 'refused', line.get('reason', ''))
        self.report()

    def _cards(self, rows):
        cards = {}
        for row in rows:
            card = row.get('id')
            if not hex_token(card, 16):
                continue
            view = row.get('view')
            state = bool(row.get('mining')), bool(row.get('stopping'))
            before = self.cards.get(card)
            if before is None or (before['mining'], before['stopping']) != state:
                self.revisions[card] = secrets.token_hex(8)
            cards[card] = dict(id=card, name=plain_name(row.get('name')), mining=state[0], stopping=state[1],
                               view=view if type(view) is dict and len(canonical(view)) <= VIEW_MAX else None)
        self.cards, self.cards_at = cards, self.elapsed()

    def _join(self, typed, now):
        code = read_code(typed)
        if self.meeting is None or self.meeting.step != 'code':
            return
        if code is None or code == self.meeting.code:
            self.meeting.problem = 'This is the code of this computer. Type the one shown on the other computer.' if code else 'This code is not complete.'
            return
        self.meeting.typed, self.meeting.typed_since, self.meeting.problem = meeting_tag(self.network, code), now, ''
        self.next_open.pop(None, None)

    def _allow(self, line, now):
        cards = [(row['id'], row.get('command') is True) for row in line.get('cards', ())
                 if row.get('see') is True or row.get('command') is True]
        if any(card not in self.cards for card, _ in cards):
            raise ValueError('This card is not in this computer')
        meeting = self.meeting
        if meeting is None or meeting.step != 'allow':
            self.store.allow(line.get('device'), cards)
            return
        meeting.device = self.store.link(meeting.peer_pem, meeting.secret, meeting.name, meeting.subject, cards, self.wall())
        meeting.step, meeting.since = 'waiting', now
        self.register_due = 0
        self.next_open.pop(meeting.device, None)

    def _fail(self, problem):
        self.meeting.step, self.meeting.problem = 'failed', problem

    def _cancel(self):
        meeting, self.meeting = self.meeting, None
        if meeting is not None and meeting.step == 'waiting':
            self._remove(meeting.device, self.wall())

    def _remove(self, device, at, *, spread=True, answering=None):
        subject = self.store.remove(device, min(at, self.wall()), said=at, spread=spread)
        if subject is None:
            return
        for link, exchange in tuple(self.exchanges.items()):
            if exchange.device == device and exchange is not answering:
                self._close(link)
        for known in (self.remote, self.heard_at, self.outgoing, self.next_open, self.failures, self.home_relay):
            known.pop(device, None)
        self.emit(dict(event='unlinked', device=device, subject=subject))

    def _order(self, line, now):
        device, card, action = line.get('device'), line.get('card'), line.get('action')
        seen = self.remote.get(device, {}).get(card)
        if action not in ACTIONS or seen is None or not seen['command']:
            self.emit(dict(event='receipt', id=line.get('id'), state='refused', reason='This computer may not do that there.'))
            return
        order = dict(id=secrets.token_hex(16), card=card, action=action, revision=seen['revision'])
        self.outgoing.setdefault(device, {})[order['id']] = dict(order=order, since=now, local=line.get('id'), sent=False)
        self.next_open[device] = 0

    # ---- Frames ------------------------------------------------------------------------------------------------------
    def _send(self, peer, raw):
        if peer == LOCAL:
            self.loopback.append((True, raw))
            return True
        return self.core_send(peer, raw)

    def _send_from_relay(self, peer, raw):
        if peer == LOCAL:
            self.loopback.append((False, raw))
            return True
        return self.core_send(peer, raw)

    def receive(self, peer, raw):
        """A frame of the network is for the relay or for this computer: never both."""
        try:
            kind, token, _, _ = parse_frame(raw)
        except ValueError:
            return
        if kind == OFFER or (kind in (ACCEPT, DATA, CLOSE) and (peer, token) in self.exchanges):
            self._receive(peer, raw)
        else:
            self.relay.receive(peer, raw)

    def turn(self):
        """Frames that this computer exchanges with its own relay."""
        for _ in range(256):
            if not self.loopback:
                return
            to_relay, raw = self.loopback.popleft()
            (self.relay.receive if to_relay else self._receive)(LOCAL, raw)

    def _close(self, link, *, notify=True):
        exchange = self.exchanges.pop(link, None)
        if exchange is not None and notify:
            self._send(link[0], frame(CLOSE, link[1]))

    def off(self):
        return self.forbidden or (self.directory / ACCESS_OFF).exists()

    def tick(self, peers):
        now = self.elapsed()
        peers = (LOCAL, *peers[:MAX_PEERS])
        self.relay.expire()
        for link, exchange in tuple(self.exchanges.items()):
            if link not in self.exchanges:
                continue
            if now - exchange.opened >= CIRCUIT_SECONDS or link[0] not in peers:
                self._close(link)
            else:
                self._flush(link, exchange)
        links, untold = self.store.links(), self.store.untold(self.wall())
        self._time_out(links, now)
        if now >= self.register_due:
            self.register_due = now + REGISTER_INTERVAL
            for tag in self._inbound(links, untold):
                for peer in peers:
                    self._send(peer, frame(REGISTER, tag))
        for device, secret in [(each.device, each.secret) for each in links.values()] + [(device, row[1]) for device, row in untold.items()]:
            self._open(device, inbound_tag(secret, device), peers, now)
        if self.meeting is not None and self.meeting.step == 'code' and self.meeting.typed:
            self._open(None, self.meeting.typed, peers, now)
        self.turn()
        self.report()

    def _inbound(self, links, untold):
        # In the order of their need: a relay keeps the first ones only.
        meeting = [self.meeting.tag] if self.meeting is not None and self.meeting.step == 'code' else []
        return (meeting + [inbound_tag(each.secret, self.me) for each in links.values()]
                + [inbound_tag(row[1], self.me) for row in untold.values()])

    def _time_out(self, links, now):
        meeting = self.meeting
        if meeting is not None:
            if meeting.step == 'code' and meeting.typed and now - meeting.typed_since >= ORDER_SECONDS:
                meeting.typed, meeting.problem = None, 'Nobody answered this code. Check it, and that Horizon is open and connected there.'
            if meeting.step in ('code', 'compare', 'allow') and now - meeting.since >= CODE_SECONDS:
                self._fail('This code has expired. Try again.')
        for each in links.values():
            if not each.confirmed and self.wall() - each.linked_at >= CONFIRM_SECONDS:
                if meeting is not None and meeting.device == each.device:
                    self._fail('The other computer did not agree in time. Nothing was linked.')
                self._remove(each.device, self.wall())
        for device, orders in tuple(self.outgoing.items()):
            for identity, order in tuple(orders.items()):
                if now - order['since'] >= ORDER_SECONDS:
                    del orders[identity]
                    self.emit(dict(event='receipt', id=order['local'], state='unknown' if order['sent'] else 'refused',
                                   reason='No answer from the other computer. Its card shows its real state when it is back.'
                                   if order['sent'] else 'The other computer cannot be reached. Nothing was asked.'))
        for identity, since in tuple(self.settling.items()):
            if now - since >= ORDER_SECONDS:
                del self.settling[identity]
                self.store.settle_order(identity, 'unknown', '')

    def _open(self, device, tag, peers, now):
        if now < self.next_open.get(device, 0) or any(each.device == device and not each.server for each in self.exchanges.values()):
            return
        # The relay that worked last time, or every node at once: the first that brings a proven answer wins.
        failures = self.failures.get(device, 0)
        self.failures[device] = failures + 1
        known = self.home_relay.get(device) if not failures else None
        chosen = (known,) if known in peers else peers
        meeting = self.meeting is not None and device in (None, self.meeting.device)
        self.next_open[device] = now + (MEETING_INTERVAL if meeting else RETRY_INTERVAL if failures < 5 or self.watching else IDLE_INTERVAL)
        for peer in chosen:
            link = peer, secrets.token_bytes(16)
            if self._send(peer, frame(OPEN, link[1], tag)):
                self.exchanges[link] = Exchange(now, device, server=False)

    def _flush(self, link, exchange):
        if not exchange.accepted:
            return
        if not exchange.pending:
            if exchange.plain_out:
                exchange.pending, exchange.plain_out = exchange.plain_out[:FRAGMENT], exchange.plain_out[FRAGMENT:]
            elif exchange.tls is not None and exchange.tls.outgoing.pending:
                exchange.pending = exchange.tls.outgoing.read(FRAGMENT)
        if exchange.pending and self._send(link[0], frame(DATA, link[1], exchange.pending, exchange.sent)):
            exchange.sent += 1
            exchange.pending = b''

    def _known(self, device):
        """The certificate this computer accepts for a device, and whether it only gets a farewell."""
        each = self.store.links().get(device)
        if each is not None:
            return each.pem, False
        row = self.store.untold(self.wall()).get(device)
        return (None, False) if row is None else (row[0], True)

    def _receive(self, peer, raw):
        try:
            kind, token, sequence, body = parse_frame(raw)
        except ValueError:
            return
        link, now = (peer, token), self.elapsed()
        exchange = self.exchanges.get(link)
        try:
            if kind == OFFER:
                if exchange is None:
                    self._offered(link, body, now)
                return
            if exchange is None:
                return
            if kind == CLOSE:
                self._close(link, notify=False)
                return
            if kind == ACCEPT and not exchange.server and not exchange.accepted:
                self._accepted(exchange)
            elif kind == DATA and exchange.accepted and sequence == exchange.received:
                exchange.received += 1
                exchange.bytes_in += len(body)
                if exchange.bytes_in > CIRCUIT_BYTES:
                    raise ValueError('Circuit exhausted')
                if exchange.tls is None:
                    exchange.plain_in += body
                    self._greeted(exchange)
                else:
                    exchange.tls.incoming.write(body)
            else:
                raise ValueError('Unexpected frame')
            if exchange.tls is not None and exchange.tls.handshake():
                (self._meet if exchange.device is None else self._talk)(link, exchange)
            if link in self.exchanges:
                self._flush(link, exchange)
        except (CoreRpcUnavailable, CoreRpcError):
            raise  # the node of this computer, not the neighbour
        except Exception:
            self._close(link)  # whatever a neighbour sends, only its own circuit ends

    def _offered(self, link, tag, now):
        served = [other[0] for other, each in self.exchanges.items() if each.server]
        if len(served) >= MAX_OFFERS * MAX_PEERS or served.count(link[0]) >= MAX_OFFERS:
            return
        meeting = self.meeting
        if meeting is not None and meeting.step == 'code' and tag == meeting.tag:
            if any(each.device is None and each.server and other[0] == link[0] for other, each in self.exchanges.items()):
                return
            exchange = Exchange(now, None, server=True, accepted=True)
        else:
            device = next((each for each, secret in
                           [(each.device, each.secret) for each in self.store.links().values()] +
                           [(each, row[1]) for each, row in self.store.untold(self.wall()).items()]
                           if tag == inbound_tag(secret, self.me)), None)
            if device is None:
                return
            pem, farewell = self._known(device)
            exchange = Exchange(now, device, server=True, accepted=True, farewell=farewell,
                                tls=PinnedTLS(self.credential, pem, server=True))
        if self._send(link[0], frame(ACCEPT, link[1])):
            self.exchanges[link] = exchange

    def _accepted(self, exchange):
        exchange.accepted = True
        if exchange.device is None:
            self._greet(exchange, dict(v=1, certificate=self.credential.pem.decode('ascii')))
            return
        pem, exchange.farewell = self._known(exchange.device)
        if pem is None:
            raise ValueError('This computer was removed')
        exchange.tls = PinnedTLS(self.credential, pem, server=False)

    def _alone(self, link, exchange):
        """The other computer has answered through this neighbour: the attempts through the others end."""
        for other, each in tuple(self.exchanges.items()):
            if other != link and each.device == exchange.device and not each.server:
                self._close(other)

    # ---- The meeting: two computers that only share a code ----------------------------------------------------------
    @staticmethod
    def _greet(exchange, value):
        data = canonical(value)
        exchange.plain_out += SIZE.pack(len(data)) + data

    def _greeted(self, exchange):
        """The certificates pass in clear, then everything is said inside TLS between those two certificates."""
        if len(exchange.plain_in) < SIZE.size:
            return
        size, = SIZE.unpack_from(exchange.plain_in)
        if not 0 < size <= 4096 or len(exchange.plain_in) > SIZE.size + size:
            raise ValueError('Invalid greeting')
        if len(exchange.plain_in) < SIZE.size + size:
            return
        value = parse_canonical(bytes(exchange.plain_in[SIZE.size:]), 4096)
        if (not exact_fields(value, 'v certificate' if exchange.server else 'v certificate commitment') or value['v'] != 1
                or type(value['certificate']) is not str):
            raise ValueError('Invalid greeting')
        exchange.peer_pem = value['certificate'].encode('ascii')
        peer = certificate_fingerprint(exchange.peer_pem)
        if peer == self.me:
            raise ValueError('This computer met itself')
        exchange.nonce = secrets.token_hex(32)
        if exchange.server:
            self._greet(exchange, dict(v=1, certificate=self.credential.pem.decode('ascii'),
                                       commitment=commitment(self.network, self.me, peer, exchange.nonce)))
        else:
            if not hex_token(value['commitment']):
                raise ValueError('Invalid greeting')
            exchange.commit = value['commitment']
        exchange.tls = PinnedTLS(self.credential, exchange.peer_pem, server=exchange.server)

    def _hello(self, exchange):
        return dict(v=1, nonce=exchange.nonce, name=self.name, subject=self.subject)

    def _meet(self, link, exchange):
        meeting = self.meeting
        if meeting is None or meeting.step != 'code':
            raise ValueError('Nobody is expected')
        if not exchange.server and not exchange.asked:
            exchange.asked = True
            exchange.tls.write(self._hello(exchange))
        value = exchange.tls.read()
        if value is None:
            return
        if (not exact_fields(value, 'v nonce name subject') or value['v'] != 1 or not hex_token(value['nonce'])
                or not (value['subject'] == '' or hex_token(value['subject'], 22))):
            raise ValueError('Invalid meeting')
        peer = certificate_fingerprint(exchange.peer_pem)
        home, guest = (self.me, peer) if exchange.server else (peer, self.me)
        nonces = (exchange.nonce, value['nonce']) if exchange.server else (value['nonce'], exchange.nonce)
        if exchange.server:
            exchange.tls.write(self._hello(exchange))  # only now: its nonce was committed before it read the other one
        elif commitment(self.network, home, guest, value['nonce']) != exchange.commit:
            raise ValueError('The other computer changed its number')
        meeting.peer_pem, meeting.name, meeting.subject = exchange.peer_pem, plain_name(value['name']), value['subject']
        meeting.secret = link_secret(self.network, home, guest, *nonces)
        meeting.number = compared_number(self.network, home, guest, *nonces)
        meeting.step, meeting.problem, meeting.typed = 'compare', '', None
        if exchange.server:
            exchange.asked = True  # the last message still leaves; the guest closes when it has read it
        else:
            self._alone(link, exchange)
            self._close(link)

    # ---- Two linked computers ----------------------------------------------------------------------------------------
    def _greeting(self, exchange):
        # A computer that is linked no longer learns its own removal, and nothing of the others.
        linked = exchange.device in self.store.links()
        return dict(v=1, network=self.network, sender=self.me, receiver=exchange.device, name=self.name, subject=self.subject,
                    removed=[row for row in self.store.removals() if linked or row[0] == exchange.device])

    def _heard(self, exchange, value, names):
        if (not exact_fields(value, 'v network sender receiver name subject removed ' + names) or value['v'] != 1
                or value['network'] != self.network or value['sender'] != exchange.device or value['receiver'] != self.me
                or not (value['subject'] == '' or hex_token(value['subject'], 22)) or type(value['removed']) is not list
                or len(value['removed']) > 64):
            raise ValueError('Invalid message')
        if self.elapsed() - exchange.opened >= CIRCUIT_SECONDS:
            raise ValueError('Too late')
        for row in value['removed']:
            if type(row) is not list or len(row) != 2 or not hex_token(row[0]) or type(row[1]) not in (int, float) or not 0 <= row[1] <= LATEST_DATE:
                raise ValueError('Invalid removal')
        links = self.store.links()
        if exchange.farewell or exchange.device not in links:
            return False  # a computer removed here takes nothing away any more
        if any(device == self.me for device, _ in value['removed']):
            # That computer left this one. It says nothing about the others, and is still answered, so that it stops asking.
            self._remove(exchange.device, self.wall(), spread=False, answering=exchange)
            return False
        for device, at in value['removed']:
            # Each removal acts once, and never on a computer that was added again since.
            if (device in links and device != exchange.device and links[device].linked_at < min(at, self.wall())
                    and not self.store.applied(device, at)):
                self._remove(device, at)
        self.failures[exchange.device], self.heard_at[exchange.device] = 0, self.elapsed()
        if self.store.heard(exchange.device, value['name'], value['subject'], self.wall()):
            self.emit(dict(event='linked', device=exchange.device, subject=value['subject'], name=plain_name(value['name'])))
            if self.meeting is not None and self.meeting.device == exchange.device:
                self.meeting.step, self.meeting.name = 'linked', plain_name(value['name'])
        return True

    def _talk(self, link, exchange):
        if not exchange.server and not exchange.asked:
            exchange.asked = True
            orders = [each['order'] for each in self.outgoing.get(exchange.device, {}).values()][:4]
            exchange.orders = tuple(order['id'] for order in orders)
            exchange.tls.write(dict(self._greeting(exchange), watching=self.watching, orders=[] if exchange.farewell else orders))
            for identity in exchange.orders:
                self.outgoing[exchange.device][identity]['sent'] = True
        value = exchange.tls.read()
        if value is None:
            return
        if exchange.server:
            self._answer(exchange, value)
        else:
            self._answered(exchange, value)
            if exchange.device in self.heard_at:
                self.home_relay[exchange.device] = link[0]
            self._alone(link, exchange)
            self._close(link)

    def _answer(self, exchange, value):
        if not (self._heard(exchange, value, 'watching orders') and type(value['orders']) is list and len(value['orders']) <= 4):
            exchange.tls.write(dict(self._greeting(exchange), cards=[], receipts=[], age_ms=0))
            self.store.told(exchange.device)
            return
        receipts = [self._obey(exchange.device, order) for order in value['orders']]
        rights = {} if self.off() else self.store.rights(exchange.device)
        cards = [dict(id=card, name=self.cards[card]['name'], mining=self.cards[card]['mining'],
                      stopping=self.cards[card]['stopping'], command=command, revision=self.revisions[card],
                      view=self.cards[card]['view'] if value['watching'] is True else None)
                 for card, command in rights.items() if card in self.cards]
        exchange.tls.write(dict(self._greeting(exchange), cards=cards, receipts=receipts,
                                age_ms=min(int((self.elapsed() - self.cards_at) * 1000), AGE_MAX)))

    def _obey(self, device, order):
        """Every check, then the journal, then Horizon: an order that is not written is not given."""
        if (not exact_fields(order, 'id card action revision') or not hex_token(order['id'], 16) or not hex_token(order['card'], 16)
                or order['action'] not in ACTIONS or not hex_token(order['revision'], 8)):
            raise ValueError('Invalid order')
        identity, card, action = order['id'], order['card'], order['action']

        def refused(reason):
            return dict(id=identity, state='refused', reason=reason)
        known = self.store.order(identity)
        if known is not None and known['device'] == device:
            return dict(id=identity, state=known['state'], reason=known['reason'])
        if self.off():
            return refused('Remote access is off on that computer.')
        if self.store.rights(device).get(card) is not True or known is not None:
            return refused('That computer does not allow it.')
        if card not in self.cards:
            return refused('This card is not there any more.')
        if action == 'start' and self.elapsed() - self.cards_at > HORIZON_SECONDS:
            return refused('Horizon does not answer on that computer right now.')
        if action == 'start' and order['revision'] != self.revisions[card]:
            return refused('The card changed meanwhile. Look at it, then ask again.')
        try:
            self.store.open_order(identity, device, card, action, self.wall())
        except sqlite3.Error:
            if action == 'start':
                return refused('That computer cannot write its journal.')
        self.settling[identity] = self.elapsed()
        self.emit(dict(event='order', id=identity, card=card, action=action, name=self.store.links()[device].name,
                       at_ms=int(self.wall() * 1000)))
        return dict(id=identity, state='asked', reason='')

    def _answered(self, exchange, value):
        if not self._heard(exchange, value, 'cards receipts age_ms'):
            self.store.told(exchange.device)
            return
        if type(value['age_ms']) is not int or not 0 <= value['age_ms'] <= AGE_MAX:
            raise ValueError('Invalid age')
        cards = {}
        for row in value['cards']:
            if (not exact_fields(row, 'id name mining stopping command revision view') or not hex_token(row['id'], 16)
                    or not hex_token(row['revision'], 8) or not (row['view'] is None or type(row['view']) is dict) or len(cards) >= 16):
                raise ValueError('Invalid card')
            cards[row['id']] = dict(row, name=plain_name(row['name']), mining=row['mining'] is True,
                                    stopping=row['stopping'] is True, command=row['command'] is True)
        now = self.elapsed()
        self.remote[exchange.device] = cards
        waiting = False
        for receipt in value['receipts'][:4]:
            order = self.outgoing.get(exchange.device, {}).get(receipt['id'])
            if order is None or receipt['state'] not in ('asked', 'done', 'refused', 'unknown'):
                continue
            if receipt['state'] == 'asked':
                waiting = True
                continue
            del self.outgoing[exchange.device][receipt['id']]
            self.emit(dict(event='receipt', id=order['local'], state=receipt['state'], reason=plain_text(receipt['reason'], 200)))
        self.next_open[exchange.device] = now + (1 if waiting else WATCHED_INTERVAL if self.watching else IDLE_INTERVAL)
        self.emit(dict(event='cards', device=exchange.device, name=plain_name(value['name']),
                       age_ms=value['age_ms'] + int((now - exchange.opened) * 1000), cards=list(cards.values())))

    # ---- What Horizon shows ------------------------------------------------------------------------------------------
    def report(self):
        now = self.elapsed()
        mine = [dict(id=card, name=row['name']) for card, row in self.cards.items()]
        computers = [dict(id=self.me, name=self.name, here=True, subject=self.subject, online=True, seen=0,
                          cards=[row['name'] for row in mine], allowed=[], asked=None)]
        for each in self.store.links().values():
            if not each.confirmed:
                continue
            rights, shown = self.store.rights(each.device), self.remote.get(each.device, {})
            computers.append(dict(id=each.device, name=each.name, here=False, subject=each.subject, seen=int(each.seen),
                                  asked=self.store.last_order(each.device),
                                  online=now - self.heard_at.get(each.device, -ONLINE_SECONDS) < ONLINE_SECONDS,
                                  cards=[row['name'] for row in shown.values()],
                                  allowed=[dict(row, see=row['id'] in rights, command=rights.get(row['id'], False)) for row in mine]))
        meeting = self.meeting
        state = dict(event='state', off=self.off(), computers=computers, step=meeting.step if meeting else 'list',
                     busy=bool(meeting and meeting.typed), code='-'.join((meeting.code[:4], meeting.code[4:])) if meeting else '',
                     number=meeting.number if meeting else '', other=meeting.name if meeting else '',
                     problem=meeting.problem if meeting else '', cards=mine)
        # When it was last heard changes at each answer: Horizon is told, but the list is not drawn again for it.
        if state != self.last_state:
            self.last_state = state
            self.emit(state)

    def active(self):
        return bool(self.exchanges or self.relay.circuits or self.loopback)


def serve(rpc, directory, network, source, emit):
    """Until Horizon closes the pipe."""
    lines = queue.Queue()

    def listen():
        for line in source:
            lines.put(line)
        lines.put(None)

    def send(peer, raw):
        return rpc.call('pgndevicesend', [peer, raw.hex()]) is True

    threading.Thread(target=listen, daemon=True).start()
    service = DeviceService(directory, network, send, emit)
    peers, next_peers, next_tick, awake = (), 0, 0, 0
    try:
        while True:
            now = elapsed_seconds()
            busy = False
            try:
                while True:
                    line = lines.get_nowait()
                    if line is None:
                        return
                    busy = True
                    try:
                        service.command(json.loads(line))
                    except (KeyError, TypeError, ValueError, sqlite3.Error) as error:
                        emit(dict(event='problem', text=str(error)[:200]))
            except queue.Empty:
                pass
            try:
                if now >= next_peers:
                    peers = tuple(row['id'] for row in rpc.call('getpeerinfo')
                                  if type(row.get('id')) is int and int(row.get('services', '0'), 16) & SERVICE_BIT)
                    next_peers = now + REGISTER_INTERVAL
                for row in rpc.call('pgndevicepoll'):
                    busy = True
                    service.receive(row['peer'], bytes.fromhex(row['frame']))
                    service.turn()
                if busy or now >= next_tick:
                    service.tick(peers)
                    next_tick = now + (0.05 if service.active() else 0.5)
            except (CoreRpcUnavailable, CoreRpcError, OSError) as error:
                if isinstance(error, CoreRpcError) and error.code == -32601:
                    raise SystemExit(2)  # an older node: nothing remote exists there
                time.sleep(1)
            except sqlite3.Error as error:  # a disk that is full or slow: this register is read again, the service stays
                emit(dict(event='problem', text=str(error)[:200]))
                time.sleep(1)
            if busy:
                awake = now + 5
            time.sleep(0.02 if service.active() or now < awake else 0.15)
    finally:
        service.close()


def main(argv):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--directory', type=Path, required=True)
    parser.add_argument('--network', required=True)
    parser.add_argument('--core-port', type=int, required=True)
    parser.add_argument('--core-credential', type=Path, required=True)
    args = parser.parse_args(argv)
    if not hex_token(args.network):
        parser.error('Invalid network')
    args.directory.mkdir(mode=0o700, parents=True, exist_ok=True)
    if os.name != 'nt':
        args.directory.chmod(0o700)  # Horizon may have made it first, for "Stop all remote access"
    out = sys.stdout.buffer

    def emit(value):
        out.write(canonical(value) + b'\n')
        out.flush()

    serve(CoreRpc(args.core_port, args.core_credential, args.network, ''), args.directory, args.network, sys.stdin.buffer, emit)
    return 0
