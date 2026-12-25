"""The Light Miner is back on the issuer-free chain (17 Dec 2026), through full nodes found peer to peer.

Tasks 81 and 82: no fixed address, no gateway and no relay. The Light Miner finds full nodes on the
network, asks one over its ordinary P2P port, and mines within seconds, without the chain. Before this
change no full node answered it there, and its button was switched off.

The full node is the real gateway code (reader of the Core's Work offers, LightPeers, the door routes)
behind a small stand-in for Core: its handshake, its address answer and its Work transport, with the same
places, exchanges and refusals as wallet/.../src/pgn/work_transport.h. The miner's side is all real.
"""
from hashlib import sha256
import http.client
import importlib.util
import json
import os
from pathlib import Path
import queue
import shutil
import socket
import ssl
import struct
import subprocess
import sys
import tempfile
from threading import Event, Lock, Thread
from time import monotonic, sleep
import unittest
from unittest import mock

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parent))
import test_light_miner_door_client as base  # noqa: E402  (a full node over a fake Core, a real client)
import audit_payments  # noqa: E402
import gold_gateway_server  # noqa: E402
import light_frames  # noqa: E402
import light_peer_client  # noqa: E402
import light_local_gateway  # noqa: E402
from gold_chain_rules import SELF_RESERVATION_RULES, rules_for  # noqa: E402
from light_frames import LightPeers, is_light_frame, pack, to_text  # noqa: E402
from light_peer_client import (AddressBook, FullNodeFinder, PeerConnection, PeerError, TESTNET_MAGIC,  # noqa: E402
                               read_addresses)
from light_work_client import LightWorkClient  # noqa: E402
from loopback_http import LIGHT_MINER_ROUTES, LOCAL_OPERATIONS, LoopbackHttpHarness  # noqa: E402
from neighbour_relay import RoutedTransport  # noqa: E402
from horizon_core_rpc import CoreRpc, CoreRpcError  # noqa: E402

CHAIN, NOW, HOUR, MINER, PIN = base.CHAIN, base.NOW, base.HOUR, base.MINER, base.PIN
WORKER = Path(light_frames.__file__).parent / "desktop_light_worker.py"
CORE = os.environ.get("PGN_TEST_CORE")


def frame(command, payload=b"", magic=TESTNET_MAGIC):
    return (magic + command.encode().ljust(12, b"\0") + struct.pack("<I", len(payload))
            + sha256(sha256(payload).digest()).digest()[:4] + payload)


class StandInCore:
    """Core as a Light Miner meets it: one P2P port, and the three Work calls of its RPC."""

    def __init__(self, *, work=True, knows=(), places=24):
        self.work, self.knows, self.places = work, list(knows), places
        self.offers, self.lock, self.peers, self.claimed = queue.Queue(), Lock(), {}, set()
        self.replies, self.versions, self.accepted = queue.Queue(), [], 0
        self.closed = False
        self.listener = socket.create_server(("127.0.0.1", 0))
        self.address = self.listener.getsockname()
        Thread(target=self._accept, daemon=True).start()

    def _accept(self):
        while True:
            try:
                link, _ = self.listener.accept()
            except OSError:
                return
            self.accepted += 1
            Thread(target=self._peer, args=(link, self.accepted), daemon=True).start()

    def _peer(self, link, number):
        def read(size):
            data = b""
            while len(data) < size:
                part = link.recv(size - len(data))
                if not part:
                    raise OSError
                data += part
            return data

        admitted = acknowledged = False
        try:
            while True:
                header = read(24)
                assert header[:4] == TESTNET_MAGIC
                command, size = header[4:16].rstrip(b"\0").decode(), struct.unpack("<I", header[16:20])[0]
                payload = read(size)
                assert sha256(sha256(payload).digest()).digest()[:4] == header[20:]
                if command == "version":
                    self.versions.append(payload)
                    link.sendall(frame("version", payload) + frame("wtxidrelay") + frame("sendaddrv2") + frame("verack"))
                elif command == "verack":
                    link.sendall(frame("sendcmpct", b"\0" * 9) + frame("ping", b"12345678"))
                    if self.work:
                        link.sendall(frame("pgnwork", b"\1\0"))
                elif command == "getaddr":
                    entries = b"".join(struct.pack("<I", 1) + b"\1\1\4" + socket.inet_aton(host) + struct.pack(">H", port)
                                       for host, port in self.knows)
                    link.sendall(frame("addrv2", bytes([len(self.knows)]) + entries))
                elif command == "pgnwork" and self.work:
                    assert payload[0] == 1
                    if payload[1] == 0:
                        assert not admitted, "a peer says HELLO once"
                        with self.lock:
                            admitted = len(self.peers) < self.places
                            if admitted:
                                self.peers[number] = link
                        if admitted:
                            link.sendall(frame("pgnwork", b"\1\3"))
                    elif payload[1] == 3:
                        assert not acknowledged, "a peer acknowledges once"
                        acknowledged = True
                    elif payload[1] == 1 and admitted and acknowledged:
                        assert 18 < len(payload) <= 18 + 65536
                        payload[18:].decode("utf-8")
                        with self.lock:
                            mine = sum(1 for peer, _ in self.claimed if peer == number)
                            if mine < 4:
                                self.claimed.add((number, payload[2:18]))
                                self.offers.put({"peer": number, "id": payload[2:18].hex(),
                                                 "payload": payload[18:].decode()})
                    elif payload[1] == 2:
                        self.replies.put((number, payload[2:18], json.loads(payload[18:])))
        except OSError:
            pass
        finally:
            with self.lock:
                self.peers.pop(number, None)
                self.claimed = {key for key in self.claimed if key[0] != number}
            link.close()

    def offer(self, peer, identity, text):
        self.peers[peer].sendall(frame("pgnwork", b"\1\1" + identity + text.encode()))

    def call(self, method, params=()):
        if self.closed:
            raise CoreRpcError(-32601, "stopped")
        if method == "getpgnworkpeers":
            with self.lock:
                return sorted(self.peers)
        if method == "pgnworkpoll" and not params[0]:
            try:
                return self.offers.get(timeout=.05)
            except queue.Empty:
                return None
        if method == "pgnworksend" and params[2]:
            peer, identity, _, text = params
            assert 0 < len(text) <= 65536
            with self.lock:
                if (peer, bytes.fromhex(identity)) not in self.claimed or peer not in self.peers:
                    return False
                self.claimed.discard((peer, bytes.fromhex(identity)))
                self.peers[peer].sendall(frame("pgnwork", b"\1\2" + bytes.fromhex(identity) + text.encode()))
            return True
        if method == "disconnectnode":
            assert params[0] == ""
            with self.lock:
                link = self.peers.pop(params[1], None)
            if link is None:
                raise CoreRpcError(-29, "Node not found in connected nodes")
            link.shutdown(socket.SHUT_RDWR)
            return None
        raise AssertionError(method)

    def stop(self):
        self.closed = True
        self.listener.close()
        with self.lock:
            links = list(self.peers.values())
        for link in links:
            try:
                link.shutdown(socket.SHUT_RDWR)
            except OSError:
                if link.fileno() != -1:
                    raise


