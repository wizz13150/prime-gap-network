"""A Light Miner's way to a full node: found on the peer-to-peer network, asked over its ordinary P2P port.

Tasks 81 and 82: no address, gateway or relay is written in Horizon. The Light Miner does what a node
does. It knows the nodes it met before (its address book); without any, it asks the packaged Core for the
first contacts the Core itself would use. Every node it meets gives the addresses it knows. It stays
connected to two full nodes that are ready: it asks one, and the other takes over at once when that one
stops answering. No block is downloaded and no chain is kept.

Only what Core's own protocol needs is spoken here: the version handshake, ping, the address messages and
the Work messages (wallet/riecoin-core-upstream-v2606/src/pgn/work_transport.h).
"""

from hashlib import sha256
from ipaddress import IPv6Address, ip_address
import json
import os
from pathlib import Path
import queue
from secrets import token_bytes, token_hex
import shutil
import socket
import struct
import subprocess
import tempfile
from threading import Condition, Event, Lock, Thread
from time import monotonic, sleep, time

from gold_chain_rules import rules_for
from horizon_core_rpc import CoreRpc
from lease_epoch import epoch_lease_reference
from light_frames import (LIGHT_ROUTE, MAX_ANSWER_BYTES, MAX_PARTS, SCHEMA, STATUS_NEXT, error, inflate, pack, read_json,
                          to_bytes, to_text)
from loopback_http import GET_OPERATIONS
from pgn_session import atomic_bytes
from self_reservations import self_reservation_identity


TESTNET_MAGIC = bytes.fromhex("b1e64586")  # wallet/.../src/pgn/testnet_definition.h (checked by the tests)
PROTOCOL = 70016
USER_AGENT = b"/PGN Light Miner:1/"
MAX_MESSAGE = 4_000_000
CORPUS_NODE_SERVICE, CORPUS_MINER_SERVICE = 1 << 28, 1 << 29
CORPUS_COMMAND = 'pgncorpus'
CORPUS_MAX_FRAME = 8192
WORK_VERSION, HELLO, OFFER, REPLY, ACK = 1, 0, 1, 2, 3
WORK_HEADER = 18
CONNECT_SECONDS = 4.0
NO_HEAD = "0" * 64              # after no block at all: the node answers its status at once
ANSWER_SECONDS = 12.0        # under the 15 s Core keeps an exchange
PARALLEL_CONNECTIONS = 8
PARALLEL_CALLS = 3           # of the 4 exchanges Core allows one peer
BETTER_SECONDS = 0.6         # once a full node answered, how long a higher one may still be preferred
BOOK_LIMIT = 512
CHECK_SECONDS = 30.0         # under light_frames.QUIET_SECONDS: both full nodes keep a place for this Light Miner
SPARE_SECONDS = 30.0         # between two searches of a second full node while there is none
STUCK_SECONDS = 1800.0
REFUSED_OFFERS = 5           # tickets refused in a row before another full node is asked
AVOID_SECONDS = 600.0
FORGET_AFTER = 10            # failed searches before a node that never served is dropped (Bitcoin Core's addrman)
RETRY_SECONDS = 10.0         # at most between two searches while no full node is known to answer
QUIET_ASK_SECONDS = 2.0      # an answer this late: the connection itself is probed (P2P ping)
DEAD_SECONDS = 4.0           # nothing at all received since that ping: this connection is dead
OFFER_ROUTE = "/v1/self-reservation-offer"
DEPOSIT_ROUTE = "/v1/self-reservation"
AUDIT_RELAY_ROUTES = frozenset(("/v1/open-audit-work", "/v1/open-audit-open",
                               "/v1/compact-audit-take", "/v1/compact-audit-reply"))
CORE_RETRY_ROUTES = frozenset((DEPOSIT_ROUTE, "/v1/self-reservation-end"))


class PeerError(OSError):
    """The connection to this node failed, or it broke the protocol."""


class PeerTimeout(PeerError):
    """The node is connected but did not answer in time."""


class NoWorkReply(PeerTimeout):
    """A question went out, as opposed to waiting for a free local exchange."""


class NodeFull(PeerError):
    """Every Light Miner place of this node is taken."""


def _checksum(payload):
    return sha256(sha256(payload).digest()).digest()[:4]


def _address_field(host, port):
    address = ip_address(host)
    packed = address.packed if address.version == 6 else b"\0" * 10 + b"\xff\xff" + address.packed
    return struct.pack("<Q", 0) + packed + struct.pack(">H", port)


