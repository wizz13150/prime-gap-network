"""Bounded authenticated loopback Core transport; credentials never enter events."""
from pathlib import Path
from collections import deque
from decimal import Decimal
import base64
import http.client
import json
import urllib.parse
import threading
import socket
import time

# A block holds at most 2,000,000 bytes, but getblock 2 answers with text: each byte takes two characters and comes four
# times (asm, desc and hex of the output, hex of the transaction). Measured on 400 real blocks (23 Dec 2026): 7.75
# characters a byte, 15.8 MB for a full block. At 4 MiB, a block of 77 tickets stopped the audits of every node for good
# (bench zero-doublon76, 23 Dec 2026): twice the need.
MAX_REPLY_BYTES = 32 * 1024 * 1024

class CoreRpcError(RuntimeError):
    def __init__(self, code, message):
        self.code = code
        super().__init__(str(message)[:500])

class CoreRpcUnavailable(RuntimeError):
    """An HTTP overload reply; the caller decides whether its operation can retry."""
    def __init__(self, status):
        self.status = status
        super().__init__("Local Core temporarily unavailable (HTTP " + str(status) + ")")

class CoreRpc:
    maximum_idle_connections = 8
    maximum_idle_seconds = 10

    def __init__(self, port, cookie, genesis, wallet, *, exact_amounts=False):
        if type(port) is not int or not 0 < port < 65536:
            raise ValueError("Invalid local Core port")
        self.port = port
        self.cookie, self.genesis, self.wallet = Path(cookie), genesis, wallet
        self._parse_amount = Decimal if exact_amounts else float
        self._connections = set()
        self._idle = []
        self._generation = 0
        self._lock = threading.Lock()
        self._active_calls = {}
        self._recent_calls = deque(maxlen=32)

    def timing_snapshot(self):
        """Bounded method timings only: never arguments, results or credentials."""
        with self._lock:
            now = time.monotonic()
            active = [dict(method=method, seconds=max(0.0, now-started))
                      for method, started in list(self._active_calls.values())[:8]]
            return dict(active=active, recent=list(self._recent_calls)[-8:])

    def _take_connection(self):
        with self._lock:
            connection = None
            while self._idle:
                candidate, since = self._idle.pop()
                if time.monotonic() - since < self.maximum_idle_seconds:
                    connection = candidate
                    break
                candidate.close()
            if connection is None:
                connection = http.client.HTTPConnection("127.0.0.1", self.port, timeout=30)
            self._connections.add(connection)
            return connection, self._generation

    def _return_connection(self, connection, generation, reusable):
        with self._lock:
            self._connections.discard(connection)
            if reusable and generation == self._generation and len(self._idle) < self.maximum_idle_connections:
                self._idle.append((connection, time.monotonic()))
                return
        connection.close()

    def call(self, method, params=None, wallet=False):
        if self.cookie.stat().st_size > 4096:
            raise ValueError("RPC credential file exceeds budget")
        with self.cookie.open('rb') as stream:
            cookie = stream.read(4097)
        if len(cookie) > 4096:
            raise ValueError("RPC credential file exceeds budget")
        endpoint = "/wallet/" + urllib.parse.quote(self.wallet, safe="") if wallet else "/"
        body = json.dumps(dict(jsonrpc="2.0", id="horizon-worker", method=method, params=params or [])).encode()
        connection, generation = self._take_connection()
        reusable = False
        began, returned, rpc_error = time.monotonic(), False, None
        with self._lock:
            self._active_calls[connection] = (method[:64], began)
        try:
            with self._lock:
                if generation != self._generation:
                    raise RuntimeError("Local Core request was cancelled before dispatch")
            connection.request("POST", endpoint, body, {"Authorization": "Basic " + base64.b64encode(cookie.strip()).decode(), "Content-Type": "application/json"})
            response = connection.getresponse()
            raw = response.read(MAX_REPLY_BYTES + 1)
            status = response.status
            if len(raw) > MAX_REPLY_BYTES:
                raise ValueError("Core reply exceeds worker budget")
            if status in (401, 403):
                raise RuntimeError("Local Core authentication refused")
            if status in (429, 503):
                raise CoreRpcUnavailable(status)
            reply = json.loads(raw, parse_float=self._parse_amount)
            if reply.get("id") != "horizon-worker":
                raise ValueError("Core reply identity mismatch")
            reusable = not response.will_close
            if reply.get("error"):
                rpc_error = reply["error"].get("code")
                raise CoreRpcError(reply["error"].get("code"), reply["error"].get("message", "Core request refused"))
            if status != 200 or "result" not in reply:
                reusable = False
                raise RuntimeError("Local Core response unavailable")
            returned = True
            return reply["result"]
        finally:
            # Never replay an RPC after a broken connection: it may already
            # have created a key or submitted a block before the reply was lost.
            try:
                self._return_connection(connection, generation, reusable)
            finally:
                with self._lock:
                    self._active_calls.pop(connection, None)
                    self._recent_calls.append(dict(method=method[:64], seconds=max(0.0,time.monotonic()-began),
                                                   returned=returned, rpc_error_code=rpc_error))

    def audit_snapshot(self, requests):
        from horizon_audit_snapshot import read_snapshot
        return read_snapshot(self, requests, self.genesis)

    def cancel_all(self):
        with self._lock:
            self._generation += 1
            active = list(self._connections) + [item[0] for item in self._idle]
            self._idle.clear()
        for connection in active:
            try:
                if connection.sock is not None:
                    connection.sock.shutdown(socket.SHUT_RDWR)
            except OSError:
                pass
            connection.close()

    def verify(self):
        if self.call("getblockhash", [0]) != self.genesis:
            raise ValueError("Core genesis differs from paired network")
        return self.call("getpgnstate")