class PeerCase(base.ClientCase):
    def setUp(self):
        super().setUp()
        free = lambda genesis: SELF_RESERVATION_RULES if genesis == CHAIN else rules_for(genesis)  # noqa: E731
        for module in (light_peer_client,):
            patch = mock.patch.object(module, "rules_for", free)
            patch.start()
            self.addCleanup(patch.stop)

    def node(self, name="node", *, gateway=None, lights=True, **core):
        """A full node on the P2P network, and the thread that answers the Work offers its Core receives."""
        door = self.door(name) if gateway is None else gateway
        door.light_peers = LightPeers(door) if lights else None
        door.core = StandInCore(**core)
        door.work_signer = mock.Mock(rpc=door.core)
        server = gold_gateway_server.GoldGatewayServer(door, mock.Mock(), 0, 2)
        stop = Event()
        thread = Thread(target=server._poll_native_work, args=(stop,), daemon=True)
        thread.start()
        door.server = server

        def close():
            stop.set()
            door.core.stop()
            thread.join(5)
            server.server_close()
        self.addCleanup(close)
        return door

    def book(self, *nodes, name="nodes.json"):
        book = AddressBook(self.folder / name, CHAIN)
        book.learn([node.core.address for node in nodes], private=True)
        return book

    def finder(self, *nodes, **options):
        finder = FullNodeFinder(CHAIN, self.book(*nodes), **options)
        self.addCleanup(finder.stop)
        return finder

    def local(self, finder):
        """The Light Miner's own gateway on this computer, and the miner's client of it."""
        server = LoopbackHttpHarness(light_local_gateway.RemoteGateway(finder))
        server.RequestHandlerClass = light_local_gateway._LightHandler
        server.public_routes = LIGHT_MINER_ROUTES
        thread = Thread(target=server.serve_forever, kwargs={"poll_interval": .05}, daemon=True)
        thread.start()
        self.addCleanup(thread.join, 5)
        self.addCleanup(server.server_close)
        self.addCleanup(server.shutdown)
        return server.server_port, LightWorkClient(f"https://127.0.0.1:{server.server_port}", CHAIN, PIN)