class _Reader:
    """Bounded reads of one P2P message; ValueError past its end."""

    def __init__(self, data):
        self.data, self.at = data, 0

    def take(self, size):
        part = self.data[self.at:self.at + size]
        if len(part) != size:
            raise ValueError("Truncated P2P message")
        self.at += size
        return part

    def count(self, limit):
        first = self.take(1)[0]
        value = first if first < 253 else int.from_bytes(self.take({253: 2, 254: 4, 255: 8}[first]), "little")
        if value > limit:
            raise ValueError("P2P message out of bounds")
        return value


def read_addresses(command, payload):
    """(host, port) of the IPv4 and IPv6 addresses of an addr or addrv2 message."""
    reader, found = _Reader(payload), []
    for _ in range(reader.count(1000)):
        reader.take(4)  # last seen
        if command == "addrv2":
            reader.count((1 << 64) - 1)  # services
            network, raw = reader.take(1)[0], reader.take(reader.count(512))
            port = int.from_bytes(reader.take(2), "big")
            if (network, len(raw)) not in ((1, 4), (2, 16)):
                continue  # a network this client does not speak (Tor, I2P, CJDNS)
        else:
            reader.take(8)
            raw = reader.take(16)
            port = int.from_bytes(reader.take(2), "big")
        address = ip_address(raw)
        if isinstance(address, IPv6Address) and address.ipv4_mapped is not None:
            address = address.ipv4_mapped
        if port:
            found.append((str(address), port))
    return found


