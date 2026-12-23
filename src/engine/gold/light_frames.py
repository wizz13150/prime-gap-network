"""Light Miners over the network's own peer links: the frames, and the full node that answers them.

Issuer-free chain, tasks 81 and 82: no fixed address, no gateway and no relay in between. A Light Miner
finds full nodes the way nodes find each other, connects to one on its ordinary P2P port, and asks it
the same questions it used to ask over HTTPS. They travel in Core's Work messages, which carry 64 KB at
most, so one question or one answer may take several messages:

  call   {"call", "route", "part", "parts", "data"}   one part of a question; the last part gets the answer
         {"schema", "status", "parts", "data"}        the first part of the answer
         {"schema", "received"}                       more parts of the question are awaited
  more   {"call", "reply"}                            another part of the answer -> {"schema", "data"}

"data" is the JSON text, deflated, in base64. A node that does not know the route, or serves no Light
Miner, answers "capability_unavailable": the Light Miner asks another node.

What a stranger reaches is decided by loopback_http.LIGHT_MINER_ROUTES, never by the caller. Strangers have their
own few request slots, places and memory: they never take those of the node's own miner or of its neighbours.
"""

from base64 import b64decode, b64encode
from binascii import Error as Base64Error
from concurrent.futures import ThreadPoolExecutor
import json
import logging
import re
from threading import BoundedSemaphore, Lock
from time import monotonic
import zlib

from loopback_http import (GET_OPERATIONS, LIGHT_MINER_ROUTES, POST_OPERATIONS, ROUTES, _distinct_object,
                           _reject_constant, body_limit, json_too_deep, work_operation_result)


LIGHT_ROUTE = "/v1/light"
STATUS_NEXT = "/v1/status-next"
SCHEMA = "PGN_LIGHT_PEER_V1"
CHUNK = 45_000                       # deflated bytes per message: 60,000 characters of base64
MAX_ANSWER_BYTES = 8 * 1024 * 1024   # JSON text of one answer
MAX_PARTS = 64                       # of one question or one answer, deflated (2.9 MB)
# Core shares its inbound Work places between all peers (work_transport.h: 96). Light Miners never hold them all: 32
# stay free for full nodes. Each has its own exchanges in Core, and as many slots here: a question that Core took is
# never turned away because other Light Miners ask at the same new block.
MAX_LIGHT_PEERS = 64
# How many of them this machine really takes is measured, never guessed (Alex, 23 Dec 2026): twelve always, then more
# as long as no question of the last ten minutes waited two seconds for its turn. A slow node keeps the Light
# Miners it has and sends the new ones to another node.
SURE_PLACES = 12
SLOW_SECONDS = 2.0
SLOW_MEMORY = 600.0
LIGHT_WORKERS = 4
CALLS_PER_PEER = 4                   # unfinished questions or answers kept for one Light Miner (Core MAX_PER_PEER)
LIGHT_SLOTS = MAX_LIGHT_PEERS * CALLS_PER_PEER
CALL_SECONDS = 30.0
GIVEN_UP_SECONDS = 10.0              # a Light Miner asks its other node after 11 s: nothing is done for it any more
HELD_BYTES = 16 * 1024 * 1024        # all unfinished questions and answers together
QUIET_SECONDS = 60.0                 # a Light Miner that asks nothing for this long gives up its place
SPARE_PLACE_SECONDS = 60.0           # a spare node's place is safe this long from a newcomer that only looks around
_PREFIX = re.compile(r'\{"id":"[0-9a-f]{32}","route":"/v1/light","payload":')
_CALL = re.compile(r"[0-9a-f]{32}\Z")
_HOMELESS = '"route":"/v1/status-next"'  # first asked by a Light Miner that found no other place (light_peer_client.search)


def error(name):
    return {"schema": "PGN_LIGHT_ERROR_V1", "error": name}


def is_light_frame(payload):
    """True for a Light Miner's message, so the reader of Work offers gives it its own slots. Another
    spelling of the same message is an ordinary unknown route there."""
    return isinstance(payload, str) and _PREFIX.match(payload) is not None


def pack(value):
    """The deflated parts of a JSON value, at least one."""
    raw = zlib.compress(json.dumps(value, ensure_ascii=True, separators=(",", ":"), allow_nan=False).encode("ascii"), 6)
    return [raw[at:at + CHUNK] for at in range(0, len(raw), CHUNK)]


def inflate(parts, limit):
    """The JSON text of the parts; ValueError when malformed or longer than limit."""
    engine = zlib.decompressobj()
    try:
        text = engine.decompress(b"".join(parts), limit + 1)
    except zlib.error as problem:
        raise ValueError("Malformed light message") from problem
    if len(text) > limit:
        raise OverflowError("Light message too long")
    if not engine.eof or engine.unused_data:
        raise ValueError("Incomplete light message")
    return text