class Mining(PeerCase):
    def test_a_ticket_in_seconds_without_a_chain_or_an_address(self):
        node = self.node()
        finder = self.finder(first_contacts=[lambda: [node.core.address]])  # nothing known at the first start
        started = monotonic()
        finder.start()
        _, client = self.local(finder)
        self.assertTrue(finder.found.wait(5))
        head, work = self.ticket(client)
        self.assertLess(monotonic() - started, 5)
        self.assertEqual(head, base.HEAD)
        self.assertEqual(len(self.signed), 1, "the miner signs its own reservation, the full node nothing")
        piece = self.held(node)
        self.assertEqual((piece.owner, piece.deadline), (MINER, NOW + HOUR))
        self.assertEqual(len(node.kind.pieces()), 1, "the node relays it to its neighbours")

    def test_another_full_node_takes_over_with_the_same_ticket(self):
        first, second = self.node("first"), self.node("second")
        finder = self.finder(first)
        finder.start()
        self.assertTrue(finder.found.wait(5))
        _, client = self.local(finder)
        head, _ = self.ticket(client)
        kept = self.held(first)
        finder.book.learn([second.core.address], private=True)
        first.core.stop()
        self.assertEqual(self.ticket(client)[0], head)
        self.assertEqual(self.held(second), kept, "same piece, same hour")
        self.assertEqual(len(self.signed), 1)

    def test_two_full_nodes_stay_connected_and_one_takes_over_at_once(self):
        first, second, third = self.node("first"), self.node("second"), self.node("third")
        finder = self.finder(first, second)
        finder.start()
        self.assertTrue(finder.found.wait(5))

        def connected():
            home, spare = finder.home(), finder._spare
            return None if home is None or spare is None else (home.port, spare.port)

        def wait(condition):
            until = monotonic() + 8
            while not condition() and monotonic() < until:
                sleep(.02)
            self.assertTrue(condition())
        wait(connected)
        both = {first.core.address[1]: first, second.core.address[1]: second}
        home, spare = connected()
        self.assertEqual({home, spare}, set(both))
        finder.book.learn([third.core.address], private=True)
        # The spare serves this very question even while its own replacement is blocked.
        release, timed_out = Event(), Event()
        connect = finder.connect

        def delayed(*args, **kwargs):
            if not release.wait(5):
                timed_out.set()
                raise OSError("the request waited for a new connection")
            return connect(*args, **kwargs)

        with mock.patch.object(finder, "connect", delayed):
            try:
                both[home].core.stop()
                self.assertEqual(finder.ask("/v1/status")[0], 200, "the very question that met the failure")
                self.assertEqual(finder.home().port, spare)
                self.assertFalse(timed_out.is_set())
            finally:
                release.set()
        finder._next_spare = 0.0
        finder._wake.set()
        wait(lambda: connected() == (spare, third.core.address[1]))

    def test_one_full_node_is_enough(self):
        node = self.node()
        finder = self.finder(node)
        finder.start()
        self.assertTrue(finder.found.wait(5))
        _, client = self.local(finder)
        self.ticket(client)
        self.assertIsNone(finder._spare)
        self.assertEqual(len(node.core.call("getpgnworkpeers")), 1, "never twice to the same node")

    def test_discovery_goes_from_node_to_node(self):
        far = self.node("far")
        silent = StandInCore(work=False, knows=[far.core.address])  # a node whose Core has no Work transport
        self.addCleanup(silent.stop)
        plain = self.node("plain", gateway=self.door("plain", serving=False), lights=False,
                          knows=[silent.address])  # a full node of an earlier Beta: no Light Miner served
        finder = self.finder(plain)
        found = finder.search()
        self.assertEqual((found[0].host, found[0].port), far.core.address)
        found[0].close()

    def test_a_saved_node_is_enough_next_time(self):
        node = self.node()
        finder = self.finder(node)
        finder.start()
        self.assertTrue(finder.found.wait(5))
        finder.stop()
        again = AddressBook(self.folder / "nodes.json", CHAIN)
        self.assertEqual(again.nodes(), [node.core.address])
        self.assertEqual(AddressBook(self.folder / "nodes.json", "b2" * 32).nodes(), [], "another chain")
        (self.folder / "nodes.json").write_text("[" * 5000)
        self.assertEqual(AddressBook(self.folder / "nodes.json", CHAIN).nodes(), [])

    def test_no_full_node_is_an_answer_not_a_hang(self):
        finder = self.finder()
        port, _ = self.local(finder)
        with mock.patch.object(light_peer_client, "ANSWER_SECONDS", .2):
            finder_ask = finder.ask
            finder.ask = lambda route, payload=None: finder_ask(route, payload, timeout=.2)
            status, value = base.door_base.get(port, "/v1/status")
        self.assertEqual((status, value["error"]), (503, "core_observation_unavailable"))

    def test_the_node_with_the_longest_chain_is_preferred(self):
        low, high = self.node("low"), self.node("high")
        status = high.status
        high.status = lambda: {**status(), "head_height": 905}
        for order in ((low, high), (high, low)):
            found = self.finder(*order).search()
            self.assertEqual((found[0].port, found[1]), (high.core.address[1], 905))
            found[0].close()

    def test_what_is_not_a_full_node_for_this_chain(self):
        for name, change in (("chain", {"genesis": "b2" * 32}), ("starting", {"ready": False}),
                             ("plain", {"light_door": False}), ("liar", {"head_height": "900"})):
            node = self.node(name)
            status = node.status
            node.status = lambda status=status, change=change: {**status(), **change}
            with self.subTest(name):
                self.assertIsNone(FullNodeFinder(CHAIN, self.book(node, name=name + ".json")).search())

    def test_a_node_without_room_for_tickets_is_left(self):
        full, other = self.node("full"), self.node("other")
        full.light_door = base.LightDoor(0, clock=lambda: NOW)
        finder = self.finder(full)
        finder.start()
        self.assertTrue(finder.found.wait(5))
        finder.book.learn([other.core.address], private=True)
        offer = {"owner": MINER, "head_hash": base.HEAD, "done": []}
        for _ in range(light_peer_client.REFUSED_OFFERS):
            status, _ = finder.ask(light_peer_client.OFFER_ROUTE, offer)
            self.assertEqual(status, 503)
        self.assertEqual(finder.ask(light_peer_client.OFFER_ROUTE, offer)[0], 200)

    def test_a_node_that_stops_answering_is_left(self):
        slow, other = self.node("slow"), self.node("other")
        finder = self.finder(slow)
        finder.start()
        self.assertTrue(finder.found.wait(5))
        previous = finder.home()
        finder.book.learn([other.core.address], private=True)
        release = Event()
        self.addCleanup(release.set)
        slow.social = lambda payload: release.wait(20) and {}
        other.social = lambda payload: {"schema": "other"}
        self.assertEqual(finder.ask("/v1/social", {}, timeout=.3)[0], 503)
        self.assertIsNot(finder.home(), previous)
        self.assertEqual(finder.ask("/v1/social", {}), (200, {"schema": "other"}))

    def test_only_an_issuer_free_chain(self):
        with self.assertRaises(ValueError):
            FullNodeFinder("7fb1c946a860bba3202a2ff1624bc13eb957d6221a73b168dd216cd2ccdb870b", self.book())