class PeerConnection:
    """One P2P connection to a full node, with its Work exchanges."""

    _corpus_inbox = None

    def __init__(self, host, port, *, timeout=CONNECT_SECONDS, magic=TESTNET_MAGIC, on_addresses=None,
                 corpus_inbox=None):
        self.host, self.port, self.magic, self.on_addresses = host, port, magic, on_addresses
        self.corpus_ready = False
        self._corpus_inbox = corpus_inbox
        self._write, self._lock = Lock(), Lock()
        self._waiting, self._calls = {}, Condition(Lock())
        self._running = 0
        self.ready, self.closed = Event(), Event()
        self._verack = False
        self._heard = 0  # messages received, whatever they are
        until = monotonic() + timeout
        try:
            self.socket = socket.create_connection((host, port), timeout=timeout)
        except OSError as problem:
            raise PeerError("This node cannot be reached") from problem
        try:
            self.socket.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
            services = CORPUS_MINER_SERVICE if corpus_inbox is not None else 0
            self._send("version", struct.pack("<iQq", PROTOCOL, services, int(time())) + _address_field(host, port)
                       + _address_field("0.0.0.0", 0) + token_bytes(8) + bytes([len(USER_AGENT)]) + USER_AGENT
                       + struct.pack("<i?", 0, False))
            self._thread = Thread(target=self._run, name="light-peer", daemon=True)
            self._thread.start()
            # Work waits for HELLO; an auxiliary corpus connection uses the P2P handshake alone.
            if not self.ready.wait(max(0, until - monotonic())) or self.closed.is_set():
                raise PeerError("This node did not admit the requested Light Miner connection")
        except OSError:
            self.close()
            raise

    # ------------------------------------------------------------ wire
    def _send(self, command, payload=b""):
        frame = self.magic + command.encode("ascii").ljust(12, b"\0") + struct.pack("<I", len(payload)) + _checksum(payload)
        try:
            with self._write:
                self.socket.sendall(frame + payload)
        except OSError as problem:
            self.close()
            raise PeerError("The connection to this node was lost") from problem

    def _receive(self, size):
        data = bytearray()
        while len(data) < size:
            part = self.socket.recv(min(size - len(data), 65536))
            if not part:
                raise PeerError("The node closed the connection")
            data += part
        return bytes(data)

    def _run(self):
        try:
            self.socket.settimeout(150)  # Core pings every two minutes
            while not self.closed.is_set():
                header = self._receive(24)
                command = header[4:16].rstrip(b"\0").decode("ascii", "replace")
                size = int.from_bytes(header[16:20], "little")
                if header[:4] != self.magic or size > MAX_MESSAGE:
                    raise PeerError("This is not a node of this network")
                payload = self._receive(size)
                if _checksum(payload) != header[20:]:
                    raise PeerError("Damaged P2P message")
                self._heard += 1
                self._message(command, payload)
        except (OSError, ValueError):
            pass
        finally:
            self.close()

    def _message(self, command, payload):
        if command == "version":
            self.corpus_ready = len(payload) >= 12 and bool(int.from_bytes(payload[4:12], 'little') & CORPUS_NODE_SERVICE)
            if self._corpus_inbox is not None and not self.corpus_ready:
                raise PeerError('This node has no extra corpus')
            if self._corpus_inbox is None:
                self._send("sendaddrv2")
            self._send("verack")
            if self._corpus_inbox is not None and self._verack:
                self.ready.set()
        elif command == "verack" and not self._verack:
            self._verack = True
            if self._corpus_inbox is not None:
                if self.corpus_ready:
                    self.ready.set()
            else:
                self._send("getaddr")
                self._send("pgnwork", bytes([WORK_VERSION, HELLO]))
        elif command == "ping":
            self._send("pong", payload)
        elif self._corpus_inbox is not None:
            if command == CORPUS_COMMAND and self._verack and 0 < len(payload) <= CORPUS_MAX_FRAME:
                try:
                    self._corpus_inbox.put_nowait(payload)
                except queue.Full:
                    pass
        elif command in ("addr", "addrv2") and self.on_addresses is not None:
            self.on_addresses(self, read_addresses(command, payload))
        elif command == "pgnwork" and len(payload) >= 2 and payload[0] == WORK_VERSION:
            self._work(payload[1], payload)

    def send_corpus(self, payload):
        if self._corpus_inbox is None or not self._verack or not self.corpus_ready or self.closed.is_set():
            raise PeerError('No negotiated extra-corpus connection')
        if type(payload) is not str or not 0 < len(payload) <= CORPUS_MAX_FRAME or not payload.isascii():
            raise PeerError('Invalid extra-corpus frame')
        self._send(CORPUS_COMMAND, payload.encode('ascii'))

    def _work(self, kind, payload):
        if kind == HELLO:
            self._send("pgnwork", bytes([WORK_VERSION, ACK]))
        elif kind == ACK:
            self.ready.set()
        elif kind == OFFER and len(payload) > WORK_HEADER:
            # This computer keeps no ticket, report or audit for others: say so at once.
            refused = json.dumps({"id": payload[2:WORK_HEADER].hex(), "status": 404,
                                  "payload": error("capability_unavailable")}, separators=(",", ":"))
            self._send("pgnwork", bytes([WORK_VERSION, REPLY]) + payload[2:WORK_HEADER] + refused.encode("ascii"))
        elif kind == REPLY and len(payload) > WORK_HEADER:
            with self._lock:
                waiter = self._waiting.pop(payload[2:WORK_HEADER], None)
            if waiter is not None:
                waiter.put(payload[WORK_HEADER:])

    def close(self):
        if self.closed.is_set():
            return
        self.closed.set()
        self.ready.set()
        try:
            self.socket.close()
        except (AttributeError, OSError):
            pass
        with self._lock:
            waiting, self._waiting = self._waiting, {}
        for waiter in waiting.values():
            waiter.put(None)

    # ------------------------------------------------------------ questions
    def _exchange(self, payload, until):
        identity, waiter = token_bytes(16), queue.SimpleQueue()
        body = json.dumps({"id": identity.hex(), "route": LIGHT_ROUTE, "payload": payload},
                          ensure_ascii=True, separators=(",", ":")).encode("ascii")
        with self._lock:
            if self.closed.is_set():
                raise PeerError("The connection to this node was lost")
            self._waiting[identity] = waiter
        try:
            self._send("pgnwork", bytes([WORK_VERSION, OFFER]) + identity + body)
            raw = self._answer(waiter, until)
        finally:
            with self._lock:
                self._waiting.pop(identity, None)
        if raw is None:
            raise PeerError("The connection to this node was lost")
        try:
            reply = read_json(raw)
            if (type(reply) is not dict or set(reply) != {"id", "status", "payload"} or reply["id"] != identity.hex()
                    or type(reply["status"]) is not int or not 200 <= reply["status"] < 600
                    or type(reply["payload"]) is not dict):
                raise ValueError("Malformed answer")
        except (ValueError, RecursionError) as problem:
            raise PeerError("This node gave a malformed answer") from problem
        return reply["status"], reply["payload"]

    def _answer(self, waiter, until):
        """The answer, or None once the connection is lost. A node that is only slow still answers a ping; a cut
        network answers nothing: found out in seconds, so that the spare node is asked within the same question
        (bench zero-doublon64, 21 Dec 2026: 12 s for each question to a node that was gone)."""
        for probe in (QUIET_ASK_SECONDS, DEAD_SECONDS, None):
            left = until - monotonic()
            try:
                return waiter.get(timeout=max(0.001, left if probe is None else min(probe, left)))
            except queue.Empty:
                if until - monotonic() <= 0:
                    break
            if probe == QUIET_ASK_SECONDS:
                heard = self._heard
                self._send("ping", token_bytes(8))
            elif self._heard == heard:
                self.close()
                raise PeerError("This node went silent")
        raise NoWorkReply("This node did not answer in time")

    def ask(self, route, payload=None, *, timeout=ANSWER_SECONDS):
        """(status, value) of one light route. PeerError when this node cannot answer it."""
        until = monotonic() + timeout
        if route == STATUS_NEXT:  # the node keeps it open: the fourth exchange, never one of the PARALLEL_CALLS
            return self._ask(route, payload, until)
        with self._calls:
            if not self._calls.wait_for(lambda: self._running < PARALLEL_CALLS, timeout):
                raise PeerTimeout("This node is still answering earlier questions")
            self._running += 1
        try:
            return self._ask(route, payload, until)
        finally:
            with self._calls:
                self._running -= 1
                self._calls.notify()

    def _ask(self, route, payload, until):
        call, parts = token_hex(16), pack(payload)
        if len(parts) > MAX_PARTS:
            return 413, error("body_too_large")
        status, answer = 0, {}
        for part, chunk in enumerate(parts):
            status, answer = self._exchange({"call": call, "route": route, "part": part, "parts": len(parts),
                                             "data": to_text(chunk)}, until)
            if status != 200 or "status" in answer:
                break
        if status != 200:
            return status, answer  # this node does not serve Light Miners, or has no place or room now
        try:
            total, outcome = answer.get("parts"), answer.get("status")
            if (answer.get("schema") != SCHEMA or type(total) is not int or not 1 <= total <= MAX_PARTS
                    or type(outcome) is not int or not 200 <= outcome < 600):
                raise ValueError("Malformed light answer")
            pieces = [to_bytes(answer.get("data"))]
            for index in range(1, total):
                status, more = self._exchange({"call": call, "reply": index}, until)
                if status != 200 or more.get("schema") != SCHEMA:
                    raise ValueError("Missing light answer part")
                pieces.append(to_bytes(more.get("data")))
            value = read_json(inflate(pieces, MAX_ANSWER_BYTES))
            if type(value) is not dict:
                raise ValueError("Malformed light answer")
        except (ValueError, OverflowError, RecursionError) as problem:
            raise PeerError("This node gave a malformed answer") from problem
        return outcome, value


