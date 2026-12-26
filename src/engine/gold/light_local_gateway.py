"""The Light Miner's own gateway, on its own computer (pgn-light-worker --serve-light).

The miner, the wallet and Horizon's pages ask a gateway over HTTPS, as a full node's do. A Light Miner
has no node, so this one answers them on 127.0.0.1 only, and passes each question to the full node that
light_peer_client found on the peer-to-peer network. It keeps no chain and signs nothing. Nobody else can
reach it, and no address of a full node is written in Horizon (tasks 81 and 82).
"""

import argparse
from http import HTTPStatus
import json
import logging
import os
from pathlib import Path
import ssl
import sys
from threading import Event, Lock, Thread
from time import monotonic
from types import SimpleNamespace

from gold_chain_rules import rules_for
from gold_gateway_server import _HeadRoom, _PooledTlsServer, _local_certificate, renew_owned_certificate
from light_frames import STATUS_NEXT
from light_wallet_worker import Wallet, WalletError
from light_work_client import PUSHED_FRESH_SECONDS
from light_peer_client import AddressBook, FullNodeFinder, light_gateway_contacts
from loopback_http import GET_OPERATIONS, LIGHT_MINER_ROUTES, POST_OPERATIONS, _Handler
from pgn_session import atomic_bytes


SCHEMA = "PGN_HORIZON_LIGHT_LOCAL_V1"
DESCRIPTOR = "light.json"
DEFAULT_PORT = 30331
WATCH_RETRY_SECONDS = 5.0


class RemoteGateway:
    """The full node's operations, as this computer's handler looks them up: each one asks the full node."""
    archive_free_gold = True
    light_door = True  # the full node decides; its refusal comes back as it is

    def __init__(self, finder):
        self.finder, self.genesis = finder, finder.genesis
        for route in LIGHT_MINER_ROUTES:
            operation = GET_OPERATIONS.get(route) or POST_OPERATIONS[route]
            # One operation serves two routes (the ticket atlas, whole or of a range): the payload tells them apart.
            setattr(self, operation, self._asker(GET_OPERATIONS, POST_OPERATIONS, operation))
        self._ask_status, self.status = self.status, self._last_status
        self.tip_listeners, self._pushed = [], (None, 0.0)  # (the node's last status, when it came)

    def _last_status(self):
        """GET /v1/status: the full node's last word while its status-next question is open, no exchange then."""
        status, at = self._pushed
        return (200, dict(status)) if status is not None and monotonic() - at <= PUSHED_FRESH_SECONDS else self._ask_status()

    def watch_head(self, stop):
        """Keep one status-next question open with the full node, for every program of this computer. Bench
        zero-doublon60 (21 Dec 2026): this gateway could not pass the question on, each Light Miner fell back to
        /v1/status, 58 % of all its requests."""
        status = None
        while not stop.is_set():
            if status is None:
                code, value = self._ask_status()
            else:
                code, value = self.finder.ask(STATUS_NEXT, {"after": status["head_hash"]})
            if code != 200 or value.get("status_next") is not True or type(value.get("head_hash")) is not str:
                status, self._pushed = None, (None, 0.0)  # an older node, or none now: /v1/status as before
                stop.wait(WATCH_RETRY_SECONDS)
                continue
            moved = status is not None and value["head_hash"] != status["head_hash"]
            status, self._pushed = value, (value, monotonic())
            if moved:
                for wake in list(self.tip_listeners):
                    wake()

    def _asker(self, reads, writes, operation):
        read = next((route for route, name in reads.items() if name == operation and route in LIGHT_MINER_ROUTES), None)
        write = next((route for route, name in writes.items() if name == operation and route in LIGHT_MINER_ROUTES), None)
        return lambda *payload: self.finder.ask(write, payload[0]) if payload else self.finder.ask(read)


class _LightHandler(_Handler):
    def _invoke(self, operation, *args):
        status, value = operation(*args)
        self._send_json(HTTPStatus(status), value)


class LightLocalServer(_PooledTlsServer):
    public_routes = LIGHT_MINER_ROUTES
    allow_reuse_address = sys.platform != "win32"  # on Windows it would let two programs share the port

    def __init__(self, gateway, tls, port=0, workers=16):
        self.gateway, self.tls = gateway, tls
        self._closing = Event()  # before the port: a port already taken closes this server at once (bind)
        super().__init__(("127.0.0.1", port), _LightHandler)
        self._pool(workers, "light-gateway")
        self.head_room = _HeadRoom(self, gateway)
        Thread(target=gateway.watch_head, args=(self._closing,), name="light-head-watch", daemon=True).start()

    def head_status(self):
        return self.gateway.status()

    def server_close(self):
        self._closing.set()
        super().server_close()