class FullNode(PeerCase):
    def connect(self, node):
        connection = PeerConnection(*node.core.address)
        self.addCleanup(connection.close)
        return connection

    def test_long_questions_and_answers(self):
        node = self.node()
        blob = "".join(sha256(str(index).encode()).hexdigest() for index in range(6000))  # 384,000 characters
        node.planned_gold_submit = mock.Mock(side_effect=lambda payload: {"echo": payload["proof"][::-1]})
        status, value = self.connect(node).ask("/v1/planned-gold-submit", {"proof": blob})
        self.assertEqual((status, value), (200, {"echo": blob[::-1]}))
        self.assertEqual((node.light_peers._calls, node.light_peers._bytes), ({}, 0), "nothing is kept")

    def test_the_route_table_and_the_bounds(self):
        node = self.node()
        for name in ("reserve_owned_work", "work_peers", "owned_ticket_state", "retain_early_replica"):
            setattr(node, name, mock.Mock(return_value={"schema": "X"}))
        connection = self.connect(node)
        for route in (*LOCAL_OPERATIONS, "/v1/work-peers", "/v1/early-audit-replica", "/v1/submit-ticket", "/v1/x"):
            self.assertEqual(connection.ask(route, {}), (404, {"schema": "PGN_LIGHT_ERROR_V1", "error": "unknown_route"}))
        node.reserve_owned_work.assert_not_called()
        # Nobody is local there: the shared audit route answers, never the owner's.
        node.application_owned_work = True
        node.compact_audit_take = mock.Mock(return_value={"schema": "shared"})
        node.owned_compact_audit_take = mock.Mock(return_value={"schema": "owned"})
        self.assertEqual(connection.ask("/v1/compact-audit-take", {})[1], {"schema": "shared"})
        self.assertEqual(connection.ask("/v1/wallet-coin", {"x": "y" * 5000})[0], 413)
        self.assertEqual(connection.ask("/v1/wallet-coin", {"x": "y" * 50_000_000})[0], 413, "a deflated bomb")
        noise = "".join(sha256(str(index).encode()).hexdigest() for index in range(2000))
        self.assertEqual(connection.ask("/v1/wallet-coin", {"x": noise})[0], 413)
        deep = []
        for _ in range(40):
            deep = [deep]
        self.assertEqual(connection.ask("/v1/wallet-coin", deep)[1]["error"], "invalid_json")
        self.assertEqual(connection.ask("/v1/status", {})[1]["error"], "unexpected_body")

    def test_malformed_messages_are_answered_and_free_their_memory(self):
        lights = LightPeers(mock.Mock(light_door=object(), genesis=CHAIN, archive_free_gold=True))
        self.addCleanup(lights.stop)
        call, data = "ab" * 16, to_text(pack({})[0])
        good = {"call": call, "route": "/v1/planned-gold-submit", "part": 0, "parts": 3, "data": data}
        text = lambda payload: json.dumps({"id": "00" * 16, "route": "/v1/light", "payload": payload})  # noqa: E731
        for bad in ({}, {**good, "call": "x"}, {**good, "part": 3}, {**good, "part": 1}, {**good, "part": True},
                    {**good, "parts": 0}, {**good, "data": "!"}, {**good, "data": ""}, {**good, "more": 1},
                    {"call": call, "reply": 1}):
            with self.subTest(bad=bad), self.assertRaises(ValueError):
                lights.answer(1, "00" * 16, text(bad))
        self.assertEqual(lights._admit(1), (True, []))
        self.assertEqual(lights.answer(1, "00" * 16, text(good))[1]["received"], 0)
        with self.assertRaises(ValueError):
            lights.answer(1, "00" * 16, text({**good, "part": 2}))
        self.assertEqual((lights._calls, lights._bytes), ({}, 0))
        for index in range(20):
            lights.answer(1, "00" * 16, text({**good, "call": f"{index:032x}"}))
        self.assertEqual(len(lights._calls), light_frames.CALLS_PER_PEER)
        lights.neighbours([2])
        self.assertEqual((lights._calls, lights._bytes), ({}, 0), "gone with its connection")

    def test_light_miners_have_bounded_places_and_never_the_nodes_own_slots(self):
        node = self.node()
        node.light_peers.places = 1
        busy = Event()
        node.social = lambda payload: busy.wait(5) and {} or {}
        first = self.connect(node)
        self.assertEqual(first.ask("/v1/status")[0], 200)
        refused = mock.Mock()
        node.light_peers.offer(99, "00" * 16, "", refused)
        refused.assert_called_once_with(503, light_frames.error("light_places_full"))
        self.assertEqual(node.server.slots._value, node.server.slots._initial_value)
        asking = [Thread(target=first.ask, args=("/v1/social", {}), daemon=True) for _ in range(3)]
        for thread in asking:
            thread.start()
        sleep(.2)
        self.assertEqual(node.server.slots._value, node.server.slots._initial_value)
        busy.set()
        for thread in asking:
            thread.join(5)

    def test_a_miner_without_a_home_goes_before_a_young_spare(self):
        """Bench zero-doublon68 (22 Dec 2026): a node cut, the others full of spares less than a minute old, and a
        card stopped 23 s until its miner found a place."""
        nodes = [self.node(name) for name in ("first", "second")]
        homes, spares = [], []
        for node in nodes:
            node.light_peers.places, node.social, node.head_room = 2, lambda payload: {}, mock.Mock()
            homes.append(self.connect(node))
            self.assertEqual(homes[-1].ask("/v1/social", {})[0], 200)
            spares.append(self.connect(node))
            self.assertEqual(spares[-1].ask("/v1/status")[0], 200)
        # One that has a home and looks for a spare node takes no young spare's place.
        looking = FullNodeFinder(CHAIN, self.book(*nodes, name="looking.json"))
        looking._home = mock.Mock()
        self.assertIsNone(looking.search(first_contacts=False))
        self.assertFalse(any(spare.closed.is_set() for spare in spares))
        contact = mock.Mock(side_effect=AssertionError("a place comes before the first contacts, up to 25 s"))
        homeless = FullNodeFinder(CHAIN, self.book(*nodes, name="homeless.json"), first_contacts=[contact])
        connection, _ = homeless.search()
        self.addCleanup(connection.close)
        until = monotonic() + 5
        while not any(spare.closed.is_set() for spare in spares) and monotonic() < until:
            sleep(.02)
        self.assertEqual(sum(spare.closed.is_set() for spare in spares), 1, "one spare gave its place, not one a node")
        # Homes are never sent away, whoever asks.
        for node in nodes:
            node.light_peers._working.update(node.light_peers._peers)
        late = FullNodeFinder(CHAIN, self.book(*nodes, name="late.json"))
        self.assertIsNone(late.search(first_contacts=False))
        self.assertFalse(connection.closed.is_set() or any(home.closed.is_set() for home in homes))

    def test_an_unknown_route_takes_nobodys_place(self):
        node = self.node()
        node.light_peers.places = 1
        spare = self.connect(node)
        self.assertEqual(spare.ask("/v1/status")[0], 200)
        try:
            self.assertEqual(self.connect(node).ask("/v1/nothing")[0], 503)
        except PeerError:
            pass  # released before its answer was read
        self.assertFalse(spare.closed.is_set())

    def test_a_question_given_up_while_it_waited_is_not_executed(self):
        node, sent = self.node(), mock.Mock()
        lights = node.light_peers
        with mock.patch.object(lights, "answer") as answer:
            lights._slots.acquire()
            lights._serve(7, "00" * 16, "", sent, lights.clock() - light_frames.GIVEN_UP_SECONDS - 1)
        answer.assert_not_called()
        sent.assert_called_once_with(503, light_frames.error("work_queue_full"))

    def test_light_miners_leave_room_in_the_core_to_the_neighbours(self):
        import re
        text = (Path(light_frames.__file__).parents[3] / "wallet/riecoin-core-upstream-v2606/src/pgn"
                / "work_transport.h").read_text(encoding="utf-8")
        inbound = int(re.search(r"MAX_INBOUND_PEERS\{(\d+)\}", text).group(1))
        each = int(re.search(r"MAX_PER_PEER\{(\d+)\}", text).group(1))
        self.assertGreaterEqual(inbound - light_frames.MAX_LIGHT_PEERS, 32)
        # Every question Core takes from a Light Miner with a place has its slot: none is turned away at a new block.
        self.assertEqual(light_frames.CALLS_PER_PEER, each)
        self.assertEqual(light_frames.LIGHT_SLOTS, light_frames.MAX_LIGHT_PEERS * each)
        self.assertLess(light_peer_client.CHECK_SECONDS * 1.5, light_frames.QUIET_SECONDS)

    def test_a_light_miner_without_a_place_keeps_none_in_the_core(self):
        node = self.node()
        node.light_peers.places = 2
        kept = [self.connect(node) for _ in range(2)]
        for connection in kept:
            self.assertEqual(connection.ask("/v1/status")[0], 200)
        staying = node.core.call("getpgnworkpeers")
        third = self.connect(node)
        try:
            self.assertEqual(third.ask("/v1/status")[0], 503)
        except PeerError:
            pass  # the connection ended before the answer was read: the same to a Light Miner
        self.assertTrue(third.closed.wait(5))
        self.assertEqual(node.core.call("getpgnworkpeers"), staying)
        # One that asks nothing any more gives its place in the Core as well.
        now = monotonic()
        node.light_peers.clock = lambda: now + light_frames.QUIET_SECONDS + 1
        self.assertEqual(kept[0].ask("/v1/status")[0], 200)
        newcomer = self.connect(node)
        self.assertEqual(newcomer.ask("/v1/status")[0], 200)
        self.assertTrue(kept[1].closed.wait(5))
        self.assertEqual(len(node.core.call("getpgnworkpeers")), 2)

    def test_a_light_miner_is_no_neighbour_of_the_relay(self):
        node = self.node()
        connection = self.connect(node)
        connection.ask("/v1/status")
        (light,) = node.core.call("getpgnworkpeers")
        neighbour = PeerConnection(*node.core.address)  # it says HELLO and asks nothing: a full node
        self.addCleanup(neighbour.close)
        ids = node.core.call("getpgnworkpeers")
        self.assertEqual(len(ids), 2)
        others = [peer for peer in ids if peer != light]
        self.assertEqual(RoutedTransport(node.core, None, None, node.light_peers.neighbours).peers(), others)
        self.assertEqual(RoutedTransport(node.core, None, None).peers(), ids)
        real = gold_gateway_server.GoldGateway.work_neighbours
        self.assertEqual(real(node, node.core), others)
        payments = mock.Mock(signer=mock.Mock(rpc=node.core), gateway=mock.Mock(light_peers=node.light_peers), entry=None)
        asked = list(audit_payments.AuditPayments._network_peers(payments))
        self.assertEqual([item.args[1] for item in asked], others)

    def test_the_miner_refuses_at_once_what_neighbours_ask(self):
        node = self.node()
        self.connect(node).ask("/v1/status")
        (peer,) = node.core.call("getpgnworkpeers")
        node.core.offer(peer, b"\7" * 16, '{"id":"x","route":"/v1/planned-work","payload":{}}')
        number, identity, reply = node.core.replies.get(timeout=5)
        self.assertEqual((number, identity, reply["status"], reply["id"]), (peer, b"\7" * 16, 404, "07" * 16))

    def test_a_node_that_serves_no_light_miner(self):
        opted_out = self.node("out", gateway=self.door("out", serving=False), lights=False)
        self.assertEqual(self.connect(opted_out).ask("/v1/status"),
                         (404, {"schema": "PGN_LIGHT_ERROR_V1", "error": "capability_unavailable"}))

    def test_no_work_place(self):
        node = self.node(places=0)
        with mock.patch.object(light_peer_client, "CONNECT_SECONDS", .5), self.assertRaises(PeerError):
            PeerConnection(*node.core.address, timeout=.5)