class AddressBook:
    """The nodes this computer knows, kept on its disk: the ones that served it come first."""
    SCHEMA = "PGN_LIGHT_NODES_V1"

    def __init__(self, path, genesis):
        self.path, self.genesis = path, genesis
        self._nodes = {}  # (host, port) -> last time it served this Light Miner, 0 when never
        self._failed = {}  # (host, port) -> searches in a row that could not reach it
        self._lock = Lock()
        self._load()

    def _load(self):
        try:
            with self.path.open("rb") as source:
                saved = json.loads(source.read(128 * 1024))
            if saved["schema"] != self.SCHEMA or saved["genesis"] != self.genesis:
                return  # another chain's nodes
            for host, port, served in saved["nodes"][:BOOK_LIMIT]:
                if type(port) is int and 0 < port < 65536 and type(served) is int and served >= 0:
                    self._nodes[str(ip_address(host)), port] = served
        except (OSError, ValueError, KeyError, TypeError, RecursionError):
            self._nodes = {}  # never a reason not to start: the first contacts remain

    def save(self):
        with self._lock:
            nodes = sorted(([host, port, served] for (host, port), served in self._nodes.items()),
                           key=lambda node: -node[2])
        try:
            atomic_bytes(self.path, json.dumps({"schema": self.SCHEMA, "genesis": self.genesis, "nodes": nodes},
                                               separators=(",", ":")).encode("ascii"), replace=True)
        except OSError:
            pass  # kept in memory; the next save tries again

    def learn(self, nodes, *, private=False):
        """Add announced nodes; the new ones are returned. A public node cannot send this computer to
        addresses of its own home network."""
        fresh = []
        with self._lock:
            for host, port in nodes:
                if not private and not ip_address(host).is_global or (host, port) in self._nodes:
                    continue
                if len(self._nodes) >= BOOK_LIMIT:
                    idle = next((node for node, served in self._nodes.items() if not served), None)
                    if idle is None:
                        break
                    del self._nodes[idle]
                self._nodes[host, port] = 0
                fresh.append((host, port))
        return fresh

    def forget(self, nodes):
        """Drop the nodes that never served this computer and could not be reached FORGET_AFTER times in a row. One
        failure dropped them for good (bench zero-doublon64, 21 Dec 2026): a miner was left with a single node, and
        stopped for 192 s when that one was cut."""
        with self._lock:
            for node in nodes:
                self._failed[node] = self._failed.get(node, 0) + 1
                if self._nodes.get(node) == 0 and self._failed[node] >= FORGET_AFTER:
                    del self._nodes[node], self._failed[node]

    def served(self, node):
        with self._lock:
            self._nodes[node] = int(time())
            self._failed.pop(node, None)

    def nodes(self):
        with self._lock:
            return sorted(self._nodes, key=lambda node: (-self._nodes[node], self._failed.get(node, 0)))


