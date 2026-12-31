"""The device service of this computer: one process, started and stopped by Horizon, that talks to nobody else.

    horizon-engine-host --remote-devices --directory D --network G --core-port P --core-credential C

Horizon writes one JSON object a line on its standard input (what the person in front of it did, and what its cards do) and
reads one a line on its standard output. There is no port and no file to write an order into. From the network it accepts
frames of the Core lane, from linked computers only, and two orders: start a card, stop it.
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
import ssl
import sys
import threading
import time

from horizon_core_rpc import CoreRpc, CoreRpcError, CoreRpcUnavailable
from remote_device_wire import (ACCEPT, CIRCUIT_BYTES, CIRCUIT_SECONDS, CLOSE, DATA, FRAGMENT, LOCAL, LOCAL_CIRCUIT_BYTES,
                                LOCAL_CIRCUIT_SECONDS, MAX_APP, MAX_DOCUMENT, OFFER, OPEN, RECOVER_VERSION, OPENCL_CARD_VERSION, REGISTER,
                                SIZE, DeviceCredential,
                                DeviceRelay, PinnedTLS, Pulse, canonical, certificate_fingerprint,
                                elapsed_seconds, exact_fields, frame, hex_token, invalid_endpoint, parse_canonical, parse_frame)
from remote_devices import ACTIONS, CONFIRM_SECONDS, MAX_CARDS, STATES, DeviceStore, plain_name, plain_text, valid_card_token

SERVICE_BIT = 1 << 27
MAX_PEERS = 8
MAX_OFFERS = 4          # by one neighbour at a time: it never takes the place of the others
REGISTER_INTERVAL, MEETING_REGISTER = 20, 2
IDLE_INTERVAL, MEETING_INTERVAL = 20, 1
UPDATE_SECONDS, PULSE_SECONDS, SILENCE_SECONDS = 1, 5, 11
CORPUS_SECONDS = 5      # its counts move with each list: often enough to follow, never a stream
CORPUS_STATES = ('on', 'starting', 'no_folder', 'off')
HANDSHAKE_SECONDS, ROTATE_SECONDS, ROUTE_WAIT = 8, 12, 0.3
MAX_PENDING, MESSAGE_BURST, MESSAGE_RATE = 16, 32, 4
SAMPLE_BURST = 12       # a network that stalled for a few seconds delivers them all at once
BYTE_BURST = 2 * MAX_APP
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
    bytes_out: int = 0
    pending: bytes = b''
    plain_in: bytearray = field(default_factory=bytearray)
    plain_out: bytes = b''
    nonce: str = ''
    commit: str = ''
    peer_pem: bytes = b''
    asked: bool = False
    farewell: bool = False             # a computer removed here, that is told so and nothing else
    linked_at: float | None = None
    local: bool = False
    replaces: tuple | None = None
    retires: tuple | None = None
    meta: dict | None = None
    peer_meta: dict | None = None
    next_meta: float = 0
    ready_at: float | None = None
    peer_ready: bool = False
    peer_active: bool = False
    active_sent: bool = False
    healthy: bool = False
    leaving: bool = False
    quiet: bool = False
    sent_cards: dict | None = None
    seen_cards: dict | None = None
    sent_corpus: dict | None = None
    next_corpus: float = 0
    sent_base: int = 0
    seen_base: int = 0
    seq: int = 0
    age: int = 0
    stamped: float = 0
    updated: float = 0
    sample_age: int = 0
    checked: float = 0
    source: tuple | None = None
    pulsed: float = 0
    dirty: bool = False
    credits: float = MESSAGE_BURST
    byte_credits: float = BYTE_BURST
    credit_at: float = 0
    state_credit: float = SAMPLE_BURST
    state_at: float | None = None
    samples_out: int = 0
    samples_in: int = 0
    leases: deque = field(default_factory=lambda: deque(maxlen=16))
    granted: dict | None = None
    asks: set = field(default_factory=set)
    receipts: dict = field(default_factory=dict)

    @property
    def opencl_cards(self):
        return self.tls.version >= OPENCL_CARD_VERSION

    def limits(self):
        return (LOCAL_CIRCUIT_SECONDS, LOCAL_CIRCUIT_BYTES) if self.local else (CIRCUIT_SECONDS, CIRCUIT_BYTES)


def card_row(row, *, opencl=True):
    if (not exact_fields(row, 'id name mining stopping command revision view')
            or not valid_card_token(row['id'], opencl=opencl)
            or not hex_token(row['revision'], 8) or type(row['name']) is not str
            or any(type(row[key]) is not bool for key in ('mining', 'stopping', 'command'))
            or not (row['view'] is None or type(row['view']) is dict)):
        raise ValueError('Invalid card')
    return dict(row, name=plain_name(row['name']))


def corpus_row(row):
    """The extra corpus of a computer: whether it is kept there and two counts. No folder, no list, no name."""
    if (not exact_fields(row, 'state lists audited') or row['state'] not in CORPUS_STATES
            or any(row[key] is not None and (type(row[key]) is not int or not 0 <= row[key] <= LATEST_DATE)
                   for key in ('lists', 'audited'))):
        raise ValueError('Invalid extra corpus')
    return dict(row)


def difference(before, after, descend):
    put, drop, inside = {}, sorted(before.keys() - after.keys()), {}
    for key, value in after.items():
        if key not in before:
            put[key] = value
        elif before[key] is value:
            continue
        elif key in descend and type(before[key]) is dict and type(value) is dict:
            patch = difference(before[key], value, descend[key])
            if any(patch):
                inside[key] = patch
        elif before[key] != value or canonical(before[key]) != canonical(value):
            put[key] = value
    return [put, drop, inside]


def patched(before, patch, descend):
    if type(patch) is not list or len(patch) != 3:
        raise ValueError('Invalid field change')
    put, drop, inside = patch
    if (type(put) is not dict or type(drop) is not list or type(inside) is not dict
            or any(type(key) is not str for key in drop) or len(set(drop)) != len(drop)
            or not before.keys() >= set(drop) or not descend.keys() >= inside.keys()
            or set(drop) & (put.keys() | inside.keys()) or put.keys() & inside.keys() or not any(patch)):
        raise ValueError('Invalid field change')
    result = {key: value for key, value in before.items() if key not in drop}
    result.update(put)
    for key, change in inside.items():
        if type(result.get(key)) is not dict:
            raise ValueError('Invalid nested change')
        result[key] = patched(result[key], change, descend[key])
    return result


CARD_FIELDS = {'view': {'work': {'scopes': {'ticket': {}, 'session': {}, 'history': {}}}}}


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
        self.epoch, self.state_seq = secrets.token_hex(8), 0
        self.relay = DeviceRelay(self._send_from_relay, elapsed=elapsed)
        self.loopback = deque()
        self.exchanges, self.sessions = {}, {}
        self.meeting = None
        self.name, self.subject = 'Computer', ''
        self.cards = {}                # card -> what Horizon says of it
        self.cards_at = 0              # when it said so: a Horizon that no longer answers must not look alive elsewhere
        self.cards_frame = 0
        self.revisions = {}
        self.corpus = None             # what Horizon says of the extra corpus here
        self.corpora = {}              # and what the other computers said of theirs, in which of their runs
        self.watching = False
        self.forbidden = False         # the refusal said by Horizon, beside its file: it holds even on a disk that is full
        self.next_open, self.failures, self.home_relay = {}, {}, {}
        self.register_due = 0
        self.scan_due, self.report_due = 0, 0
        self.peers, self.inbound, self.offers = (), {}, {}
        self.remote = {}               # what the other computers said last
        self.presented = {}            # which state is visible across overlapping circuits
        self.heard_at = {}             # and when, in elapsed time: no clock change makes one look present
        self.outgoing = {}             # device -> orders of this person, not yet settled
        self.confirm_until = {}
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
        elif op == 'corpus':
            self.corpus = corpus_row(line.get('corpus'))
        elif op == 'watch':
            was_watching = self.watching
            self.watching = line.get('on') is True
            if self.watching and not was_watching:
                self.next_open.clear()
                self.scan_due = 0
            for exchange in self.exchanges.values():
                exchange.next_meta = 0
        elif op == 'forbid':
            self.forbidden = line.get('on') is True
        elif op == 'add':
            code = ''.join(secrets.choice(ALPHABET) for _ in range(8))
            self.meeting = Meeting(code, meeting_tag(self.network, code), now)
            self.register_due = 0
            self.scan_due = 0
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
            if identity in self.settling:
                self.store.settle_order(identity, 'done' if line.get('done') is True else 'refused', line.get('reason', ''))
                del self.settling[identity]
        self.report()

    def _cards(self, rows):
        cards = {}
        for row in rows:
            card = row.get('id')
            if not valid_card_token(card):
                continue
            view = row.get('view')
            state = bool(row.get('mining')), bool(row.get('stopping'))
            before = self.cards.get(card)
            if before is None or (before['mining'], before['stopping']) != state:
                self.revisions[card] = secrets.token_hex(8)
            cards[card] = dict(id=card, name=plain_name(row.get('name')), mining=state[0], stopping=state[1],
                               view=view if type(view) is dict and len(canonical(view)) <= VIEW_MAX else None)
        self.cards, self.cards_at = cards, self.elapsed()
        self.cards_frame += 1

    def _join(self, typed, now):
        code = read_code(typed)
        if self.meeting is None or self.meeting.step != 'code':
            return
        if code is None or code == self.meeting.code:
            self.meeting.problem = 'This is the code of this computer. Type the one shown on the other computer.' if code else 'This code is not complete.'
            return
        self.meeting.typed, self.meeting.typed_since, self.meeting.problem = meeting_tag(self.network, code), now, ''
        self.next_open.pop(None, None)
        self.scan_due = 0

    def _allow(self, line, now):
        cards = [(row['id'], row.get('command') is True) for row in line.get('cards', ())
                 if row.get('see') is True or row.get('command') is True]
        if any(card not in self.cards for card, _ in cards):
            raise ValueError('This card is not in this computer')
        meeting = self.meeting
        if meeting is None or meeting.step != 'allow':
            self.store.allow(line.get('device'), cards)
            for exchange in self.exchanges.values():
                if exchange.device == line.get('device'):
                    exchange.checked = 0
            return
        meeting.device = self.store.link(meeting.peer_pem, meeting.secret, meeting.name, meeting.subject, cards, self.wall())
        self.confirm_until[meeting.device] = now + CONFIRM_SECONDS
        meeting.step, meeting.since = 'waiting', now
        self.register_due = 0
        self.scan_due = 0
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
        for known in (self.remote, self.corpora, self.presented, self.heard_at, self.outgoing, self.next_open, self.failures, self.home_relay,
                      self.offers, self.confirm_until):
            known.pop(device, None)
        self.register_due = self.scan_due = 0
        for exchange in self.exchanges.values():
            exchange.next_meta = 0
        self.emit(dict(event='unlinked', device=device, subject=subject))

    def _order(self, line, now):
        device, card, action = line.get('device'), line.get('card'), line.get('action')
        seen = self.remote.get(device, {}).get(card)
        if action not in ACTIONS or seen is None or not seen['command']:
            self.emit(dict(event='receipt', id=line.get('id'), state='refused', reason='This computer may not do that there.'))
            return
        pending = self.outgoing.setdefault(device, {})
        if len(pending) >= MAX_PENDING:
            self.emit(dict(event='receipt', id=line.get('id'), state='refused', reason='Too many orders are waiting.'))
            return
        order = dict(id=secrets.token_hex(16), card=card, action=action, revision=seen['revision'])
        pending[order['id']] = dict(order=order, since=now, local=line.get('id'), sent=False)
        self.next_open[device] = 0
        self.scan_due = 0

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
            link = invalid_endpoint(peer, raw)
            if link in self.exchanges:
                self._close(link)
            else:
                self.relay.receive(peer, raw)
            return
        if kind == OFFER or (peer, token) in self.exchanges:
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
        if exchange is None:
            return
        device = exchange.device
        if self.sessions.get(device) == link:
            del self.sessions[device]
            # What was seen last stays on the screen with its age, which greys it: a short cut empties nothing.
            if not self._select(device, self.elapsed(), force=True) and not exchange.quiet:
                self._retry(device, self.elapsed())
        if notify:
            self._send(link[0], frame(CLOSE, link[1]))

    def _stop(self, link, exchange):
        """Remote access is off here. Whatever happens to the last word, the session ends now."""
        try:
            self._withdraw(link, exchange)
        except Exception:
            pass
        self._close(link)

    def _withdraw(self, link, exchange):
        """The last word of a session that the person here stops: nothing is shown there any more. Nothing else leaves."""
        if exchange.device is not None and exchange.sent_cards and not exchange.leaving and not self._buffered(exchange):
            exchange.tls.write(dict(kind='revoke', base=exchange.sent_base, drop=sorted(exchange.sent_cards), revoke=[],
                                    seq=self.state_seq + 1))
            self.state_seq += 1
            while exchange.tls.outgoing.pending and self._send(
                    link[0], frame(DATA, link[1], exchange.tls.outgoing.read(FRAGMENT), exchange.sent)):
                exchange.sent += 1

    def off(self):
        return self.forbidden or (self.directory / ACCESS_OFF).exists()

    def tick(self, peers):
        now = self.elapsed()
        peers = (LOCAL, *dict.fromkeys(peers[:MAX_PEERS]))
        if peers != self.peers:
            self.peers = peers
            self.register_due = self.scan_due = 0
            for device in self.next_open.keys() - self.sessions.keys():
                self.next_open[device] = now
        self.relay.expire()
        disabled = self.off()
        for link, exchange in tuple(self.exchanges.items()):
            if link not in self.exchanges:
                continue
            if disabled:
                self._stop(link, exchange)
                continue
            if link[0] not in peers or self._expired(exchange, now):
                self._close(link)
                continue
            try:
                if exchange.device is not None and now >= exchange.checked:
                    self._access(exchange)
                if exchange.device is not None and exchange.tls is not None and exchange.tls.authenticated:
                    self._talk(link, exchange, now)
                self._flush(link, exchange)
            except (ValueError, sqlite3.Error, ssl.SSLError):
                self._close(link)
        if disabled:
            self.register_due = 0
        if now >= self.scan_due:
            self.scan_due = now + 0.25
            links, untold = self.store.links(), self.store.untold(self.wall())
            self._time_out(links, now)
            if not disabled:
                self._rendezvous(links, untold, now)
        self.turn()
        if now >= self.report_due:
            self.report_due = now + UPDATE_SECONDS
            self.report()

    def _rendezvous(self, links, untold, now):
        meeting = self.meeting if self.meeting is not None and self.meeting.step == 'code' else None
        devices = {device: each.secret for device, each in links.items()}
        devices.update((device, row[1]) for device, row in untold.items())
        for known in (self.offers, self.next_open, self.failures, self.home_relay):
            for device in known.keys() - devices.keys() - {None}:
                del known[device]
        for attempts in self.offers.values():
            for peer in attempts.keys() - set(self.peers):
                del attempts[peer]
        self.inbound = {inbound_tag(secret, self.me): device for device, secret in devices.items()}
        if now >= self.register_due:
            self.register_due = now + (MEETING_REGISTER if meeting else REGISTER_INTERVAL)
            tags = ([meeting.tag] if meeting else []) + list(self.inbound)
            for peer in self.peers:
                for tag in tags:
                    self._send(peer, frame(REGISTER, tag))
        for device, secret in devices.items():
            self._open(device, inbound_tag(secret, device), now)
        if meeting and meeting.typed:
            self._open(None, meeting.typed, now)

    @staticmethod
    def _expired(exchange, now):
        seconds, _ = exchange.limits()
        age = now - exchange.opened
        if exchange.ready_at is None or not exchange.peer_ready:
            return age >= HANDSHAKE_SECONDS
        return age >= seconds or now - exchange.stamped >= SILENCE_SECONDS

    def _time_out(self, links, now):
        meeting = self.meeting
        if meeting is not None:
            if meeting.step == 'code' and meeting.typed and now - meeting.typed_since >= ORDER_SECONDS:
                meeting.typed, meeting.problem = None, 'Nobody answered this code. Check it, and that Horizon is open and connected there.'
            if meeting.step in ('code', 'compare', 'allow') and now - meeting.since >= CODE_SECONDS:
                self._fail('This code has expired. Try again.')
        for each in links.values():
            if self._confirmation_expired(each.device, each.linked_at, each.confirmed, now):
                if meeting is not None and meeting.device == each.device:
                    self._fail('The other computer did not agree in time. Nothing was linked.')
                self._remove(each.device, self.wall())
        for device, orders in tuple(self.outgoing.items()):
            for identity, order in tuple(orders.items()):
                if now - order['since'] >= (ORDER_SECONDS if order['sent'] else SILENCE_SECONDS):
                    del orders[identity]
                    for exchange in self.exchanges.values():
                        if exchange.device == device:
                            exchange.asks.discard(identity)
                    self.emit(dict(event='receipt', id=order['local'], state='unknown' if order['sent'] else 'refused',
                                   reason='No answer from the other computer. Its card shows its real state when it is back.'
                                   if order['sent'] else 'The other computer cannot be reached. Nothing was asked.'))
        for identity, since in tuple(self.settling.items()):
            if now - since >= ORDER_SECONDS:
                self.store.settle_order(identity, 'unknown', '')
                del self.settling[identity]

    def _retry(self, device, now):
        failures = self.failures.get(device, 0)
        self.failures[device] = failures + 1
        self.next_open[device] = now + min(2 ** min(failures, 5), IDLE_INTERVAL)

    def _open(self, device, tag, now):
        current = self.sessions.get(device)
        active = self.exchanges.get(current)
        if now < self.next_open.get(device, 0) or any(
                link != current and each.device == device and not each.server for link, each in self.exchanges.items()):
            return
        reservation = self.relay.reservations.get(tag)
        direct = reservation is not None and reservation[0] in self.peers and reservation[0] != LOCAL
        upgrade = active is not None and not active.local and direct
        if active is not None and not upgrade:
            seconds, size = active.limits()
            if active.server or not (self.watching or self._peer_watching(active)):
                return
            if (now - active.opened < seconds - ROTATE_SECONDS
                    and max(active.bytes_in, active.bytes_out) < size - max(2 * MAX_APP + 4096, size // 8)):
                return
        known = self.home_relay.get(device)
        first = not self.failures.get(device)
        chosen = ((LOCAL,) if direct and first else (known,) if known in self.peers and first
                  else self.peers)
        meeting = self.meeting is not None and device in (None, self.meeting.device)
        if meeting:
            self.next_open[device] = now + MEETING_INTERVAL
        else:
            self._retry(device, now)
        for peer in chosen:
            link = peer, secrets.token_bytes(16)
            if self._send(peer, frame(OPEN, link[1], tag)):
                self.exchanges[link] = Exchange(now, device, server=False, local=peer == LOCAL, replaces=current)

    def _flush(self, link, exchange):
        if link not in self.exchanges or not exchange.accepted:
            return
        if self.off() or self._expired(exchange, self.elapsed()):
            raise ValueError('Device session expired')
        if not self._buffered(exchange):
            return
        if exchange.device is not None:
            self._access(exchange)
            if exchange.granted is not None:
                rights = self.store.rights(exchange.device)
                if any(card not in rights or (command and not rights[card])
                       for card, command in exchange.granted.items()):
                    raise ValueError('Card access changed before sending')
        if not exchange.pending:
            if exchange.plain_out:
                exchange.pending, exchange.plain_out = exchange.plain_out[:FRAGMENT], exchange.plain_out[FRAGMENT:]
            elif exchange.tls is not None and exchange.tls.outgoing.pending:
                exchange.pending = exchange.tls.outgoing.read(FRAGMENT)
        if exchange.bytes_out + len(exchange.pending) > exchange.limits()[1]:
            raise ValueError('Circuit exhausted')
        if exchange.pending and self._send(link[0], frame(DATA, link[1], exchange.pending, exchange.sent)):
            exchange.sent += 1
            exchange.bytes_out += len(exchange.pending)
            exchange.pending = b''
            if not self._buffered(exchange):
                exchange.granted = None

    @staticmethod
    def _buffered(exchange):
        return bool(exchange.pending or exchange.plain_out or (exchange.tls and exchange.tls.outgoing.pending))

    def _known(self, device):
        """The certificate this computer accepts for a device, and whether it only gets a farewell."""
        each = self.store.links().get(device)
        if each is not None:
            return each.pem, False
        row = self.store.untold(self.wall()).get(device)
        return (None, False) if row is None else (row[0], True)

    def _access(self, exchange):
        if self.off():
            raise ValueError('Remote access is off')
        if exchange.leaving:
            return
        device = exchange.device
        if exchange.farewell:
            if device not in self.store.untold(self.wall()):
                raise ValueError('Farewell expired')
            return
        row = self.store.db.execute('SELECT linked_at,confirmed FROM links WHERE device=?', (device,)).fetchone()
        if (row is None or (exchange.linked_at is not None and exchange.linked_at != row[0])
                or self._confirmation_expired(device, *row, self.elapsed())):
            raise ValueError('Device link expired')
        exchange.linked_at = row[0]

    def _confirmation_expired(self, device, linked_at, confirmed, now):
        if confirmed:
            self.confirm_until.pop(device, None)
            return False
        remaining = max(0, min(CONFIRM_SECONDS, linked_at + CONFIRM_SECONDS - self.wall()))
        return now >= self.confirm_until.setdefault(device, now + remaining)

    def _receive(self, peer, raw):
        try:
            kind, token, sequence, body = parse_frame(raw)
        except ValueError:
            return
        link, now = (peer, token), self.elapsed()
        exchange = self.exchanges.get(link)
        try:
            if kind == OFFER:
                if exchange is not None:
                    raise ValueError('Repeated device offer')
                self._offered(link, body, now)
                return
            if exchange is None:
                return
            if kind == CLOSE:
                self._close(link, notify=False)
                return
            if self.off():
                self._stop(link, exchange)
                return
            if self._expired(exchange, now):
                raise ValueError('Device session expired')
            if exchange.device is not None:
                self._access(exchange)
            if kind == ACCEPT and not exchange.server and not exchange.accepted:
                self._accepted(exchange)
            elif kind == DATA and exchange.accepted and sequence == exchange.received:
                exchange.received += 1
                exchange.bytes_in += len(body)
                passed = now - exchange.credit_at
                exchange.credit_at = now
                exchange.credits = min(MESSAGE_BURST, exchange.credits + passed * MESSAGE_RATE)
                exchange.byte_credits = min(BYTE_BURST, exchange.byte_credits + passed * BYTE_BURST) - len(body)
                if exchange.bytes_in > exchange.limits()[1] or exchange.byte_credits < 0:
                    raise ValueError('Circuit exhausted')
                if exchange.tls is None:
                    exchange.plain_in += body
                    self._greeted(exchange)
                else:
                    exchange.tls.incoming.write(body)
            else:
                raise ValueError('Unexpected frame')
            if exchange.tls is not None and exchange.tls.handshake():
                if exchange.device is None:
                    self._meet(link, exchange)
                else:
                    self._talk(link, exchange, now)
            if link in self.exchanges:
                self._flush(link, exchange)
        except (CoreRpcUnavailable, CoreRpcError):
            raise  # the node of this computer, not the neighbour
        except Exception:
            self._close(link)  # whatever a neighbour sends, only its own circuit ends

    def _offered(self, link, tag, now):
        served = [other[0] for other, each in self.exchanges.items() if each.server]
        if self.off() or len(served) >= MAX_OFFERS * MAX_PEERS or served.count(link[0]) >= MAX_OFFERS:
            return
        meeting = self.meeting
        if meeting is not None and meeting.step == 'code' and tag == meeting.tag:
            if any(each.device is None and each.server and other[0] == link[0] for other, each in self.exchanges.items()):
                return
            exchange = Exchange(now, None, server=True, accepted=True)
        else:
            device = self.inbound.get(tag)
            if device is None or link[0] not in self.peers:  # registered with these neighbours only: nobody else has an offer to bring
                return
            pem, farewell = self._known(device)
            # Counted neighbour by neighbour: one that offers and never answers takes no place of the others.
            attempts = self.offers.setdefault(device, {}).setdefault(link[0], deque(maxlen=MAX_OFFERS))
            if pem is None or (len(attempts) >= MAX_OFFERS and now - attempts[0] < HANDSHAKE_SECONDS):
                return
            attempts.append(now)
            exchange = Exchange(now, device, server=True, accepted=True, farewell=farewell, local=link[0] == LOCAL,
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
    @staticmethod
    def _peer_watching(exchange):
        return bool(exchange.peer_meta and exchange.peer_meta['watching'])

    def _write(self, exchange, value):
        self._access(exchange)
        if exchange.tls.outgoing.pending > 2 * (MAX_APP + 256):
            raise ValueError('Device output is not draining')
        exchange.tls.write(value)

    def _greeting(self, link, exchange):
        removed = self.store.removals()
        if exchange.farewell:
            removed = [row for row in removed if row[0] == exchange.device]
        return dict(kind='hello', network=self.network, sender=self.me, receiver=exchange.device, name=self.name,
                    subject=self.subject, removed=removed, watching=self.watching and not exchange.farewell,
                    local=link[0] == LOCAL, epoch=self.epoch)

    def _outrun(self, exchange):
        """A greeting that was still on its way when the computer opened again: the newer run has already spoken."""
        return any(each.device == exchange.device and each.opened > exchange.opened and each.peer_meta
                   and each.peer_meta['epoch'] != exchange.peer_meta['epoch'] for each in self.exchanges.values())

    def _heard(self, exchange, value, now):
        if (not exact_fields(value, 'kind network sender receiver name subject removed watching local epoch')
                or value['network'] != self.network or value['sender'] != exchange.device or value['receiver'] != self.me
                or type(value['name']) is not str or len(value['name']) > 32
                or not (value['subject'] == '' or hex_token(value['subject'], 22)) or type(value['removed']) is not list
                or len(value['removed']) > 64 or type(value['watching']) is not bool or type(value['local']) is not bool
                or not hex_token(value['epoch'], 8)
                or (exchange.peer_meta and any(exchange.peer_meta[key] != value[key] for key in ('local', 'epoch')))):
            raise ValueError('Invalid device greeting')
        for row in value['removed']:
            if (type(row) is not list or len(row) != 2 or not hex_token(row[0])
                    or type(row[1]) not in (int, float) or not 0 <= row[1] <= LATEST_DATE):
                raise ValueError('Invalid removal')
        previous, exchange.peer_meta = exchange.peer_meta, value
        if previous == value:
            raise ValueError('Repeated device greeting')
        exchange.local |= value['local']
        # Opened again, perhaps in an older version or without an extra corpus: what it said before is over.
        if not self._outrun(exchange):
            if exchange.tls.version < 3:
                self.corpora.pop(exchange.device, None)
            elif previous is None and self.corpora.get(exchange.device, (None,))[0] != value['epoch']:
                self.corpora[exchange.device] = value['epoch'], None
        if any(device == self.me for device, _ in value['removed']):
            if exchange.granted is not None:
                self._remove(exchange.device, self.wall(), spread=False)
                return
            self._remove(exchange.device, self.wall(), spread=False, answering=exchange)
            exchange.leaving = True
            self._write(exchange, dict(kind='gone'))
            return
        if exchange.farewell:
            return
        if previous is None or value['removed'] != previous['removed']:
            links = self.store.links()
            for device, at in value['removed']:
                if (device in links and device != exchange.device and links[device].linked_at < min(at, self.wall())
                        and not self.store.applied(device, at)):
                    self._remove(device, at)
        if previous is None or any(previous[key] != value[key] for key in ('name', 'subject')):
            if self.store.heard(exchange.device, value['name'], value['subject'], self.wall()):
                self.emit(dict(event='linked', device=exchange.device, subject=value['subject'], name=plain_name(value['name'])))
                if self.meeting is not None and self.meeting.device == exchange.device:
                    self.meeting.step, self.meeting.name = 'linked', plain_name(value['name'])
        self.heard_at[exchange.device] = now

    def _talk(self, link, exchange, now):
        if exchange.leaving or exchange.quiet:
            if not self._buffered(exchange):
                self._close(link)
            return
        if now >= exchange.next_meta:
            exchange.next_meta = now + UPDATE_SECONDS
            meta = self._greeting(link, exchange)
            if meta != exchange.meta:
                self._write(exchange, meta)
                exchange.meta = meta
        for _ in range(MESSAGE_BURST + 1):
            value = exchange.tls.read()
            if value is None:
                break
            exchange.credits -= 1
            if exchange.credits < 0:
                raise ValueError('Too many device messages')
            self._message(link, exchange, value, now)
            if link not in self.exchanges or exchange.leaving or exchange.quiet:
                return
            if not exchange.farewell:
                self.heard_at[exchange.device] = now
        if exchange.peer_meta is None or exchange.farewell:
            return
        selected = self.sessions.get(exchange.device) == link
        if selected:
            self._settled(exchange)
            self._send_orders(exchange, now)
        if now >= exchange.checked:
            exchange.checked = now + 0.25
            self._publish(exchange, now)
            self._publish_corpus(exchange, now)
        if exchange.ready_at is None:
            return
        if selected and not exchange.healthy and now - exchange.ready_at >= 2 * PULSE_SECONDS:
            exchange.healthy = True
            self.failures[exchange.device] = 0
        if self.sessions.get(exchange.device) != link and exchange.peer_ready:
            self._select(exchange.device, now)
        if self.sessions.get(exchange.device) != link:
            current = self.exchanges.get(self.sessions.get(exchange.device))
            if (current and current.peer_active and exchange.peer_ready and current.retires != link
                    and self._rank(exchange) < self._rank(current)):
                self._close(link)
            return
        if exchange.dirty:
            self._present(exchange, now)
        if not selected:
            self._send_orders(exchange, now)
        if (not exchange.server and not self.watching and not self._peer_watching(exchange)
                and not self.outgoing.get(exchange.device) and not exchange.receipts and not self._buffered(exchange)):
            self.next_open[exchange.device] = now + IDLE_INTERVAL
            self.failures[exchange.device] = 0
            self._write(exchange, dict(kind='idle'))
            exchange.quiet = True

    def _message(self, link, exchange, value, now):
        if type(value) is Pulse:
            if exchange.seen_cards is None:
                raise ValueError('Pulse before state')
            self._sample(exchange, value.age_ms, now)
            if self.sessions.get(exchange.device) == link:
                self._present(exchange, now)
            return
        if type(value) is not dict:
            raise ValueError('Invalid linked message')
        kind = value.get('kind')
        if kind == 'hello':
            self._heard(exchange, value, now)
            return
        if kind == 'gone' and exact_fields(value, 'kind') and exchange.farewell and exchange.peer_meta is not None:
            self.store.told(exchange.device)
            self._close(link)
            return
        if exchange.peer_meta is None or exchange.farewell:
            raise ValueError('No linked greeting')
        if kind in ('full', 'delta', 'revoke'):
            self._snapshot(exchange, value, now)
            if self.sessions.get(exchange.device) == link:
                self._present(exchange, now)
        elif kind == 'ready' and exact_fields(value, 'kind') and not exchange.peer_ready and exchange.sent_cards is not None:
            exchange.peer_ready = True
        elif kind == 'active' and exact_fields(value, 'kind') and exchange.peer_ready and not exchange.peer_active:
            exchange.peer_active = True
            if self.sessions.get(exchange.device) == link:
                self._retire(exchange)
        elif (kind == 'idle' and exact_fields(value, 'kind') and exchange.seen_cards is not None
              and not self.watching and not self._peer_watching(exchange)):
            exchange.quiet = True
        elif kind == 'order' and exchange.seen_cards is not None:
            self._receive_orders(exchange, value, now)
        elif kind == 'corpus' and exchange.tls.version >= 3 and exact_fields(value, 'kind corpus'):
            row, epoch = corpus_row(value['corpus']), exchange.peer_meta['epoch']
            if self.corpora.get(exchange.device, (None,))[0] == epoch:  # a late word of its previous run says nothing
                self.corpora[exchange.device] = epoch, row
        elif kind == 'receipt':
            self._receipt(exchange, value)
        else:
            raise ValueError('Invalid linked message')

    def _publish(self, exchange, now):
        rights = self.store.rights(exchange.device)
        if not exchange.opencl_cards:
            rights = {card: command for card, command in rights.items() if valid_card_token(card, opencl=False)}
        before = exchange.sent_cards
        if before is not None:
            drop = sorted(before.keys() - rights.keys())
            revoke = sorted(card for card in before.keys() & rights.keys() if before[card]['command'] and not rights[card])
            if drop or revoke:
                self._write_state(exchange, dict(kind='revoke', base=exchange.sent_base, drop=drop, revoke=revoke))
                exchange.sent_base += 1
                exchange.sent_cards = {card: dict(row, command=False) if card in revoke else row
                                       for card, row in before.items() if card not in drop}
                return
        if before is not None and (self._buffered(exchange) or now < exchange.updated + UPDATE_SECONDS):
            return
        age = min(max(0, int((now - self.cards_at) * 1000)), AGE_MAX)
        if before is not None and exchange.bytes_out >= exchange.limits()[1] - MAX_APP - 4096:
            if now >= exchange.pulsed + PULSE_SECONDS:
                # The replacement will deliver new data. This circuit can still attest to its last sample.
                self._write(exchange, Pulse(min(AGE_MAX, exchange.sample_age + int((now - exchange.updated) * 1000))))
                self._lease(exchange, now)
            return
        watching = self._peer_watching(exchange)
        source = (self.cards_frame, rights, watching)
        if source == exchange.source:
            if now >= exchange.pulsed + PULSE_SECONDS:
                self._write(exchange, Pulse(age))
                self._lease(exchange, now)
            return
        exchange.source = source
        cards = {card: dict(self.cards[card], command=command, revision=self.revisions[card],
                           view=self.cards[card]['view'] if watching else None)
                 for card, command in rights.items() if card in self.cards}
        if before is None:
            self._write_state(exchange, dict(kind='full', cards=list(cards.values()), age_ms=age))
        else:
            add = {card: cards[card] for card in cards.keys() - before.keys()}
            drop = sorted(before.keys() - cards.keys())
            change = {}
            for card in cards.keys() & before.keys():
                patch = difference(before[card], cards[card], CARD_FIELDS)
                if any(patch):
                    change[card] = patch
            if add or change or drop:
                self._write_state(exchange, dict(kind='delta', base=exchange.sent_base, add=add, change=change, drop=drop, age_ms=age))
                exchange.sent_base += 1
            elif now >= exchange.pulsed + PULSE_SECONDS:
                self._write(exchange, Pulse(age))
                self._lease(exchange, now)
                return
            else:
                return
        exchange.granted = {card: row['command'] for card, row in cards.items()}
        exchange.sent_cards, exchange.updated = cards, now
        exchange.sample_age = age
        self._lease(exchange, now)

    def _publish_corpus(self, exchange, now):
        if (exchange.tls.version >= 3 and self._peer_watching(exchange) and self.corpus is not None
                and self.corpus != exchange.sent_corpus and now >= exchange.next_corpus and not self._buffered(exchange)):
            self._write(exchange, dict(kind='corpus', corpus=self.corpus))
            exchange.sent_corpus, exchange.next_corpus = self.corpus, now + CORPUS_SECONDS

    def _write_state(self, exchange, value):
        self.state_seq += 1
        self._write(exchange, dict(value, seq=self.state_seq))

    @staticmethod
    def _lease(exchange, now):
        exchange.pulsed = now
        exchange.samples_out += 1
        exchange.leases.append((exchange.samples_out, now))

    @staticmethod
    def _sample(exchange, age, now):
        if type(age) is not int or not 0 <= age <= AGE_MAX:
            raise ValueError('Invalid age')
        if exchange.state_at is not None:
            exchange.state_credit = min(SAMPLE_BURST, exchange.state_credit + (now - exchange.state_at) / UPDATE_SECONDS)
        if exchange.state_credit < 1:
            raise ValueError('Too many card updates')
        exchange.state_credit -= 1
        exchange.state_at = now
        exchange.age, exchange.stamped = age, now
        exchange.samples_in += 1
        exchange.dirty = True

    def _snapshot(self, exchange, value, now):
        kind = value['kind']
        seq = value.get('seq')
        if type(seq) is not int or not exchange.seq < seq <= LATEST_DATE:
            raise ValueError('Invalid card sequence')
        before = exchange.seen_cards
        if kind == 'full':
            if before is not None or not exact_fields(value, 'kind cards age_ms seq') or type(value['cards']) is not list:
                raise ValueError('Unexpected full state')
            cards = {}
            for row in value['cards']:
                row = card_row(row, opencl=exchange.opencl_cards)
                if row['id'] in cards or len(cards) >= MAX_CARDS:
                    raise ValueError('Invalid card list')
                cards[row['id']] = row
            self._sample(exchange, value['age_ms'], now)
            exchange.ready_at = now
            self._write(exchange, dict(kind='ready'))
        else:
            names = 'kind base drop revoke seq' if kind == 'revoke' else 'kind base add change drop age_ms seq'
            if (before is None or not exact_fields(value, names) or type(value['base']) is not int
                    or value['base'] != exchange.seen_base):
                raise ValueError('Unknown card state')
            drop = value['drop']
            if (type(drop) is not list or not all(valid_card_token(card, opencl=exchange.opencl_cards) and card in before
                                                  for card in drop)
                    or len(drop) != len(set(drop))):
                raise ValueError('Invalid card removal')
            cards = {card: row for card, row in before.items() if card not in drop}
            if kind == 'revoke':
                revoke = value['revoke']
                if (type(revoke) is not list or not all(valid_card_token(card, opencl=exchange.opencl_cards)
                                                        and card in cards and cards[card]['command'] for card in revoke)
                        or len(revoke) != len(set(revoke))
                        or not (drop or revoke)):
                    raise ValueError('Invalid card revocation')
                for card in revoke:
                    cards[card] = dict(cards[card], command=False)
                exchange.dirty = True
            else:
                add, change = value['add'], value['change']
                if (type(add) is not dict or type(change) is not dict or before.keys() & add.keys()
                        or not cards.keys() >= change.keys() or not (add or change or drop)
                        or len(cards) + len(add) > MAX_CARDS):
                    raise ValueError('Invalid card changes')
                for card, row in add.items():
                    cards[card] = card_row(row, opencl=exchange.opencl_cards)
                    if cards[card]['id'] != card:
                        raise ValueError('Invalid added card')
                for card, patch in change.items():
                    cards[card] = card_row(patched(cards[card], patch, CARD_FIELDS), opencl=exchange.opencl_cards)
                    if cards[card]['id'] != card:
                        raise ValueError('Invalid changed card')
                parse_canonical(canonical(list(cards.values())), MAX_DOCUMENT)
                self._sample(exchange, value['age_ms'], now)
            exchange.seen_base += 1
        exchange.seen_cards, exchange.seq = cards, seq

    def _select(self, device, now, *, force=False):
        if self.off():
            return False
        current = self.sessions.get(device)
        old = self.exchanges.get(current)
        candidates = []
        for link, exchange in self.exchanges.items():
            if (exchange.device != device or exchange.ready_at is None or not exchange.peer_ready or exchange.leaving
                    or self._expired(exchange, now)):
                continue
            try:
                self._access(exchange)
            except ValueError:
                continue
            if current is None and not force and not exchange.local and now - exchange.ready_at < ROUTE_WAIT:
                continue
            rank = self._rank(exchange)
            replaces = current is not None and exchange.replaces == current
            if old and link != current and not replaces:
                old_rank = self._rank(old)
                remote_switch = (rank == old_rank and exchange.peer_active and exchange.server and old.server
                                 and exchange.opened >= old.opened)
                if rank <= old_rank and not remote_switch:
                    continue
                replaces = remote_switch
            candidates.append((*rank, replaces, link, exchange))
        if not candidates:
            return False
        _, _, _, link, exchange = max(candidates)
        if current == link:
            return True
        if not exchange.active_sent:
            self._write(exchange, dict(kind='active'))
            exchange.active_sent = True
        self.sessions[device] = link
        self.home_relay[device] = link[0]
        self.next_open[device] = now if self.watching or self._peer_watching(exchange) else now + IDLE_INTERVAL
        self._present(exchange, now)
        exchange.retires = current
        if exchange.peer_active:
            self._retire(exchange)
        if not exchange.server:
            for other, each in tuple(self.exchanges.items()):
                if other != link and each.device == device and not each.server and each.replaces == exchange.replaces:
                    self._close(other)
        return True

    def _rank(self, exchange):
        return exchange.local, exchange.server == (self.me > exchange.device)

    def _retire(self, exchange):
        # READY confirms decoding. ACTIVE confirms the peer switched its displayed state.
        if exchange.retires is not None:
            current, exchange.retires = exchange.retires, None
            self._close(current)

    def _present(self, exchange, now):
        exchange.dirty = False
        device, epoch = exchange.device, exchange.peer_meta['epoch']
        previous_epoch, previous_seq = self.presented.get(device, (None, 0))
        if epoch == previous_epoch and exchange.seq < previous_seq and self.remote.get(device) != exchange.seen_cards:
            return
        self.presented[device] = epoch, max(exchange.seq, previous_seq) if epoch == previous_epoch else exchange.seq
        self.remote[device] = exchange.seen_cards
        age = min(AGE_MAX, exchange.age + int((now - exchange.stamped) * 1000))
        self.emit(dict(event='cards', device=exchange.device, name=plain_name(exchange.peer_meta['name']),
                       age_ms=age, cards=[exchange.seen_cards[card] for card in sorted(exchange.seen_cards)]))

    def _send_orders(self, exchange, now):
        awaiting = self.outgoing.get(exchange.device, {})
        if exchange.tls.version < RECOVER_VERSION:
            for identity in [each for each, row in awaiting.items() if row['order']['action'] == 'recover']:
                self.emit(dict(event='receipt', id=awaiting.pop(identity)['local'], state='refused',
                               reason='Update Horizon on that computer first.'))
        orders = [row['order'] for identity, row in awaiting.items() if identity not in exchange.asks
                  and now - row['since'] < SILENCE_SECONDS
                  and valid_card_token(row['order']['card'], opencl=exchange.opencl_cards)][:4]  # later, the view that was clicked is grey
        if not orders:
            return
        self._write(exchange, dict(kind='order', lease=exchange.samples_in, orders=orders))
        for order in orders:
            identity = order['id']
            exchange.asks.add(identity)
            awaiting[identity]['sent'] = True

    @staticmethod
    def _check_order(order, *, opencl=True, recover=True):
        if (not exact_fields(order, 'id card action revision') or not hex_token(order['id'], 16)
                or not valid_card_token(order['card'], opencl=opencl)
                or order['action'] not in ACTIONS or order['action'] == 'recover' and not recover
                or not hex_token(order['revision'], 8)):
            raise ValueError('Invalid order')

    def _receive_orders(self, exchange, value, now):
        if (not exact_fields(value, 'kind lease orders') or type(value['lease']) is not int or value['lease'] < 1
                or type(value['orders']) is not list or not 1 <= len(value['orders']) <= 4):
            raise ValueError('Invalid orders')
        for order in value['orders']:
            self._check_order(order, opencl=exchange.opencl_cards, recover=exchange.tls.version >= RECOVER_VERSION)
        fresh = any(lease == value['lease'] and now - since < SILENCE_SECONDS for lease, since in exchange.leases)
        receipts = []
        for order in value['orders']:
            self._access(exchange)
            if fresh and len(exchange.receipts) < MAX_PENDING and len(self.settling) < MAX_PEERS * MAX_PENDING:
                receipt = self._obey(exchange.device, order)
            else:
                receipt = dict(id=order['id'], state='refused', reason='This order waited too long or too many are waiting.')
            if receipt['state'] == 'asked':
                exchange.receipts[receipt['id']] = order['card']
            receipts.append(receipt)
        self._write(exchange, dict(kind='receipt', rows=receipts))

    def _obey(self, device, order):
        """Every check, then the journal, then Horizon."""
        self._check_order(order)
        identity, card, action = order['id'], order['card'], order['action']

        def refused(reason):
            return dict(id=identity, state='refused', reason=reason)
        if self.off():
            return refused('Remote access is off on that computer.')
        linked = self.store.links().get(device)
        if linked is None or self.store.rights(device).get(card) is not True:
            return refused('That computer does not allow it.')
        known = self.store.order(identity)
        if known is not None:
            if (known['device'], known['card'], known['action']) != (device, card, action):
                return refused('This order number belongs to another order.')
            return dict(id=identity, state=known['state'], reason=known['reason'])
        if card not in self.cards:
            return refused('This card is not there any more.')
        if action != 'stop' and self.elapsed() - self.cards_at > HORIZON_SECONDS:
            return refused('Horizon does not answer on that computer right now.')
        if order['revision'] != self.revisions[card]:
            return refused('The card changed meanwhile. Look at it, then ask again.')
        try:
            if not self.store.open_order(identity, device, card, action, self.wall()):
                return refused('This order number was already used.')
        except sqlite3.Error:
            return refused('That computer cannot write its journal.')
        current = self.store.links().get(device)
        if (self.off() or current is None or current.linked_at != linked.linked_at
                or self.store.rights(device).get(card) is not True):
            reason = 'That computer does not allow it any more.'
            self.store.settle_order(identity, 'refused', reason)
            return refused(reason)
        self.settling[identity] = self.elapsed()
        self.emit(dict(event='order', id=identity, card=card, action=action, name=linked.name,
                       at_ms=int(self.wall() * 1000)))
        return dict(id=identity, state='asked', reason='')

    def _settled(self, exchange):
        rows = []
        if not exchange.receipts:
            return
        rights = self.store.rights(exchange.device)
        for identity, card in tuple(exchange.receipts.items()):
            if identity in self.settling and rights.get(card) is True:
                continue
            del exchange.receipts[identity]
            known = self.store.order(identity) if rights.get(card) is True else None
            rows.append(dict(id=identity, state=known['state'] if known else 'unknown', reason=known['reason'] if known else ''))
        for offset in range(0, len(rows), 4):
            self._write(exchange, dict(kind='receipt', rows=rows[offset:offset + 4]))

    def _receipt(self, exchange, value):
        if not exact_fields(value, 'kind rows') or type(value['rows']) is not list or not 1 <= len(value['rows']) <= 4:
            raise ValueError('Invalid receipts')
        for receipt in value['rows']:
            if (not exact_fields(receipt, 'id state reason') or not hex_token(receipt['id'], 16)
                    or receipt['state'] not in STATES or type(receipt['reason']) is not str or len(receipt['reason']) > 200):
                raise ValueError('Invalid receipt')
        awaiting = self.outgoing.get(exchange.device, {})
        for receipt in value['rows']:
            identity = receipt['id']
            if receipt['state'] == 'asked':
                continue
            exchange.asks.discard(identity)
            order = awaiting.pop(identity, None)
            if order is not None:
                self.emit(dict(event='receipt', id=order['local'], state=receipt['state'], reason=plain_text(receipt['reason'], 200)))

    # ---- What Horizon shows ------------------------------------------------------------------------------------------
    def report(self):
        now = self.elapsed()
        mine = [dict(id=card, name=row['name']) for card, row in self.cards.items()]
        computers = [dict(id=self.me, name=self.name, here=True, subject=self.subject, online=True, seen=0, corpus=self.corpus,
                          cards=[row['name'] for row in mine], allowed=[], asked=None)]
        for each in self.store.links().values():
            if not each.confirmed:
                continue
            rights, shown = self.store.rights(each.device), self.remote.get(each.device, {})
            elapsed = now - self.heard_at.get(each.device, -ONLINE_SECONDS)
            seen = max(each.seen, self.wall() - elapsed) if each.device in self.heard_at else each.seen
            computers.append(dict(id=each.device, name=each.name, here=False, subject=each.subject, seen=int(seen),
                                  asked=self.store.last_order(each.device),
                                  online=elapsed < ONLINE_SECONDS, corpus=self.corpora.get(each.device, (None, None))[1],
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

    def fast(self):
        return (any(self.outgoing.values()) or bool(self.settling)
                or any(each.ready_at is None or not each.peer_ready for each in self.exchanges.values())
                or bool(self.meeting and self.meeting.step == 'code' and self.meeting.typed))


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
    peers, next_peers, next_tick, next_poll = (), 0, 0, 0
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
                    next_peers = now + 2  # first: an answer that cannot be read never stops the clock of the service
                    # Those this node chose come first: a crowd that connects to it does not become its only relays.
                    peers = tuple(row['id'] for row in sorted(rpc.call('getpeerinfo'), key=lambda each: bool(each.get('inbound')))
                                  if type(row.get('id')) is int and int(row.get('services', '0'), 16) & SERVICE_BIT)
                if busy or now >= next_tick:
                    service.tick(peers)
                    next_tick = now + (0.05 if service.fast() else 0.1 if service.active() else 0.25)
                if now >= next_poll:
                    next_poll = now + (0.02 if service.fast() else 0.1 if service.active() else 0.15)
                    for row in rpc.call('pgndevicepoll'):
                        service.receive(row['peer'], bytes.fromhex(row['frame']))
                        service.turn()
            except (CoreRpcUnavailable, CoreRpcError, OSError) as error:
                if isinstance(error, CoreRpcError) and error.code == -32601:
                    raise SystemExit(2)  # an older node: nothing remote exists there
                next_peers = 0
                service.register_due = 0
                time.sleep(1)
            except (sqlite3.Error, ValueError) as error:  # a disk that is full or slow, a value nobody foresaw: the service stays
                emit(dict(event='problem', text=str(error)[:200]))
                time.sleep(1)
            time.sleep(0.02 if service.fast() else 0.1 if service.active() else 0.15)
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