@unittest.skipUnless(importlib.util.find_spec("cryptography"), "the local certificate needs cryptography")
class Program(PeerCase):
    """pgn-light-worker --serve-light, as Horizon starts it."""
    GENESIS = "551f12d3bf09cd5a48522b80be1846b2df42713422ef93602ceaf86aaa7437bd"

    @staticmethod
    def environment():
        """The packaged worker carries its modules; from the sources they are where this test found them."""
        return {**os.environ, "PYTHONPATH": os.pathsep.join(path for path in sys.path if path)}

    def launch(self, state, *arguments):
        process = subprocess.Popen([sys.executable, "-B", str(WORKER), "--serve-light", "--genesis", self.GENESIS,
                                    "--state-root", str(state), *arguments], stdin=subprocess.PIPE,
                                   stdout=subprocess.PIPE, stderr=subprocess.STDOUT, env=self.environment())
        self.addCleanup(process.stdout.close)
        self.addCleanup(process.wait, 10)
        self.addCleanup(process.kill)
        return process

    def get(self, state, path):
        """Asked again after a cut, as the miner does: like a full node's own, this server gives a connection
        two seconds to send its question, and a busy computer may take longer."""
        for last in (False, False, True):
            try:
                return self._get(state, path)
            except ConnectionError:
                if last:
                    raise

    def _get(self, state, path, wait=0):
        saved = json.loads((state / "light.json").read_text())
        self.assertEqual((saved["schema"], saved["genesis"]), ("PGN_HORIZON_LIGHT_LOCAL_V1", self.GENESIS))
        trust = ssl.create_default_context(cafile=str(state / "gateway-cert.pem"))
        connection = http.client.HTTPSConnection("127.0.0.1", saved["port"], timeout=10, context=trust)
        try:
            connection.connect()
            sleep(wait)
            connection.request("GET", path)
            reply = connection.getresponse()
            return reply.status, json.loads(reply.read())
        finally:
            connection.close()

    def test_start_answer_stop_and_start_again(self):
        node = self.node()
        head = {"schema": "PGN_LIGHT_STATUS_V1", "genesis": self.GENESIS, "head_hash": base.HEAD, "head_height": 900,
                "ready": True, "light_door": True}
        node.status = lambda: head
        state = self.folder / "light-gateway"
        state.mkdir()
        (state / "nodes.json").write_text(json.dumps({"schema": AddressBook.SCHEMA, "genesis": self.GENESIS,
                                                      "nodes": [[*node.core.address, 0]]}))
        with socket.socket() as taken:  # a second Horizon on this computer holds the usual port
            taken.bind(("127.0.0.1", 0))
            taken.listen()
            keys = []
            for _ in range(2):
                (state / "light.json").unlink(missing_ok=True)
                process = self.launch(state, "--port", str(taken.getsockname()[1]))
                until = monotonic() + 30
                while not (state / "light.json").exists() and process.poll() is None and monotonic() < until:
                    sleep(.05)
                self.assertTrue((state / "light.json").exists(), process.poll())
                self.assertEqual(self.get(state, "/v1/status"), (200, head))
                self.assertEqual(self.get(state, "/v1/work-peers")[1]["error"], "unknown_route")
                with self.assertRaises(ConnectionError):
                    self._get(state, "/v1/status", wait=2.6)
                keys.append((state / "gateway-cert.pem").read_bytes())
                process.stdin.write(b"stop\n")
                process.stdin.flush()
                self.assertEqual(process.wait(15), 0, "a clean end")
        self.assertEqual(keys[0], keys[1], "one certificate, kept")

    def test_the_key_is_ready_on_a_first_start_and_never_replaced(self):
        state, calls = self.folder / "light-worker", []

        def provider(wallet, operation, argument, data=b""):
            calls.append(operation)
            if operation == "--create-key":
                Path(argument).write_bytes(b"protected")
            return "tpgn1" + "q" * 38 if operation == "--public-address" else MINER
        with mock.patch.object(light_local_gateway.Wallet, "local", provider):
            light_local_gateway.ready_key(state, self.GENESIS)
            self.assertEqual(calls.count("--create-key"), 1)
            calls.clear()
            light_local_gateway.ready_key(state, self.GENESIS)
            self.assertEqual(calls, [], "an existing key is left alone")

        def refused(*_):
            raise light_local_gateway.WalletError("no provider")
        with mock.patch.object(light_local_gateway.Wallet, "local", refused), self.assertLogs(level="WARNING"):
            light_local_gateway.ready_key(self.folder / "other", self.GENESIS)

    def test_no_file_before_a_full_node_answers(self):
        state = self.folder / "alone"
        process = self.launch(state)
        sleep(4)
        self.assertIsNone(process.poll())
        self.assertFalse((state / "light.json").exists())
        process.stdin.close()  # Horizon is gone
        self.assertEqual(process.wait(15), 0)

    def test_an_older_chain_is_refused(self):
        process = subprocess.run([sys.executable, "-B", str(WORKER), "--serve-light", "--genesis",
                                  "7fb1c946a860bba3202a2ff1624bc13eb957d6221a73b168dd216cd2ccdb870b", "--state-root",
                                  str(self.folder)], capture_output=True, timeout=30, env=self.environment())
        self.assertEqual(process.returncode, 2, process.stderr)