def provision_certificate(state):
    """This computer's own certificate for 127.0.0.1, made once and renewed with the same key."""
    from cryptography.hazmat.primitives import serialization
    from cryptography.hazmat.primitives.asymmetric import ec
    from datetime import datetime, timezone

    certificate, key_file = state / "gateway-cert.pem", state / "gateway-key.pem"
    if any(path.is_symlink() for path in (certificate, key_file)):
        raise ValueError("The local certificate must stay in the application data directory")
    if key_file.exists():
        key = serialization.load_pem_private_key(key_file.read_bytes(), password=None)
    else:
        key = ec.generate_private_key(ec.SECP256R1())
        atomic_bytes(key_file, key.private_bytes(serialization.Encoding.PEM, serialization.PrivateFormat.PKCS8,
                                                 serialization.NoEncryption()), replace=False)
        certificate.unlink(missing_ok=True)
    if not certificate.exists():
        atomic_bytes(certificate, _local_certificate(key, datetime.now(timezone.utc)), replace=False)
    renew_owned_certificate(SimpleNamespace(owned=True, state_root=state, tls_cert=certificate, tls_key=key_file))
    return certificate, key_file


def ready_key(state, genesis):
    """The key the miner signs with, created on a first start: a full node's gateway does the same, so nothing
    is left for the user to prepare before mining."""
    wallet = Wallet(state, Path(sys.executable).absolute().parent.parent, genesis)
    if wallet.vault.is_file():
        return
    try:
        state.mkdir(parents=True, exist_ok=True)
        wallet.identity(create=True)
    except (OSError, WalletError):
        logging.warning("The Light Miner's protected key could not be created: the Wallet tab can create it")


def bind(gateway, tls, port):
    """The usual port when it is free, another one otherwise (a second Horizon on this computer)."""
    try:
        return LightLocalServer(gateway, tls, port)
    except OSError:
        return LightLocalServer(gateway, tls, 0)


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--genesis", required=True)
    parser.add_argument("--state-root", type=Path, required=True)
    parser.add_argument("--port", type=int, default=DEFAULT_PORT)
    parser.add_argument("--core", type=Path, help="The packaged Core: it names the first contacts of the network")
    parser.add_argument("--peers-file", type=Path, help="The address book of this computer's own full node, if any")
    parser.add_argument("--protected-work-state", type=Path,
                        help="Where the Light Miner's protected key is kept: created here on the first start")
    config = parser.parse_args(argv)
    if not 0 <= config.port < 65536 or not config.state_root.is_absolute():
        parser.error("Invalid local gateway settings")
    if not rules_for(config.genesis).self_reservation:
        parser.error("A Light Miner finds its full node by itself on an issuer-free chain only")
    config.state_root.mkdir(parents=True, exist_ok=True)
    descriptor = config.state_root / DESCRIPTOR
    certificate, key = provision_certificate(config.state_root)
    tls = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    tls.minimum_version = ssl.TLSVersion.TLSv1_2
    tls.load_cert_chain(certificate, key)
    corpus_enabled = config.protected_work_state is not None and os.environ.get('PGN_CORPUS_MINER') != '0'
    corpus_stop = Event() if corpus_enabled else None
    corpus_start_lock = Lock() if corpus_enabled else None
    corpus_started = False

    def start_corpus():
        nonlocal corpus_started
        with corpus_start_lock:
            if corpus_started or corpus_stop.is_set():
                return
            corpus_started = True

        def share():
            from extra_corpus_miner import RetainedMinerReports
            from extra_corpus_sharing import share_light_corpus
            reports = RetainedMinerReports(config.genesis, (config.protected_work_state,))
            share_light_corpus(finder, reports, corpus_stop)

        Thread(target=share, name='light-extra-corpus', daemon=True).start()

    finder = FullNodeFinder(config.genesis, AddressBook(config.state_root / "nodes.json", config.genesis),
                            light_gateway_contacts(config.core, config.peers_file),
                            corpus_available=start_corpus if corpus_enabled else None)
    with bind(RemoteGateway(finder), tls, config.port) as server:
        def until_horizon_closes():
            if sys.stdin.buffer.readline(32) in (b"", b"stop\n"):
                server.shutdown()

        def announce():
            # Horizon and its miner read this file: it exists once a full node has answered, never before.
            finder.found.wait()
            atomic_bytes(descriptor, json.dumps({"schema": SCHEMA, "genesis": config.genesis,
                                                 "port": server.server_port}).encode("ascii") + b"\n", replace=True)

        for work in (until_horizon_closes, announce):
            Thread(target=work, daemon=True).start()
        finder.start()
        if config.protected_work_state is not None:
            ready_key(config.protected_work_state, config.genesis)
        try:
            server.serve_forever(poll_interval=.2)
        except KeyboardInterrupt:
            pass
        finally:
            if corpus_stop is not None:
                corpus_stop.set()
            finder.stop()
    return 0
