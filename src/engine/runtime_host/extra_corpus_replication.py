"""Copy verified centiles between opted-in nodes using the dedicated Corpus lane."""

from collections import OrderedDict, deque
from dataclasses import dataclass
from itertools import chain, islice
import secrets
import struct
from time import monotonic, time

from extra_corpus_verification import read_reference, verify_centile
from extra_corpus_wire import (
    MAX_GAPS, MINER_SERVICE, NODE_SERVICE, PAGE, PART, chunks, decode, encode,
    encode_report, mask, parse_indices, parse_mask, parse_pairs, parse_report,
    parse_token, peer_roles, report_key,
)


ALL = frozenset(range(100))
WHOLE = (1 << 100) - 1  # the mask of a list whose hundred parts are all there
TIMEOUT = 15
SHOWN = 5  # seconds during which a list just received still counts as being sent
PAIR_BYTES = 24


@dataclass
class Request:
    report: object
    token: int
    missing: set
    expires: float
    receiving: bool = False


class Fragment:
    def __init__(self, total, expires):
        self.payload = bytearray(total * PAIR_BYTES)
        self.total = total
        self.expires = expires
        self.parts = set()

    def add(self, offset, pairs):
        if offset in self.parts:
            return None
        self.parts.add(offset)
        for index, (position, size) in enumerate(pairs, offset):
            begin = index * PAIR_BYTES
            self.payload[begin:begin + 16] = position.to_bytes(16, 'big')
            struct.pack_into('>Q', self.payload, begin + 16, size)
        if len(self.parts) * PART < self.total:
            return None
        return tuple((int.from_bytes(self.payload[begin:begin + 16], 'big'),
                      struct.unpack_from('>Q', self.payload, begin + 16)[0])
                     for begin in range(0, len(self.payload), PAIR_BYTES))