@unittest.skipUnless(CORE, "PGN_TEST_CORE names the packaged Core (pgn-core)")
class RealCore(PeerCase):
    """The same conversation through the packaged Core, alone in a throwaway folder: loopback only, no peer."""

    def core(self, *arguments):
        folder = tempfile.mkdtemp(prefix="pgn-light-core-")
        ports = []
        for _ in range(2):
            with socket.socket() as probe:
                probe.bind(("127.0.0.1", 0))
                ports.append(probe.getsockname()[1])
        process = subprocess.Popen([CORE, f"-datadir={folder}", "-testnet=1", "-server=1", f"-rpcport={ports[0]}",
                                    f"-bind=127.0.0.1:{ports[1]}", "-listen=1", "-connect=0", "-dnsseed=0", "-fixedseeds=0",
                                    "-listenonion=0", "-natpmp=0", "-disablewallet=1", "-printtoconsole=0", *arguments])

        def close():
            process.kill()
            process.wait(10)
            shutil.rmtree(folder, ignore_errors=True)
        self.addCleanup(close)
        until = monotonic() + 60
        while monotonic() < until:
            try:
                rpc = CoreRpc(ports[0], next(Path(folder).rglob(".cookie")), CHAIN, "")
                rpc.call("getblockcount")
                return rpc, ("127.0.0.1", ports[1])
            except (OSError, RuntimeError, ValueError, StopIteration):
                sleep(.2)
        self.fail("The Core did not start")

    def test_a_ticket_through_the_real_core(self):
        rpc, address = self.core("-pgnworkp2p=1")
        door = self.door("node")
        door.light_peers = LightPeers(door)
        door.work_signer = mock.Mock(rpc=rpc)
        server = gold_gateway_server.GoldGatewayServer(door, mock.Mock(), 0, 2)
        self.addCleanup(server.server_close)
        stop = Event()
        thread = Thread(target=server._poll_native_work, args=(stop,), daemon=True)
        thread.start()
        self.addCleanup(thread.join, 5)
        self.addCleanup(stop.set)
        started = monotonic()
        finder = FullNodeFinder(CHAIN, AddressBook(self.folder / "nodes.json", CHAIN), [lambda: [address]])
        self.addCleanup(finder.stop)
        finder.start()
        _, client = self.local(finder)
        self.assertTrue(finder.found.wait(10))
        self.ticket(client)
        self.assertLess(monotonic() - started, 5)
        self.assertEqual(self.held(door).owner, MINER)
        blob = "".join(sha256(str(index).encode()).hexdigest() for index in range(6000))
        door.planned_gold_submit = lambda payload: {"echo": payload["proof"][::-1]}
        for _ in range(3):  # several messages in a row on one connection
            self.assertEqual(finder.ask("/v1/planned-gold-submit", {"proof": blob}), (200, {"echo": blob[::-1]}))
        peers = rpc.call("getpeerinfo", [])
        self.assertEqual([(peer["subver"], peer["inbound"]) for peer in peers], [("/PGN Light Miner:1/", True)])
        self.assertEqual(door.light_peers.neighbours(rpc.call("getpgnworkpeers", [])), [])
        self.assertEqual(rpc.call("listbanned", []), [])

    def test_the_first_contacts_come_from_the_core_itself(self):
        """The Core is only read: no peer, no header, no block, and it is gone at the end."""
        state, real = [], CoreRpc.call

        def watched(rpc, method, *given):
            if method == "stop":
                chain = real(rpc, "getblockchaininfo", [])
                state.append((chain["blocks"], chain["headers"], real(rpc, "getconnectioncount", []),
                              real(rpc, "getnetworkinfo", [])["networkactive"]))
            return real(rpc, method, *given)
        patch = mock.patch.object(CoreRpc, "call", watched)
        patch.start()
        self.addCleanup(patch.stop)
        started = monotonic()
        nodes = light_peer_client.core_first_contacts(CORE)
        self.assertEqual(state, [(0, 0, 0, False)])
        self.assertLess(monotonic() - started, 20)
        self.assertTrue(nodes)
        self.assertTrue(all(0 < port < 65536 for _, port in nodes))