def read_json(text):
    if json_too_deep(text):
        raise ValueError("JSON nested too deep")
    return json.loads(text.decode("utf-8"), object_pairs_hook=_distinct_object, parse_constant=_reject_constant)


def to_text(part):
    return b64encode(part).decode("ascii")


def to_bytes(text):
    if type(text) is not str or not 0 < len(text) <= 4 * ((CHUNK + 2) // 3):
        raise ValueError("Malformed light message part")
    try:
        return b64decode(text, validate=True)
    except Base64Error as problem:
        raise ValueError("Malformed light message part") from problem


def _count(value, limit):
    return type(value) is int and 0 <= value < limit


class _Held:
    __slots__ = ("route", "parts", "total", "answer", "size", "until")

    def __init__(self, route, total, until):
        self.route, self.parts, self.total, self.until = route, [], total, until
        self.answer, self.size = None, 0


class OwnerLimit:
    """The most Light Miners the owner of this computer accepts, chosen in Horizon (Network window) and read again while
    the node runs. None without a choice, or when the file cannot be read: the measured places alone decide."""
    NAME, SCHEMA, READ_SECONDS = "light-miners.json", "PGN_LIGHT_MINERS_V1", 5.0

    def __init__(self, folder, *, clock=monotonic):
        self.path, self.clock, self._value, self._until = folder / self.NAME, clock, None, float("-inf")

    def __call__(self):
        now = self.clock()
        if now >= self._until:
            self._until = now + self.READ_SECONDS
            try:
                with open(self.path, "rb") as source:
                    kept = json.loads(source.read(1024))
                most = kept["most"] if kept["schema"] == self.SCHEMA else None
                self._value = most if type(most) is int and 0 <= most <= MAX_LIGHT_PEERS else None
            except (OSError, ValueError, KeyError, TypeError):
                self._value = None
        return self._value


class LightPeers:
    """The Light Miners connected to this full node, and the answers it gives them."""

    def __init__(self, gateway, *, clock=monotonic, places=MAX_LIGHT_PEERS, load=None, owner_limit=lambda: None):
        self.gateway, self.clock, self.places, self.owner_limit = gateway, clock, places, owner_limit
        self.load = load   # service_load.ServiceLoad: refusals by cause and exchanges served (network index)
        self._peers = {}   # Core peer id -> last message
        self._since = {}   # Core peer id -> its first message
        self._working = set()  # the peers that asked for work: this node is their home, not their spare
        # Released once, not at every message: bench zero-doublon56 (WIZZ, 21 Dec 2026) saw node A call disconnectnode
        # 109 times a minute for the same quiet or refused Light Miners, one Core call on the path of each message.
        self._released = set()
        self._calls = {}   # (peer, call) -> _Held
        self._heads = set()  # the peers whose status-next question is open
        self._slow_until = float("-inf")  # a question waited too long: no new Light Miner until then
        self._bytes = 0
        self._lock = Lock()
        self._slots = BoundedSemaphore(LIGHT_SLOTS)
        self._pool = ThreadPoolExecutor(max_workers=LIGHT_WORKERS, thread_name_prefix="light-peers")

    # ------------------------------------------------------------ peers
    def neighbours(self, ids):
        """The Work peers that are full nodes: a Light Miner holds no ticket, report or audit to exchange."""
        present = {peer for peer in ids if type(peer) is int}
        with self._lock:
            for peer in [peer for peer in self._peers if peer not in present]:
                self._leave(peer)
            return [peer for peer in ids if type(peer) is not int or peer not in self._peers]

    def _leave(self, peer):
        self._peers.pop(peer, None)
        self._since.pop(peer, None)
        self._working.discard(peer)
        self._released.discard(peer)
        for key in [key for key in self._calls if key[0] == peer]:
            self._drop(key)

    def in_use(self):
        """(Light Miners holding a place now, places): what the network index announces."""
        now = self.clock()
        with self._lock:
            used = sum(1 for seen in self._peers.values() if now - seen < QUIET_SECONDS)
            return used, max(used, self._room(used, now))  # fewer than those here: full, never beyond its places

    def _room(self, used, now):
        """The places this node offers with `used` taken, with the lock held."""
        more = 0 if now < self._slow_until else SURE_PLACES
        most = self.owner_limit()
        return min(self.places if most is None else most, max(SURE_PLACES, used + more))

    def _waited(self, asked):
        """Seconds a question waited for its turn: what shows that this machine has enough Light Miners."""
        now = self.clock()
        if now - asked > SLOW_SECONDS:
            with self._lock:
                self._slow_until = now + SLOW_MEMORY
        return now - asked

    def _tally(self, cause):
        """A refusal for the network index (service_load); answers are counted in loopback_http only."""
        load = self.load
        if load is not None:
            load.refused(cause)

    def _drop(self, key):
        held = self._calls.pop(key, None)
        if held is not None:
            self._bytes -= held.size

    def _admit(self, peer, looking=True):
        """(admitted, peers to release): the Light Miners that stay connected never exceed the places.
        looking: False for one without a home, that found every node full."""
        now = self.clock()
        with self._lock:
            for key in [key for key, held in self._calls.items() if held.until <= now]:
                self._drop(key)
            active = sum(1 for other, seen in self._peers.items() if other != peer and now - seen < QUIET_SECONDS)
            known = peer in self._peers and now - self._peers[peer] < QUIET_SECONDS
            places = self._room(active, now)
            if not known and active >= places:
                # Every miner also holds a place on a spare node. Bench zero-doublon65 (21 Dec 2026): one node of
                # four cut, 36 places for 25 miners, and one found none for 2 min 30, the spares held them. A miner
                # without a home takes a spare's place at once: with fewer places than homes and spares, every spare
                # was a young one, and a card stopped 23 s (bench zero-doublon68, 22 Dec 2026).
                spares = [other for other, seen in self._peers.items()
                          if other not in self._working and now - seen < QUIET_SECONDS
                          and (not looking or now - self._since.get(other, now) >= SPARE_PLACE_SECONDS)]
                self._peers.setdefault(peer, now - QUIET_SECONDS)  # no place, yet still not a neighbour
                if not spares:
                    self._released.add(peer)
                    return False, [peer]
                oldest = min(spares, key=self._since.get)
                self._peers[oldest] = now - QUIET_SECONDS
                self._released.add(oldest)
                self._peers[peer] = self._since[peer] = now
                self._released.discard(peer)
                return True, [oldest]
            if not known:
                self._since[peer] = now
            self._peers[peer] = now
            self._released.discard(peer)
            if len(self._peers) <= places:
                return True, []
            leaving = [other for other, seen in self._peers.items()
                       if now - seen >= QUIET_SECONDS and other not in self._released]
            self._released.update(leaving)
            return True, leaving

    # ------------------------------------------------------------ offers
    def offer(self, peer, identity, payload, send, release=lambda _peer: None):
        """Answer one message through send(status, value), from the Light Miners' own slots.

        release(peer) ends the connection of a Light Miner that has no place here."""
        admitted, leaving = self._admit(peer, _HOMELESS not in payload)
        if not admitted:
            self._tally("light_places_full")
            send(503, error("light_places_full"))
        for other in leaving:
            release(other)
        if not admitted:
            return
        if not self._slots.acquire(blocking=False):
            self._tally("work_queue_full")
            send(503, error("work_queue_full"))
            return
        try:
            self._pool.submit(self._serve, peer, identity, payload, send, self.clock())
        except RuntimeError:
            self._slots.release()

    def _serve(self, peer, identity, payload, send, asked):
        try:
            if self._waited(asked) > GIVEN_UP_SECONDS:
                self._tally("work_queue_full")
                send(503, error("work_queue_full"))
                return
            try:
                held = self.answer(peer, identity, payload, send)
                if held is None:
                    return  # the head room answers it
                status, value = held
            except (ValueError, RecursionError):
                status, value = 400, error("invalid_work_frame")
            except Exception:
                logging.getLogger(__name__).exception("Light Miner message failed")
                status, value = 503, error("core_observation_unavailable")
            send(status, value)
        finally:
            self._slots.release()

    def answer(self, peer, identity, payload, send=None):
        """(status, value) of one message. The status is the transport's: the question's own is in the value.
        None: a status-next question kept open, answered through send."""
        frame = read_json(payload.encode("utf-8"))
        if type(frame) is not dict or set(frame) != {"id", "route", "payload"} or frame["id"] != identity:
            raise ValueError("Malformed light message")
        message = frame["payload"]
        if type(message) is not dict or type(message.get("call")) is not str or not _CALL.match(message["call"]):
            raise ValueError("Malformed light message")
        key = peer, message["call"]
        if set(message) == {"call", "reply"}:
            return self._more(key, message["reply"])
        if set(message) != {"call", "route", "part", "parts", "data"}:
            raise ValueError("Malformed light message")
        route, part, parts = message["route"], message["part"], message["parts"]
        if type(route) is not str or not _count(parts, MAX_PARTS + 1) or not _count(part, parts):
            raise ValueError("Malformed light message")
        if getattr(self.gateway, "light_door", None) is None:
            return 404, error("capability_unavailable")
        if route not in LIGHT_MINER_ROUTES:
            return 404, error("unknown_route")
        if route != "/v1/status":
            with self._lock:
                self._working.add(peer)
        # Deflated text is never much longer than the text itself: no more parts than the route's own limit.
        limit = body_limit(self.gateway, route)
        if parts > 1 + (limit + limit // 100 + 1024) // CHUNK:
            return 200, self._first(key, 413, error("body_too_large"))
        chunk = to_bytes(message["data"])
        collected = self._collect(key, route, part, parts, chunk)
        if collected is None:
            return 200, {"schema": SCHEMA, "received": part}
        if route == STATUS_NEXT:
            return self._status_next(key, collected, limit, send)
        return 200, self._first(key, *self._ask(route, collected, limit))

    def _status_next(self, key, parts, limit, send):
        """This node's status once its head is no longer `after`, as over HTTPS (loopback_http._status_next). One
        question at most stays open for a Light Miner: the fourth exchange Core allows it (work_transport.h)."""
        room = getattr(self.gateway, "head_room", None)
        if room is None or send is None:
            return 200, self._first(key, 404, error("capability_unavailable"))
        question = read_json(inflate(parts, limit))
        after = question.get("after") if type(question) is dict and len(question) == 1 else None
        if type(after) is not str or len(after) != 64:
            return 200, self._first(key, 400, error("invalid_scope"))
        status, value = work_operation_result(self.gateway.status)
        if status == 200 and value.get("head_hash") == after:
            peer = key[0]
            with self._lock:
                free = peer not in self._heads
                self._heads.add(peer)

            def answer(status, value):
                with self._lock:
                    self._heads.discard(peer)
                send(200, self._first(key, status, value))
            if free and room.hold(answer, lambda: self._heads.discard(peer)):
                return None
            if free:
                self._heads.discard(peer)
        return 200, self._first(key, status, value)

    def _keep(self, key, route, total):
        """The call's record, made on its first part, with the lock held."""
        held = self._calls.get(key)
        if held is None:
            if sum(1 for peer, _ in self._calls if peer == key[0]) >= CALLS_PER_PEER:
                # The oldest one was given up by the same Light Miner: nobody else loses anything.
                self._drop(next(other for other in self._calls if other[0] == key[0]))
            held = self._calls[key] = _Held(route, total, self.clock() + CALL_SECONDS)
        return held

    def _collect(self, key, route, part, parts, chunk):
        """Every part of the question once the last one is here, otherwise None. Parts come in order."""
        with self._lock:
            held = self._calls.get(key)
            if part == 0 and held is not None or part > 0 and held is None:
                self._drop(key)
                raise ValueError("Light message part out of order")
            if parts == 1:
                return [chunk]
            if self._bytes + len(chunk) > HELD_BYTES:
                self._drop(key)
                raise ValueError("No room for this light message")
            held = self._keep(key, route, parts)
            if held.answer is not None or (held.route, held.total, len(held.parts)) != (route, parts, part):
                self._drop(key)
                raise ValueError("Light message part out of order")
            held.parts.append(chunk)
            held.size += len(chunk)
            self._bytes += len(chunk)
            if part + 1 < parts:
                return None
            collected = held.parts
            self._drop(key)
            return collected

    def _ask(self, route, parts, limit):
        """Run one question exactly as the door's HTTP listener does: same routes, same bounds, nobody local."""
        try:
            payload = read_json(inflate(parts, limit))
        except OverflowError:
            return 413, error("body_too_large")
        except (ValueError, RecursionError):
            return 400, error("invalid_json")
        if ROUTES[route] == "GET":
            if payload is not None:
                return 400, error("unexpected_body")
            operation, arguments = getattr(self.gateway, GET_OPERATIONS[route], None), ()
        else:
            operation, arguments = getattr(self.gateway, POST_OPERATIONS[route], None), (payload,)
        if operation is None:
            return 404, error("capability_unavailable")
        status, value = work_operation_result(operation, *arguments)
        return int(status), value

    def _first(self, key, status, value):
        parts = pack(value)
        if len(parts) > MAX_PARTS:
            status, parts = 503, pack(error("work_response_too_large"))
        if len(parts) > 1:
            size = sum(map(len, parts))
            with self._lock:
                if self._bytes + size > HELD_BYTES:
                    self._tally("work_queue_full")
                    status, parts = 503, pack(error("work_queue_full"))
                else:
                    held = self._keep(key, None, 0)
                    held.answer, held.size = parts, size
                    self._bytes += size
        return {"schema": SCHEMA, "status": status, "parts": len(parts), "data": to_text(parts[0])}

    def _more(self, key, index):
        with self._lock:
            held = self._calls.get(key)
            if held is None or held.answer is None or not _count(index, len(held.answer)) or index == 0:
                raise ValueError("Unknown light answer part")
            part = held.answer[index]
            if index + 1 == len(held.answer):
                self._drop(key)
        return 200, {"schema": SCHEMA, "data": to_text(part)}

    def stop(self):
        self._pool.shutdown(wait=False, cancel_futures=True)