class Replication:
    def __init__(self, rpc, genesis, *, clock=monotonic, reference=read_reference,
                 verify=verify_centile, peers=peer_roles, miner=None):
        self.rpc, self.genesis, self.clock = rpc, genesis, clock
        self.read_reference, self.verify, self.get_roles = reference, verify, peers
        self.miner, self.miner_push, self.next_push = miner, None, 0
        self.inventory = None
        self.available = True
        self.roles, self.joined, self.have, self.cursor = {}, {}, {}, {}
        self.pages = {}
        self.complete = set()  # the nodes that have told their whole inventory once
        self.round = secrets.randbits(62) + 1
        self.local, self.references, self.tried = {}, OrderedDict(), {}
        self.pending, self.replies, self.fragments = {}, {}, {}
        self.reply_tokens = {}
        self.early = deque(maxlen=32)
        self.queue = deque()
        self.announce = deque()
        self.announce_at = {}
        self.urgent = {}
        self.changed = set()
        self.received = {}
        self.names, self.moved, self.serial = {}, deque(maxlen=16), 0
        self.retry_after = {}
        self.next_peers = self.next_branch = 0
        self.next_advertisement = 0
        self.branch_ok = False
        self.receive_checkpoint = None

    def bind(self, inventory, store):
        if self.inventory is not None and not self.inventory.is_current(self.rpc):
            self.references.clear()
            self.pending.clear()
            self.fragments.clear()
            self.replies.clear()
            self.tried.clear()
        self.inventory = inventory
        self.reports_by_key = {}
        for identity in inventory.reports:
            if identity.genesis != self.genesis:
                raise ValueError('Corpus inventory changes the genesis')
            key = report_key(identity)
            # The A2 hash binds the owner. Resolve it from the validated chain.
            self.reports_by_key[key] = identity if key not in self.reports_by_key else None
        self.local = store.durable_inventory()
        self.queue = deque(inventory.reports)
        self.advertised = list(self.local)
        self.listed = set(self.advertised)
        self.cursor.clear()
        self.urgent.clear()
        self.round += 1
        self.announce_at.clear()
        self.tried = {identity: attempts for identity, attempts in self.tried.items()
                      if identity in inventory.reports and self.local.get(identity) != ALL}
        self.changed.update(identity for offers in self.have.values() for identity in offers
                            if identity in inventory.reports)
        self.next_branch = 0

    def _peer_refresh(self, now):
        if self.next_peers > now:
            return
        self.next_peers = now + 3
        roles = self.get_roles(self.rpc, self.names)
        gone = {peer for peer, role in self.roles.items() if roles.get(peer) != role}
        for peer in gone:
            request = self.pending.pop(peer, None)
            if request:
                self.changed.add(request.report)
            self.replies.pop(peer, None)
            self.reply_tokens.pop(peer, None)
            self.changed.update(self.have.pop(peer, ()))
            self.pages.pop(peer, None)
            self.complete.discard(peer)
            self.joined.pop(peer, None)
            self.cursor.pop(peer, None)
            self.announce_at.pop(peer, None)
            self.urgent.pop(peer, None)
        for key in list(self.retry_after):
            if key[0] in gone:
                del self.retry_after[key]
        for attempts in self.tried.values():
            for peer in gone:
                attempts.pop(peer, None)
        for peer in (roles.keys() - self.roles.keys()) | (gone & roles.keys()):
            self.joined[peer] = now
        self.roles = roles
        self.announce = deque(peer for peer, role in roles.items() if role == NODE_SERVICE)

    def _verifier(self, identity, index, gaps):
        if identity not in self.references:
            reference = self.read_reference(self.rpc, self.inventory.reports[identity])
            if reference is None:
                return None
            self.references[identity] = reference
            if len(self.references) > 256:
                self.references.popitem(last=False)
        self.references.move_to_end(identity)
        return self.verify(self.references[identity], index, gaps)

    def committed(self, identity, index, *, announce=True):
        self.local[identity] = self.local.get(identity, frozenset()) | {index}
        if identity not in self.listed:
            self.listed.add(identity)
            self.advertised.append(identity)
        self.changed.add(identity)
        if announce:
            for peer, role in self.roles.items():
                if role == NODE_SERVICE:
                    self.urgent.setdefault(peer, {})[identity] = None

    def _record(self, store, peer, identity, rows, request, now):
        for index, gaps in rows:
            if request is not None and index not in request.missing:
                continue
            if index not in self.local.get(identity, ()):
                if self.receive_checkpoint is not None:
                    self.receive_checkpoint()
                result = store.write_received_centile(identity, index, gaps, self._verifier)
                if result in ('invalid', 'conflict'):
                    # Exhaust this source for this report immediately.
                    self.tried.setdefault(identity, {})[peer] = 2
                    self.pending.pop(peer, None)
                    self.changed.add(identity)
                    return
                if result == 'unavailable':
                    continue
                self.committed(identity, index, announce=False)
                self.received.setdefault(identity, set()).add(index)
                if self.local[identity] == ALL:
                    self._move(peer, identity, now)
            if request is not None:
                request.missing.discard(index)
                request.expires = now + TIMEOUT
                request.receiving = True
                self.changed.add(identity)
        if request is not None and not request.missing:
            self.pending.pop(peer, None)

    def _fragment(self, message, peer, identity, request, now):
        item = message['f']
        if type(item) is not list or len(item) != 4:
            raise ValueError('Invalid corpus fragment')
        index, offset, total, raw = item
        parse_indices([index])
        if (type(total) is not int or not PART < total <= MAX_GAPS or type(offset) is not int
                or not 0 <= offset < total or offset % PART):
            raise ValueError('Invalid corpus fragment bounds')
        if ((request is not None and index not in request.missing)
                or index in self.local.get(identity, ())):
            return ()
        pairs = parse_pairs(raw)
        if len(pairs) != min(PART, total - offset):
            raise ValueError('Invalid corpus fragment size')
        key = peer, identity, message.get('q'), index
        existing = self.fragments.get(key)
        if existing is None:
            if len(self.fragments) >= 2:
                return ()
            existing = self.fragments[key] = Fragment(total, now + TIMEOUT)
            self.changed.add(identity)
        if existing.total != total:
            del self.fragments[key]
            raise ValueError('Inconsistent corpus fragment')
        if offset not in existing.parts:
            existing.expires = now + TIMEOUT
            if request is not None:
                request.expires = now + TIMEOUT
        gaps = existing.add(offset, pairs)
        if gaps is None:
            return ()
        del self.fragments[key]
        return ((index, gaps),)

    def _serve(self, peer, identity, indices, token):
        if peer not in self.replies and len(self.replies) >= 8:
            return
        recent = self.reply_tokens.setdefault(peer, deque(maxlen=32))
        if token in recent:
            return
        # A requester has one exchange per peer. Its new token also closes the
        # preceding response, whose final frame may already have reached it.
        recent.append(token)
        local = self.local.get(identity, ())
        # Build at most one frame per tick. The store is opened afresh for each tick.
        retained = sorted(set(indices) - set(local))
        miner_frames = self.miner.reply(identity, retained, token) if retained and self.miner else iter(())
        self.replies[peer] = (identity, token, deque(index for index in indices if index in local),
                              None, None, miner_frames)

    def _receive(self, store, peer, raw, now, *, early=False):
        message = decode(raw)
        kind = message['t']
        role = self.roles.get(peer)
        if kind in ('have', 'offer'):
            rows = message.get('v')
            if role != NODE_SERVICE or type(rows) is not list or len(rows) > PAGE:
                return
            if kind == 'have':
                epoch, index, pages = (message.get(name) for name in ('e', 'p', 'n'))
                parse_token(epoch)
                if type(index) is not int or type(pages) is not int or not 1 <= pages <= 32768 or not 0 <= index < pages:
                    raise ValueError('Invalid corpus inventory page')
                old_epoch, old_total, seen = self.pages.get(peer, (0, 0, set()))
                if epoch != old_epoch:
                    seen = set()
                elif pages != old_total:
                    raise ValueError('Inconsistent corpus inventory page count')
            advertised = self.have.setdefault(peer, {})
            for row in rows:
                if type(row) is not list or len(row) != 2:
                    raise ValueError('Invalid corpus inventory row')
                identity = self.reports_by_key.get(parse_report(row[0]))
                if identity is not None:
                    value = parse_mask(row[1])
                    if advertised.get(identity) != value:
                        advertised[identity] = value
                        self.changed.add(identity)
            if kind == 'have':
                seen.add(index)
                self.pages[peer] = (epoch, pages, seen)
                if len(seen) == pages:
                    self.complete.add(peer)
            return
        if kind not in ('ask', 'data', 'push') or (role is None and not early):
            return
        key = parse_report(message.get('r'))
        identity = self.reports_by_key.get(key)
        if identity is None:
            if kind == 'push' and not early:
                self.early.append((peer, key, raw, now + 900))
            return
        if kind == 'ask':
            if role == NODE_SERVICE:
                self._serve(peer, identity, parse_indices(message.get('i')), parse_token(message.get('q')))
            return
        request = None
        if kind == 'data':
            request = self.pending.get(peer)
            token = parse_token(message.get('q'))
            if request is None or request.report != identity or request.token != token:
                return
        elif self.tried.get(identity, {}).get(peer) == 2:
            return
        if 'f' in message:
            rows = self._fragment(message, peer, identity, request, now)
        else:
            raw_rows = message.get('v')
            if type(raw_rows) is not list or len(raw_rows) > 100:
                raise ValueError('Invalid corpus centile rows')
            rows = []
            for row in raw_rows:
                if type(row) is not list or len(row) != 2:
                    raise ValueError('Invalid corpus centile row')
                parse_indices([row[0]])
                rows.append((row[0], parse_pairs(row[1])))
        self._record(store, peer, identity, rows, request, now)

    def _send(self, peer, frame):
        return self.rpc.call('pgncorpussend', [peer, frame]) is True

    def _reply(self, store):
        if not self.replies:
            return
        peer = next(iter(self.replies))
        identity, token, indices, frames, current, miner_frames = self.replies.pop(peer)
        if identity not in self.inventory.reports:
            return
        if current is None:
            current = next(frames, None) if frames is not None else None
        if current is None and indices:
            rows = []
            for _ in range(min(25, len(indices))):
                index = indices.popleft()
                gaps = store.read_verified_centile(identity, index, self._verifier)
                if gaps is not None:
                    rows.append((index, gaps))
            frames = chunks('data', identity, rows, token)
            current = next(frames, None)
        if current is None and not indices:
            current = next(miner_frames, None)
            if current is None:
                if frames is not None:
                    self._move(peer, identity, self.clock(), outgoing=True)
                return
        self.replies[peer] = (identity, token, indices, frames, current, miner_frames)
        if current is not None and self._send(peer, current):
            self.replies[peer] = (identity, token, indices, frames, None, miner_frames)

    def _push(self, now):
        if self.miner is None or now < self.next_push:
            return
        peers = sorted(peer for peer, role in self.roles.items() if role == NODE_SERVICE)
        if not peers:
            self.miner_push = None
            return
        self.next_push = now + .25
        if self.miner_push is None:
            report = self.miner.next_push()
            if report is None:
                return
            self.miner_push = (peers[0], self.miner.frames('push', report), None)
        peer, frames, frame = self.miner_push
        if frame is None:
            frame = next(frames, None)
        if frame is None:
            self.miner_push = None
        elif peer not in self.roles:
            # The retained source remains available for a later request.
            self.miner_push = None
        else:
            self.miner_push = (peer, frames, None if self._send(peer, frame) else frame)

    def _advertise(self, now):
        if not self.announce or now < self.next_advertisement:
            return
        peer = self.announce[0]
        self.announce.rotate(-1)
        if now < self.announce_at.get(peer, 0):
            return
        index, epoch, count = self.cursor.get(peer, (0, self.round, len(self.advertised)))
        offset = index * PAGE
        reports = self.advertised[offset:min(offset + PAGE, count)]
        rows = [[encode_report(report), mask(self.local[report])] for report in reports]
        pages = max(1, (count + PAGE - 1) // PAGE)
        frame = encode(dict(t='have', v=rows, e=epoch, p=index, n=pages))
        if self._send(peer, frame):
            self.next_advertisement = now + .25
            if index + 1 == pages:
                self.announce_at[peer] = now + 60
                self.round += 1
                self.cursor.pop(peer, None)
            else:
                self.cursor[peer] = (index + 1, epoch, count)

    def _offer(self):
        if not self.urgent:
            return
        peer = next(iter(self.urgent))
        offers = self.urgent[peer]
        identities = list(islice(offers, PAGE))
        rows = [[encode_report(identity), mask(self.local[identity])] for identity in identities]
        if self._send(peer, encode(dict(t='offer', v=rows))):
            for identity in identities:
                del offers[identity]
        self.urgent.pop(peer)
        if offers:
            self.urgent[peer] = offers

    def _known(self, peer, now):
        # A node tells its whole inventory again every minute, over minutes when it keeps thousands of lists. What it
        # told before still holds, and a new list comes as an offer: only its first telling is waited for, and not for
        # long. Waiting for each one left the card of Recovery without work (the 3090 of Wizz, 1 Jan 2027).
        return peer in self.complete or now - self.joined[peer] >= TIMEOUT

    def _move(self, peer, identity, now, *, outgoing=False):
        # Greater than any serial of an earlier run: the page never takes a new list for one it has already shown.
        self.serial = max(self.serial + 1, int(time() * 1000))
        self.moved.append((self.serial, peer, identity, outgoing, now))

    def nodes(self):
        """The other nodes that keep the extra corpus: their whole lists, and what they have just sent."""
        now, rows = self.clock(), []
        for peer, role in sorted(self.roles.items()):
            if role != NODE_SERVICE:
                continue
            told = peer in self.complete
            offers = self.have.get(peer, {})
            request = self.pending.get(peer)
            sending = {identity for _, sender, identity, outgoing, at in self.moved
                       if sender == peer and not outgoing and now - at < SHOWN}
            if request is not None and request.receiving:
                sending.add(request.report)
            rows.append(dict(id=str(peer), name=self.names.get(peer, ''),
                             lists=sum(value == WHOLE for value in offers.values()) if told else None,
                             incoming=dict(lists=len(sending), bytes=None) if sending else None))
        return rows

    def transfers(self):
        return [dict(serial=serial, peer=str(peer), ticket=identity, outgoing=outgoing)
                for serial, peer, identity, outgoing, _ in self.moved if peer in self.roles]

    def source(self, identity, *, discovery=False):
        if not self.available or self.inventory is None:
            return None, set()
        now = self.clock()
        missing = ALL - self.local.get(identity, frozenset())
        attempts = self.tried.get(identity, {})
        offered = 0
        searching = False
        for peer, role in self.roles.items():
            if attempts.get(peer, 0) >= 2:
                continue
            if role == NODE_SERVICE:
                offered |= self.have.get(peer, {}).get(identity, 0)
                searching |= not self._known(peer, now)
            elif role == MINER_SERVICE:
                searching = True
        waiting = {index for index in missing if offered & (1 << index)}
        requests = [request for request in self.pending.values()
                    if request.report == identity and request.expires > now]
        requested = set().union(*(request.missing for request in requests))
        receiving = {index for (peer, report, _, index), fragment in self.fragments.items()
                     if peer in self.roles and report == identity and fragment.expires > now
                     and attempts.get(peer, 0) < 2}
        state = None
        if receiving or any(request.receiving for request in requests):
            state = 'receiving'
        elif requested:
            state = 'requested'
        elif waiting or (discovery and searching and missing):
            state = 'available'
        reserved = missing if discovery and searching else (waiting | requested | receiving) & missing
        return state, reserved

    def _ask(self, now, preferred):
        if len(self.pending) >= 8 or not (self.roles.keys() - self.pending.keys()):
            return
        busy = {request.report for request in self.pending.values()}
        def rotating():
            for _ in range(min(64, len(self.queue))):
                identity = self.queue.popleft()
                if self.local.get(identity) != ALL:
                    self.queue.append(identity)
                if identity != preferred:
                    yield identity

        for identity in chain((preferred,) if preferred is not None else (), rotating()):
            missing = ALL - self.local.get(identity, frozenset())
            if not missing:
                continue
            if identity in busy:
                continue
            attempts = self.tried.get(identity, {})
            nodes = [peer for peer, role in self.roles.items()
                     if role == NODE_SERVICE and attempts.get(peer, 0) < 2]
            candidates = []
            for peer in nodes:
                available = self.have.get(peer, {}).get(identity, 0)
                indices = {index for index in missing if available & (1 << index)} if available else set()
                if indices:
                    candidates.append((peer, indices))
            if not candidates and all(self._known(peer, now) for peer in nodes):
                candidates = [(peer, missing) for peer, role in self.roles.items()
                              if role == MINER_SERVICE and attempts.get(peer, 0) < 2]
            # Try a different source before repeating a lossy one.
            candidates.sort(key=lambda candidate: attempts.get(candidate[0], 0))
            for peer, indices in candidates:
                if peer in self.pending:
                    continue
                token = secrets.randbits(62) + 1
                frame = encode(dict(t='ask', r=encode_report(identity), i=sorted(indices), q=token))
                if self._send(peer, frame):
                    self.retry_after.pop((peer, identity), None)
                    self.tried.setdefault(identity, {})[peer] = attempts.get(peer, 0) + 1
                    self.pending[peer] = Request(identity, token, set(indices), now + TIMEOUT)
                    self.changed.add(identity)
                    return
                if identity == preferred:
                    expires = self.retry_after.setdefault((peer, identity), now + TIMEOUT)
                    if now >= expires:
                        del self.retry_after[(peer, identity)]
                        self.tried.setdefault(identity, {})[peer] = 2
                        self.changed.add(identity)
                # A full native lane must yield to receives and the next tick.
                return

    def step(self, store, *, preferred=None):
        if self.inventory is None:
            return
        now = self.clock()
        self._peer_refresh(now)
        if not self.roles:
            return
        if now >= self.next_branch:
            self.branch_ok = self.inventory.is_current(self.rpc)
            self.next_branch = now + 1
        if not self.branch_ok:
            self.changed.update(request.report for request in self.pending.values())
            self.pending.clear()
            self.replies.clear()
            return
        for peer, request in list(self.pending.items()):
            if request.expires <= now:
                del self.pending[peer]
                self.changed.add(request.report)
        for key, entry in list(self.fragments.items()):
            if entry.expires <= now or (key[2] is not None and key[0] not in self.roles):
                del self.fragments[key]
                self.changed.add(key[1])
        self._offer()
        for _ in range(len(self.early)):
            peer, key, raw, expires = self.early.popleft()
            if expires <= now:
                continue
            if self.reports_by_key.get(key) is None:
                self.early.append((peer, key, raw, expires))
                continue
            try:
                self._receive(store, peer, raw, now, early=True)
            except (ValueError, RecursionError):
                pass
            break
        for _ in range(2):
            envelope = self.rpc.call('pgncorpuspoll', [])
            if not isinstance(envelope, dict) or type(envelope.get('peer')) is not int:
                break
            try:
                self._receive(store, envelope['peer'], envelope.get('payload'), now)
            except (ValueError, RecursionError):
                pass
        self._reply(store)
        self._ask(now, preferred)
        self._advertise(now)
        self._push(now)