class SpareRecovery(PeerCase):
    def test_expired_exclusion_is_retried_while_the_home_stays_ready(self):
        now = [1000.0]
        finder = FullNodeFinder(CHAIN, mock.Mock(), clock=lambda: now[0])
        home = mock.Mock(host="home", port=1)
        home.closed.is_set.return_value = False
        previous = mock.Mock(host="previous", port=2)
        finder._home = previous
        finder._spare = home
        finder.leave(previous, avoid=True)
        self.assertIs(finder.home(), home)
        seen = []
        recovered = mock.Mock(host="previous", port=2)

        def search(*, known, first_contacts):
            seen.append(set(known))
            return None if ("previous", 2) in known else (recovered, 20)

        finder.search = search
        finder._keep_spare(home)
        self.assertIsNone(finder._spare)
        now[0] += light_peer_client.AVOID_SECONDS
        finder._keep_spare(home)
        self.assertEqual(seen, [{("home", 1), ("previous", 2)}, {("home", 1)}])
        self.assertIs(finder._spare, recovered)
        self.assertIs(finder.home(), home)

    def test_disconnect_during_spare_search_does_not_restore_an_excluded_node(self):
        finder = FullNodeFinder(CHAIN, mock.Mock())
        home = mock.Mock(host="home", port=1)
        finder._home = home
        stale = mock.Mock(host="gone", port=2)

        def search(*, known, first_contacts):
            finder.leave(mock.Mock(host="gone", port=2), avoid=True)
            return stale, 21

        finder.search = search
        finder._keep_spare(home)
        self.assertIsNone(finder._spare)
        stale.close.assert_called_once_with()


