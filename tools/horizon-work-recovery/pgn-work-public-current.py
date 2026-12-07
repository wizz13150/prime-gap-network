"""Exercise the existing relay with native P2P and the bounded Light HTTP protocol."""
import asyncio
import json
import os
import sys
from contextlib import suppress
from http import HTTPStatus
from pathlib import Path
import re
import ssl
import time
from collections import Counter


class Journal:
    """Relay log next to this script: one line per refusal or gateway error, and a count every 10 minutes.

    Before 7 Dec 2026 the relay wrote nothing, so refusals and gateway failures were invisible (review CO).
    At most 200 detail lines per 10 minutes, then counts only; the file rolls over at 5 MB (one old copy kept).
    """
    PERIOD, LINES, SIZE = 600, 200, 5 * 1024 * 1024

    def __init__(self, path):
        self.path, self.counts, self.lines = path, Counter(), 0
        self.next = time.monotonic() + self.PERIOD

    def write(self, line):
        try:
            if self.path.exists() and self.path.stat().st_size > self.SIZE:
                os.replace(self.path, self.path.with_name(self.path.name + ".1"))
            with self.path.open("a", encoding="utf-8") as f:
                f.write(time.strftime("%Y-%m-%d %H:%M:%S ") + line + "\n")
        except OSError:
            pass

    def note(self, kind, method="", path="", detail=""):
        self.counts[kind] += 1
        if kind != "ok" and self.lines < self.LINES:
            self.lines += 1
            self.write(" ".join(part for part in (kind, method, path, detail) if part))
        if time.monotonic() >= self.next:
            self.write("bilan 10 min : " + ", ".join(f"{k} {v}" for k, v in sorted(self.counts.items())))
            self.counts, self.lines, self.next = Counter(), 0, time.monotonic() + self.PERIOD


JOURNAL = Journal(Path(__file__).with_name("relais-public.log"))


async def close(writer):
    writer.close()
    with suppress(OSError, asyncio.TimeoutError):
        await asyncio.wait_for(writer.wait_closed(), 2)


async def pipe(reader, writer):
    while data := await asyncio.wait_for(reader.read(64 * 1024), 300):
        writer.write(data)
        await asyncio.wait_for(writer.drain(), 5)
    if writer.can_write_eof():
        writer.write_eof()


def singleton(headers, key, required=False):
    items = headers.get(key, [])
    if len(items) > 1 or (required and not items):
        raise ValueError("Invalid header cardinality")
    return items[0] if items else ""


