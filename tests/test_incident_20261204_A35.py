"""A35: the alternate family can win before the preferred one times out."""
from contextlib import ExitStack
import errno
import socket
import sys
from unittest.mock import patch

from incident_update_path import UpdatePath
from urllib3.util import connection


class DualStack(UpdatePath):
    def test_silent_ipv6_signed_install_and_same_profile(self):
        now = [0.0]
        sockets, failures = [], []

        class FakeSocket:
            def __init__(self, family, *args):
                self.family, self.closed = family, False
                sockets.append(self)

            def settimeout(self, timeout):
                self.timeout = timeout

            def setblocking(self, flag):
                self.blocking = flag

            def setsockopt(self, *args):
                pass

            def close(self):
                self.closed = True

            def connect(self, address):
                if self.family == socket.AF_INET6:
                    failures.append("IPv6 connection exhausted the timeout")
                    now[0] += self.timeout
                    raise TimeoutError("no response")

            def connect_ex(self, address):
                return errno.EINPROGRESS if self.family == socket.AF_INET6 else 0

        class Silent:
            def __enter__(self):
                return self

            def __exit__(self, *args):
                pass

            def register(self, sock, mask):
                self.first = sock

            def select(self, timeout):
                now[0] += timeout
                return []

        def addresses(host, port, family, kind):
            self.assertEqual((host, port, family), ("updates.invalid", 443, socket.AF_UNSPEC))
            return [(family, kind, 0, "", (ip, port)) for family, ip in (
                (socket.AF_INET6, "::1"), (socket.AF_INET6, "::1"), (socket.AF_INET, "127.0.0.1"))]

        def connect(pool, url, timeout):
            start = len(sockets)
            cls = pool.pool_classes_by_scheme["https"].ConnectionCls
            selected = cls("updates.invalid", port=443, timeout=timeout)._new_conn()
            self.assertEqual(selected.family, socket.AF_INET)
            self.assertFalse(selected.closed)
            selected.close()
            self.assertTrue(all(s.closed for s in sockets[start:]))

        with ExitStack() as stack:
            stack.enter_context(patch.object(connection, "HAS_IPV6", True))
            stack.enter_context(patch.object(socket, "getaddrinfo", addresses))
            stack.enter_context(patch.object(socket, "socket", FakeSocket))
            transport = sys.modules.get("horizon_update_transport")
            if transport is not None:
                stack.enter_context(patch.object(transport, "monotonic", lambda: now[0]))
                stack.enter_context(patch.object(transport.selectors, "DefaultSelector", Silent))
            requests = stack.enter_context(self.wire(connect))
            stack.enter_context(self.inert_processes())
            checked = self.call("check", fetch=False)
            self.assertTrue(checked["publisher_authenticated"])
            prepared = self.call("prepare_install", fetch=False)
            self.assertTrue(prepared["publisher_authenticated"])
            self.unchanged()
            result = self.call("install", fetch=False)
        self.assertIn(self.f.target+"components.zip", requests)
        self.assertTrue(result["publisher_authenticated"] and result["installation_committed"])
        self.assertEqual(self.events, ["--help", "--self-test", "open", "drain", "restart", "close"])
        self.assertEqual(failures, [], "IPv4 did not start while IPv6 was still pending")
        self.assertEqual([s.family for s in sockets], [socket.AF_INET6, socket.AF_INET] * len(requests))