class Wire(unittest.TestCase):
    def test_the_light_frame_is_recognized_only_in_its_own_form(self):
        own = json.dumps({"id": "ab" * 16, "route": "/v1/light", "payload": {}}, separators=(",", ":"))
        self.assertTrue(is_light_frame(own))
        for other in (own.replace("/v1/light", "/v1/status"), " " + own, None, '{"v":1,"t":"inv"}'):
            self.assertFalse(is_light_frame(other))

    def test_addresses(self):
        entry = lambda network, raw: (b"\0" * 4 + b"\1" + bytes([network, len(raw)]) + raw + b"\x7b\x51")  # noqa: E731
        payload = bytes([4]) + entry(1, b"\x09\x09\x09\x09") + entry(4, b"\1" * 32) + entry(2, b"\x20\x01" + b"\0" * 13
                  + b"\1") + entry(1, b"\x09\x09\x09\x08")
        self.assertEqual(read_addresses("addrv2", payload),
                         [("9.9.9.9", 31569), ("2001::1", 31569), ("9.9.9.8", 31569)])
        old = b"\1" + b"\0" * 12 + b"\0" * 10 + b"\xff\xff\x09\x09\x09\x09" + b"\x7b\x51"
        self.assertEqual(read_addresses("addr", old), [("9.9.9.9", 31569)])
        for bad in (b"", b"\2" + entry(1, b"\1\2\3\4"), b"\xfd\xff\xff"):
            with self.assertRaises(ValueError):
                read_addresses("addrv2", bad)

    def test_a_node_of_the_internet_cannot_point_at_the_home_network(self):
        with tempfile.TemporaryDirectory() as folder:
            book = AddressBook(Path(folder) / "nodes.json", CHAIN)
            book.learn([("192.168.1.5", 80), ("127.0.0.1", 80), ("9.9.9.9", 31569)])
            self.assertEqual(book.nodes(), [("9.9.9.9", 31569)])
            book.learn([("9.9.%d.%d" % divmod(index, 250), 31569) for index in range(1000)])
            self.assertLessEqual(len(book.nodes()), light_peer_client.BOOK_LIMIT)

    def test_the_network_is_the_packaged_cores(self):
        """A testnet restarted under another network magic must not leave the Light Miner knocking in vain."""
        import re
        source = (Path(light_frames.__file__).parents[3] / "wallet/riecoin-core-upstream-v2606/src/pgn"
                  / "testnet_definition.h").read_text(encoding="utf-8")
        magic = re.search(r"return \{genesis,id,\{((?:0x[0-9a-f]{2},?){4})\}", source).group(1)
        self.assertEqual(bytes(int(value, 16) for value in magic.split(",")), TESTNET_MAGIC)

    def test_no_address_is_written_in_the_engine(self):
        """Tasks 81 and 82: the Light Miner's modules name no machine but this one."""
        import re
        gold = Path(light_frames.__file__).parent
        for name in ("light_frames.py", "light_peer_client.py", "light_local_gateway.py"):
            text = (gold / name).read_text(encoding="utf-8")
            found = set(re.findall(r"\b\d{1,3}(?:\.\d{1,3}){3}\b", text)) - {"127.0.0.1", "0.0.0.0"}
            self.assertEqual(found, set(), name)
            self.assertNotRegex(text, r"https?://|:8443|wizz|duckdns")


class Options(unittest.TestCase):
    """Every full node of the application answers Light Miners: there is no setting (Alex, 17 Dec 2026)."""
    ISSUER_FREE = "551f12d3bf09cd5a48522b80be1846b2df42713422ef93602ceaf86aaa7437bd"

    def gateway_of(self, *extra):
        """The gateway main() builds, over a Core that has everything."""
        built = {}

        class Server:
            def __init__(self, gateway, *_args, **_options):
                built["gateway"] = gateway

            __enter__ = lambda self: self
            __exit__ = lambda self, *_: None

            def serve_forever(self, poll_interval):
                pass

        helps = "successor_plan successor_approvals gold_rosettes early_gold_audits assigned_ticket branch_availability"
        authority = mock.Mock(script="0014" + "aa" * 20)
        rpc = mock.Mock()
        rpc.call.side_effect = lambda method, *_: {"help": helps, "listwallets": ["horizon-work"]}.get(method)
        assignments = mock.Mock()
        with tempfile.TemporaryDirectory() as folder, \
                mock.patch.object(gold_gateway_server, "CoreRpc", return_value=rpc), \
                mock.patch.object(gold_gateway_server, "CoreEarlyAuditIssuer", return_value=authority), \
                mock.patch.object(gold_gateway_server, "OpenTicketAssignments", return_value=assignments), \
                mock.patch.object(gold_gateway_server, "GoldGateway"), \
                mock.patch.object(gold_gateway_server, "EarlyGoldChallengeBroker"), \
                mock.patch.object(gold_gateway_server, "ChallengeStore"), \
                mock.patch.object(gold_gateway_server, "FirstGoldLeaseHandover"), \
                mock.patch.object(gold_gateway_server, "renew_owned_certificate", return_value=False), \
                mock.patch.object(gold_gateway_server.ssl, "SSLContext"), \
                mock.patch.object(gold_gateway_server, "Thread"), \
                mock.patch.object(gold_gateway_server, "GoldGatewayServer", Server), \
                mock.patch("relay_open_audits.production_open_audit_options", return_value={}):
            gold_gateway_server.GoldGateway.return_value = made = mock.Mock(light_door=None, light_peers=None)
            gold_gateway_server.main(["--genesis", self.ISSUER_FREE, "--rpc-port", "1", "--cookie", "c", "--state-root",
                                      folder, "--tls-cert", "a", "--tls-key", "b", "--port", "1", "--early-audit-wallet",
                                      "horizon-work", "--early-audit-address", "pgn1x", *extra])
            self.assertIs(built["gateway"], made)
        return made

    def test_on_for_every_full_node(self):
        made = self.gateway_of("--owned")
        self.assertIsNotNone(made.light_door)
        self.assertIsInstance(made.light_peers, LightPeers)

    def test_no_option_turns_it_on_or_off(self):
        for option in ("--light-miners", "--light-door"):
            with self.assertRaises(SystemExit), mock.patch("sys.stderr"):
                self.gateway_of("--owned", option)

    def test_a_gateway_that_is_not_the_applications_is_left_as_it_was(self):
        made = self.gateway_of()
        self.assertIsNone(made.light_door)
        self.assertIsNone(made.light_peers)


if __name__ == "__main__":
    unittest.main()