class Relay:
    def __init__(self, p2p_port, work_port, ca, client_host, routes):
        self.p2p_port, self.work_port = p2p_port, work_port
        self.client_host, self.routes = client_host, routes
        self.certificate = ssl.create_default_context(cafile=str(ca))
        self.light_slots = asyncio.BoundedSemaphore(16)
        self.peer_slots = asyncio.BoundedSemaphore(125)

    async def http_error(self, writer, code):
        body = b'{"error":"invalid_public_work_request"}'
        writer.write(f"HTTP/1.0 {code} {HTTPStatus(code).phrase}\r\nContent-Type: application/json\r\nContent-Length: {len(body)}\r\nConnection: close\r\n\r\n".encode() + body)
        with suppress(OSError, asyncio.TimeoutError):
            await asyncio.wait_for(writer.drain(), 2)

    async def work(self, prefix, reader, writer):
        if self.light_slots.locked():
            JOURNAL.note("refus-503-plein")
            return await self.http_error(writer, 503)
        async with self.light_slots:
            method = path = ""
            try:
                raw = prefix + await asyncio.wait_for(reader.readuntil(b"\r\n\r\n"), 2)
                first, *fields = raw[:-4].decode("ascii").split("\r\n")
                method, path, version = first.split(" ")
                allowed = self.routes.get((method, path))
                if allowed is None or version not in ("HTTP/1.0", "HTTP/1.1"):
                    JOURNAL.note("refus-404", method, path)
                    return await self.http_error(writer, 404)
                headers = {}
                for line in fields:
                    key, value = line.split(":", 1)
                    if not re.fullmatch(r"[A-Za-z0-9-]+", key) or not re.fullmatch(r"[\x20-\x7e]*", value):
                        raise ValueError("Invalid header")
                    headers.setdefault(key.lower(), []).append(value.strip())
                if singleton(headers, "host", True).lower() != self.client_host:
                    raise ValueError("Invalid host")
                if any(key in headers for key in ("transfer-encoding", "upgrade", "proxy-authorization")):
                    raise ValueError("Unsupported HTTP framing")
                length = singleton(headers, "content-length", method == "POST")
                if not re.fullmatch("[0-9]{1,9}", length or "0") or int(length or 0) > allowed:
                    JOURNAL.note("refus-413", method, path, length)
                    return await self.http_error(writer, 413)
                if method == "POST" and singleton(headers, "content-type", True) != "application/json":
                    JOURNAL.note("refus-415", method, path)
                    return await self.http_error(writer, 415)
                body = await asyncio.wait_for(reader.readexactly(int(length or 0)), 3)
            except (ValueError, UnicodeError, asyncio.IncompleteReadError, asyncio.LimitOverrunError, asyncio.TimeoutError) as error:
                JOURNAL.note("refus-400", method, path, f"{type(error).__name__}: {error}"[:160])
                return await self.http_error(writer, 400)
            try:
                source, upstream = await asyncio.wait_for(asyncio.open_connection(
                    "127.0.0.1", self.work_port, ssl=self.certificate, server_hostname="127.0.0.1"), 3)
            except (OSError, asyncio.TimeoutError) as error:
                JOURNAL.note("passerelle-injoignable", method, path, type(error).__name__)
                return await self.http_error(writer, 502)
            try:
                request = f"{method} {path} HTTP/1.1\r\nHost: 127.0.0.1:{self.work_port}\r\nAccept: application/json\r\nConnection: close\r\n"
                if method == "POST":
                    request += f"Content-Type: application/json\r\nContent-Length: {len(body)}\r\n"
                upstream.write(request.encode("ascii") + b"\r\n" + body)
                await asyncio.wait_for(upstream.drain(), 4)
                first = await asyncio.wait_for(source.read(64 * 1024), 300)
                status = first[9:12].decode("ascii", "replace") if first.startswith(b"HTTP/1.") else "?"
                if not first:
                    JOURNAL.note("passerelle-muette", method, path)
                else:
                    if status.startswith("2"):
                        JOURNAL.note("ok", method, path)
                    else:
                        # The gateway's own reason (its JSON error), so a refusal can be understood from the log.
                        reason = first.partition(b"\r\n\r\n")[2][:200].decode("utf-8", "replace").replace("\n", " ")
                        JOURNAL.note(f"passerelle-{status}", method, path, reason)
                    writer.write(first)
                    await asyncio.wait_for(writer.drain(), 5)
                    await pipe(source, writer)
            finally:
                await close(upstream)

    async def peer(self, prefix, reader, writer):
        if self.peer_slots.locked():
            return
        async with self.peer_slots:
            source, upstream = await asyncio.wait_for(asyncio.open_connection("127.0.0.1", self.p2p_port), 3)
            try:
                upstream.write(prefix)
                await upstream.drain()
                tasks = [asyncio.create_task(pipe(reader, upstream)), asyncio.create_task(pipe(source, writer))]
                try:
                    await asyncio.gather(*tasks)
                finally:
                    for task in tasks:
                        task.cancel()
                    await asyncio.gather(*tasks, return_exceptions=True)
            finally:
                await close(upstream)

    async def accept(self, reader, writer):
        try:
            prefix = await asyncio.wait_for(reader.readexactly(5), 5)
            if prefix in (b"GET /", b"POST "):
                await self.work(prefix, reader, writer)
            else:
                await self.peer(prefix, reader, writer)
        except (OSError, asyncio.TimeoutError, asyncio.IncompleteReadError):
            pass
        finally:
            await close(writer)