def core_first_contacts(core, *, peers_file=None, timeout=25.0):
    """The addresses the packaged Core would contact first, read from the Core itself.

    It runs a few seconds in a throwaway folder, with its network off: nothing is contacted, no chain is
    read and the user's own node, if any, is not touched. peers_file: the address book of a node this
    computer ran before, copied, never opened in place."""
    with tempfile.TemporaryDirectory(prefix="pgn-first-contacts-", ignore_cleanup_errors=True) as folder:
        root = Path(folder)
        if peers_file is not None:
            (root / "testnet").mkdir()
            shutil.copyfile(peers_file, root / "testnet" / "peers.dat")
        with socket.socket() as probe:
            probe.bind(("127.0.0.1", 0))
            port = probe.getsockname()[1]
        command = [str(core), f"-datadir={root}", "-testnet=1", "-server=1", f"-rpcport={port}", "-rpcbind=127.0.0.1",
                   "-rpcallowip=127.0.0.1", "-networkactive=0", "-listen=0", "-listenonion=0", "-dnsseed=0",
                   "-fixedseeds=1", "-natpmp=0", "-disablewallet=1", "-printtoconsole=0"]
        process = subprocess.Popen(command, stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL,
                                   stderr=subprocess.DEVNULL, creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
        until, found, rpc = monotonic() + timeout, [], None
        try:
            while monotonic() < until and process.poll() is None:
                try:
                    if rpc is None:
                        cookie = next(root.rglob(".cookie"), None)
                        if cookie is None:
                            sleep(.1)
                            continue
                        rpc = CoreRpc(port, cookie, None, "")
                    found = rpc.call("getnodeaddresses", [0])
                    if found:
                        break
                except (OSError, RuntimeError, ValueError):
                    pass  # still starting
                sleep(.2)
            if rpc is not None:
                try:
                    rpc.call("stop")
                    process.wait(10)
                except (OSError, RuntimeError, ValueError, subprocess.TimeoutExpired):
                    pass
        finally:
            if process.poll() is None:
                process.kill()
                process.wait(5)
    nodes = []
    for entry in found if type(found) is list else []:
        try:
            nodes.append((str(ip_address(entry["address"])), int(entry["port"])))
        except (KeyError, TypeError, ValueError):
            continue  # a Tor or I2P name
    return nodes


class FullNodeFinder:
    """The full node this Light Miner asks, found and replaced by itself."""

    def __init__(self, genesis, book, first_contacts=(), *, connect=PeerConnection, clock=monotonic,
                 corpus_available=None):
        if not rules_for(genesis).self_reservation:
            raise ValueError("Light Miners find their full node on an issuer-free chain only")
        self.genesis, self.book, self.first_contacts = genesis, book, tuple(first_contacts)
        self._contacts = {}  # what each first contact answered: the packaged Core is asked once
        self.connect, self.clock = connect, clock
        self._home = self._spare = None  # the full node asked, and the one that takes over
        self._next_spare, self._spare_height = 0.0, -1
        self._height, self._moved = -1, 0.0
        self._changed = Condition(Lock())
        self._stop = Event()
        self._wake = Event()
        self._failures = self._refused = 0
        self._avoid = {}  # (host, port) -> until when: nodes that gave no ticket
        self.found = Event()  # a full node has answered at least once
        self._thread = None
        self._corpus_available = corpus_available
        self._corpus_contact = None

    # ------------------------------------------------------------ the home node
    def start(self):
        self._thread = Thread(target=self._run, name="light-finder", daemon=True)
        self._thread.start()

    def stop(self):
        self._stop.set()
        self._wake.set()
        with self._changed:
            connections, self._home, self._spare = (self._home, self._spare), None, None
            self._changed.notify_all()
        for connection in connections:
            if connection is not None:
                connection.close()
        if self._thread is not None:
            self._thread.join(CONNECT_SECONDS + 1)

    def home(self, timeout=0.0):
        with self._changed:
            self._changed.wait_for(lambda: self._home is not None or self._stop.is_set(), timeout)
            return self._home

    def corpus_peer(self):
        """Reuse a service advertisement from normal discovery and never probe an old peer."""
        for connection in (self._home, self._spare):
            if connection is not None and getattr(connection, 'corpus_ready', False) and not connection.closed.is_set():
                return connection.host, connection.port
        return self._corpus_contact

    def leave(self, connection, *, avoid=False):
        """This node failed: another one takes its place. avoid: it answers, but serves badly."""
        with self._changed:
            if avoid:
                self._avoid[connection.host, connection.port] = self.clock() + AVOID_SECONDS
            if self._spare is connection:
                self._spare = None
            if self._home is connection:
                spare, self._spare = self._spare, None
                self._home = None if spare is None or spare.closed.is_set() else spare
                self._height, self._moved, self._failures, self._refused = -1, self.clock(), 0, 0
                self._next_spare = 0.0
                self._changed.notify_all()
        connection.close()
        self._wake.set()

    def _settle(self, connection, height):
        with self._changed:
            previous, self._home = self._home, connection
            if self._spare is connection:
                self._spare = None
                self._next_spare = 0.0
            self._height, self._moved, self._failures, self._refused = height, self.clock(), 0, 0
            self._changed.notify_all()
        if previous is not None and previous is not connection:
            previous.close()
        self.book.served((connection.host, connection.port))
        self.book.save()
        self.found.set()

    def ask(self, route, payload=None, *, timeout=ANSWER_SECONDS):
        """Ask the current node, with one replay when the route permits it."""
        until = self.clock() + timeout
        uncertain_deposit = False
        replay = route not in AUDIT_RELAY_ROUTES and route != STATUS_NEXT
        retry_core = route in GET_OPERATIONS or route in CORE_RETRY_ROUTES
        if route == "/v1/open-audit-answer" and type(payload) is dict:
            answers = payload.get("answers")
            if type(answers) is dict and "taken" in answers:
                replay = False
        if route == "/v1/planned-report" and type(payload) is dict:
            try:
                lease = epoch_lease_reference(payload.get("assigned_ticket"))
                retry_core = lease == (payload.get("actor_script"), self_reservation_identity(self.genesis))
                replay = lease is None or retry_core
            except (TypeError, ValueError):
                replay = False
        for attempt in range(2):
            connection = self.home(max(0.0, until - self.clock()))
            if connection is None:
                break
            spare = self._spare
            retry = not attempt and replay and spare is not None and not spare.closed.is_set()
            left = until - self.clock()
            if retry:
                # Keep one second for the spare, leaving the owner its full ten seconds to answer a take.
                left -= min(1.0, left / 2)
            try:
                status, value = connection.ask(route, payload, timeout=max(.1, left))
            except PeerTimeout as problem:
                if route != STATUS_NEXT and isinstance(problem, NoWorkReply):
                    self.leave(connection, avoid=True)
                    if retry:
                        uncertain_deposit = route == DEPOSIT_ROUTE
                        continue
                else:
                    # Two waits for a local exchange are needed to drop the node.
                    self._failures += 1
                    if self._failures >= 2:
                        self.leave(connection, avoid=True)
                break
            except PeerError:
                self.leave(connection, avoid=True)
                if not replay:
                    break
                uncertain_deposit = route == DEPOSIT_ROUTE
                continue
            self._failures = 0
            # Offers and relay-bound audit actions also use 503 for local refusals.
            if ((retry_core or route == STATUS_NEXT) and status == 503
                    and value.get("error") == "core_observation_unavailable"):
                self.leave(connection, avoid=True)
                if retry:
                    uncertain_deposit = route == DEPOSIT_ROUTE
                    continue
                return status, value
            if status == 503 and value.get("error") == "light_places_full":
                self.leave(connection)
                if not replay:
                    return status, value
                continue
            if route == OFFER_ROUTE:
                # A full node keeps a bounded number of tickets for Light Miners: another one may have room.
                self._refused = self._refused + 1 if status == 503 else 0
                if self._refused >= REFUSED_OFFERS:
                    self.leave(connection, avoid=True)
            if uncertain_deposit:
                # Another relay's refusal cannot settle the first deposit.
                receipt = value.get("reservation")
                if status != 200 or type(receipt) is not dict or receipt.get("kept") is not True:
                    break
            return status, value
        return 503, error("core_observation_unavailable")

    # ------------------------------------------------------------ search
    def _status(self, connection, *, homeless=False):
        """The height of a full node that can serve this Light Miner now, otherwise None. homeless: asked as a
        home is asked, so that a node without room gives it the place of a spare (light_frames._admit)."""
        question = (STATUS_NEXT, {"after": NO_HEAD}) if homeless else ("/v1/status",)
        status, value = connection.ask(*question, timeout=CONNECT_SECONDS)
        if status == 503 and value.get("error") == "light_places_full":
            raise NodeFull("This node has no place left")
        height = value.get("head_height")
        if (status != 200 or value.get("genesis") != self.genesis or value.get("ready") is not True
                or value.get("light_door") is not True or type(height) is not int):
            return None
        return height

    def search(self, *, above=-1, known=(), first_contacts=True):
        """The best full node among all that can be reached, as (connection, height), or None.

        Nodes are tried several at a time; each gives the addresses it knows, which are tried in turn."""
        waiting, seen, lock = queue.Queue(), set(known), Lock()
        answers = queue.SimpleQueue()
        done, pending, reached, silent, full = Event(), [0], set(), set(), []

        def add(nodes):
            with lock:
                for node in nodes:
                    if node not in seen:
                        seen.add(node)
                        pending[0] += 1
                        waiting.put(node)

        def announced(connection, nodes):
            private = not ip_address(connection.host).is_global
            add(self.book.learn(nodes, private=private))

        def visit():
            while not done.is_set():
                try:
                    node = waiting.get(timeout=.1)
                except queue.Empty:
                    continue
                connection = kept = None
                try:
                    connection = self.connect(*node, on_addresses=announced)
                    with lock:
                        reached.add(node)
                    height = self._status(connection)
                    if height is not None and self._corpus_available is not None and getattr(connection, 'corpus_ready', False):
                        self._corpus_contact = connection.host, connection.port
                        self._corpus_available()
                    if height is None or height <= above:
                        done.wait(.5)  # no full node for us, but its address book is on its way
                    else:
                        with lock:
                            if not done.is_set():
                                answers.put((connection, height))
                                kept = connection
                except NodeFull:
                    full.append(node)
                except OSError:
                    with lock:
                        silent.add(node)
                finally:
                    if connection is not None and kept is None:
                        connection.close()
                    with lock:
                        pending[0] -= 1

        add(self.book.nodes())
        workers = [Thread(target=visit, name="light-search", daemon=True) for _ in range(PARALLEL_CONNECTIONS)]
        for worker in workers:
            worker.start()
        best, until, contacts = [], None, list(self.first_contacts) if first_contacts else []
        while not self._stop.is_set():
            if until is not None and self.clock() >= until:
                break
            try:
                best.append(answers.get(timeout=.05))
                until = self.clock() + BETTER_SECONDS if until is None else until
                continue
            except queue.Empty:
                pass
            with lock:
                idle = pending[0] == 0
            if idle and answers.empty():
                if full and not best and self._home is None:
                    best = self._take_a_place(full, above)  # before the first contacts, which can take 25 s
                    full.clear()
                if best or not contacts:
                    break
                contact = contacts.pop(0)  # nobody known answers
                try:
                    nodes = self._contacts.get(contact) or contact()
                except (OSError, RuntimeError, ValueError):
                    continue
                self._contacts[contact] = nodes
                self.book.learn(nodes, private=True)
                add(nodes)
        with lock:
            done.set()
            while not answers.empty():
                best.append(answers.get())
            gone = silent - reached if reached else ()  # nobody reached at all: this computer is offline
        self.book.forget(gone)
        if self._stop.is_set():
            for connection, _ in best:
                connection.close()
            return None
        best.sort(key=lambda entry: -entry[1])
        for connection, _ in best[1:]:
            connection.close()
        return best[0] if best else None

    def _take_a_place(self, full, above):
        """Every node was full, of homes and of spares: one of them gives this miner a spare's place. One node at a
        time, so that one spare at most is sent away for a miner that found a home."""
        for node in full:
            if self._stop.is_set():
                break
            connection = None
            try:
                connection = self.connect(*node)
                height = self._status(connection, homeless=True)
                if height is not None and self._corpus_available is not None and getattr(connection, 'corpus_ready', False):
                    self._corpus_contact = connection.host, connection.port
                    self._corpus_available()
                if height is not None and height > above:
                    return [(connection, height)]
            except OSError:
                pass
            if connection is not None:
                connection.close()
        return []

    def _check(self, home):
        """Keep the home node only while it is ready and its chain moves."""
        try:
            height = self._status(home)
        except PeerTimeout:
            self._failures += 1
            if self._failures >= 2:
                self.leave(home, avoid=True)
            return
        except OSError:
            self.leave(home)
            return
        if height is None:
            self.leave(home)
            return
        self._failures = 0
        now = self.clock()
        if height != self._height:
            self._height, self._moved = height, now
        elif now - self._moved >= STUCK_SECONDS:
            self._moved = now
            spare = self._spare
            if spare is not None and self._spare_height > height:
                self._settle(spare, self._spare_height)
                return
            known = [(node.host, node.port) for node in (home, spare) if node is not None]
            better = self.search(above=height, known=known, first_contacts=False)
            if better is not None:
                self._settle(*better)

    def _active_exclusions(self, now):
        with self._changed:
            self._avoid = {node: until for node, until in self._avoid.items() if until > now}
            return self._avoid.copy()

    def _keep_spare(self, home):
        """A second full node, connected and ready. The Light Miner also works with one."""
        spare = self._spare
        if spare is not None:
            try:
                height = None if spare.closed.is_set() else self._status(spare)
            except OSError:
                height = None
            if height is not None:
                self._spare_height = height
                return
            self.leave(spare)  # its node may have given the place to a miner that had none
        now = self.clock()
        if now < self._next_spare:
            return
        self._next_spare = now + SPARE_SECONDS
        found = self.search(known=[(home.host, home.port), *self._active_exclusions(now)], first_contacts=False)
        if found is None:
            return
        connection, height = found
        with self._changed:
            # A concurrent failure can promote another home or exclude this candidate.
            candidate = connection.host, connection.port
            current = None if self._home is None else (self._home.host, self._home.port)
            usable = (not self._stop.is_set() and self._spare is None and candidate != current
                      and self._avoid.get(candidate, 0) <= self.clock())
            waited = usable and self._home is None
            if usable and not waited:
                self._spare, self._spare_height = connection, height
                connection = None
        if waited:  # the first one left meanwhile
            self._settle(connection, height)
        elif connection is not None:
            connection.close()
        self.book.save()

    def _run(self):
        pause = 2.0
        while not self._stop.is_set():
            self._wake.clear()
            home = self.home()
            if home is not None and not home.closed.is_set():
                self._keep_spare(home)
                self._wake.wait(CHECK_SECONDS)
                if not self._wake.is_set():
                    self._check(home)
                continue
            if home is not None:
                self.leave(home)
                continue  # leave may already have promoted the spare
            now = self.clock()
            excluded = self._active_exclusions(now)
            found = self.search(known=excluded)
            if found is None and excluded:
                # Retry the same nodes if necessary, preserving any new exclusions.
                with self._changed:
                    for node, until in excluded.items():
                        if self._avoid.get(node) == until:
                            del self._avoid[node]
                continue
            self.book.save()
            if found is not None:
                self._settle(*found)
                pause = 2.0
                continue
            self._stop.wait(pause)
            pause = min(RETRY_SECONDS, pause * 2)


def light_gateway_contacts(core, peers_file):
    """First contacts, in order: the nodes this computer's own full node knew, then the Core's own."""
    contacts = []
    if core is not None and os.path.isfile(core):
        if peers_file is not None and os.path.isfile(peers_file):
            contacts.append(lambda: core_first_contacts(core, peers_file=peers_file))
        contacts.append(lambda: core_first_contacts(core))
    return contacts