PUBLIC_ROUTES = [('GET', '/v1/audit-backlog', 0), ('GET', '/v1/network-metrics', 0), ('GET', '/v1/status', 0), ('GET', '/v1/ticket-atlas', 0), ('POST', '/v1/audit-activity', 4096), ('POST', '/v1/audit-payment-votes', 4096), ('POST', '/v1/audit-work', 4096), ('POST', '/v1/compact-audit-offer', 4096), ('POST', '/v1/compact-audit-reply', 4096), ('POST', '/v1/compact-audit-take', 4096), ('POST', '/v1/compact-receipts-collect', 4096), ('POST', '/v1/compact-receipts-stage', 2004096), ('POST', '/v1/gold-plan-approval', 4096), ('POST', '/v1/gold-plan-approval-scope', 4096), ('POST', '/v1/network-history', 4096), ('POST', '/v1/planned-audit-message', 135168), ('POST', '/v1/planned-audit-nonce', 4096), ('POST', '/v1/planned-audit-state', 4096), ('POST', '/v1/planned-audit-ticket', 4096), ('POST', '/v1/planned-gold-batch', 4096), ('POST', '/v1/planned-gold-inclusion', 26420), ('POST', '/v1/planned-gold-submit', 2550708), ('POST', '/v1/planned-gold-work', 26420), ('POST', '/v1/planned-owner-gold', 4096), ('POST', '/v1/planned-owner-opening', 4096), ('POST', '/v1/planned-report', 4096), ('POST', '/v1/planned-work', 4096), ('POST', '/v1/prepare', 4096), ('POST', '/v1/prepare-opening', 135168), ('POST', '/v1/reconcile', 4096), ('POST', '/v1/rosette-claims', 2004096), ('POST', '/v1/social', 53248), ('POST', '/v1/submit-audit-commit', 4096), ('POST', '/v1/submit-opening', 135168), ('POST', '/v1/submit-report', 4096), ('POST', '/v1/submit-ticket', 4096), ('POST', '/v1/ticket-atlas-scope', 4096), ('POST', '/v1/ticket-work', 4096), ('POST', '/v1/wallet-activity', 4096), ('POST', '/v1/wallet-coin', 4096), ('POST', '/v1/wallet-fee', 4096), ('POST', '/v1/wallet-submit', 4096), ('POST', '/v1/work-view', 4096)]

async def main():
    temp = Path(os.environ["LOCALAPPDATA"]) / "Temp"
    stage = temp / "pgn-7fb1c946-release/qualification"
    receipt = temp / "pgn-7fb1c946-seq67-wizz/peer-continuity/work-issuer-receipt.json"
    bind_port = int(sys.argv[1]) if len(sys.argv) == 2 else 48943
    if bind_port not in (48943, 48956):
        raise ValueError("Unexpected Work relay bind port")
    routes = {(method, path): limit for method, path, limit in PUBLIC_ROUTES}
    current = None
    relay = None

    def active_relay():
        nonlocal current, relay
        change = receipt.stat().st_mtime_ns
        if change != current:
            if receipt.stat().st_size > 4096:
                raise ValueError("Invalid Work issuer receipt")
            record = json.loads(receipt.read_bytes())
            port = record["port"]
            if (record.get("genesis") != "7fb1c946a860bba3202a2ff1624bc13eb957d6221a73b168dd216cd2ccdb870b"
                    or record.get("issuer") != "00141f02fa1e8effad14d343513b3f5ad5813f9cb1ec"
                    or type(port) is not int or not 49152 <= port <= 65535):
                raise ValueError("Unrecognized WIZZ Work issuer receipt")
            relay = Relay(48954, port, stage / "gateway-cert.pem", "wizz.tail6acec6.ts.net:8443", routes)
            current = change
        return relay

    active_relay()
    async def light_only(reader, writer):
        try:
            prefix = await asyncio.wait_for(reader.readexactly(5), 5)
            if prefix in (b"GET /", b"POST "):
                await active_relay().work(prefix, reader, writer)
        except (OSError, asyncio.TimeoutError, asyncio.IncompleteReadError) as error:
            JOURNAL.note("coupure", detail=type(error).__name__)
        finally:
            await close(writer)
    async with await asyncio.start_server(light_only, "127.0.0.1", bind_port, limit=8192) as server:
        print("PGN existing relay ready", flush=True)
        JOURNAL.write(f"relais pret sur 127.0.0.1:{bind_port}")
        await server.serve_forever()


if __name__ == "__main__":
    asyncio.run(main())
