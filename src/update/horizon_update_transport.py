"""Address-family failover confined to the updater's TCP connections."""

import errno
import http.client
import os
import selectors
import socket
import sys
from functools import lru_cache
from time import monotonic
from urllib.request import HTTPHandler, HTTPSHandler, build_opener

from urllib3.connection import HTTPConnection, HTTPSConnection
from urllib3.connectionpool import HTTPConnectionPool, HTTPSConnectionPool
from urllib3.exceptions import ConnectTimeoutError, NameResolutionError, NewConnectionError
from urllib3.util.connection import allowed_gai_family
from urllib3.util.url import parse_url

if os.name == 'nt':
    # A new Windows installation adds a trusted root certificate only when
    # Windows itself verifies a server that needs it. Python reads the root
    # store as it is, so the first update check on a new computer could refuse
    # GitHub's certificate. Let Windows verify the chain, as pip does. The
    # shipped updater must carry this; a source checkout may lack it.
    try:
        import truststore
    except ImportError:
        if getattr(sys, 'frozen', False):
            raise
    else:
        truststore.inject_into_ssl()


_ADDRESS_DELAY = 0.250
_PENDING = {getattr(errno, name) for name in (
    'EINPROGRESS', 'EAGAIN', 'EWOULDBLOCK', 'EALREADY', 'EINTR',
    'WSAEINPROGRESS', 'WSAEWOULDBLOCK', 'WSAEALREADY', 'WSAEINTR',
) if hasattr(errno, name)}


def _socket_for(info, source_address, socket_options):
    family, kind, protocol, _, address = info
    sock = socket.socket(family, kind, protocol)
    try:
        for option in socket_options or ():
            sock.setsockopt(*option)
        if source_address:
            sock.bind(source_address)
    except BaseException:
        sock.close()
        raise
    return sock, address


def _connect_sequential(addresses, timeout, source_address, socket_options):
    for info in addresses:
        try:
            sock, address = _socket_for(info, source_address, socket_options)
            try:
                sock.settimeout(timeout)
                sock.connect(address)
            except BaseException:
                sock.close()
                raise
            return sock
        except OSError as exc:
            last_error = exc
    raise last_error


def _connect_staggered(addresses, timeout, source_address, socket_options):
    # RFC 8305 section 5: keep the preferred candidate alive while starting
    # the next address. The original socket timeout bounds the entire race.
    deadline = None if timeout is None else monotonic() + timeout
    pending = set()
    next_start = monotonic()
    last_error = None
    with selectors.DefaultSelector() as selector:
        try:
            while addresses or pending:
                now = monotonic()
                if deadline is not None and now >= deadline:
                    raise TimeoutError('timed out')
                if addresses and (not pending or now >= next_start):
                    sock = None
                    try:
                        sock, address = _socket_for(addresses.pop(0), source_address, socket_options)
                        sock.setblocking(False)
                        result = sock.connect_ex(address)
                        if result == 0:
                            sock.settimeout(timeout)
                            return sock
                        if result not in _PENDING:
                            raise OSError(result, os.strerror(result))
                        selector.register(sock, selectors.EVENT_WRITE)
                        pending.add(sock)
                    except BaseException as exc:
                        if sock is not None:
                            sock.close()
                        if not isinstance(exc, OSError):
                            raise
                        last_error = exc
                        continue
                    next_start = monotonic() + _ADDRESS_DELAY

                now = monotonic()
                wait = None if deadline is None else max(0, deadline - now)
                if addresses:
                    delay = max(0, next_start - now)
                    wait = delay if wait is None else min(delay, wait)
                for key, _ in selector.select(wait):
                    sock = key.fileobj
                    selector.unregister(sock)
                    pending.remove(sock)
                    try:
                        result = sock.getsockopt(socket.SOL_SOCKET, socket.SO_ERROR)
                        if result:
                            raise OSError(result, os.strerror(result))
                        sock.settimeout(timeout)
                        return sock
                    except BaseException as exc:
                        sock.close()
                        if not isinstance(exc, OSError):
                            raise
                        last_error = exc
            raise last_error
        finally:
            for sock in pending:
                sock.close()


def _connect_tcp(address, timeout=socket._GLOBAL_DEFAULT_TIMEOUT, source_address=None,
                 *, family=socket.AF_UNSPEC, socket_options=None):
    host, port = address
    if host.startswith('[') and host.endswith(']'):
        host = host[1:-1]
    addresses = socket.getaddrinfo(host, port, family, socket.SOCK_STREAM)
    if not addresses:
        raise OSError('getaddrinfo returns an empty list')
    if timeout is socket._GLOBAL_DEFAULT_TIMEOUT:
        timeout = socket.getdefaulttimeout()
    if timeout == 0 or (source_address and source_address[1]):
        return _connect_sequential(addresses, timeout, source_address, socket_options)
    first_family = addresses[0][0]
    other_family = socket.AF_INET if first_family == socket.AF_INET6 else socket.AF_INET6
    for index, info in enumerate(addresses[1:], 1):
        if info[0] == other_family:
            addresses.insert(1, addresses.pop(index))
            return _connect_staggered(addresses, timeout, source_address, socket_options)
    return _connect_sequential(addresses, timeout, source_address, socket_options)


class _PoolConnection:
    def _new_conn(self):
        try:
            sock = _connect_tcp((self._dns_host, self.port), self.timeout,
                                self.source_address, family=allowed_gai_family(),
                                socket_options=self.socket_options)
        except socket.gaierror as exc:
            raise NameResolutionError(self.host, self, exc) from exc
        except TimeoutError as exc:
            raise ConnectTimeoutError(
                self, f'Connection to {self.host} timed out. (connect timeout={self.timeout})',
            ) from exc
        except OSError as exc:
            raise NewConnectionError(self, f'Failed to establish a new connection: {exc}') from exc
        sys.audit('http.client.connect', self, self.host, self.port)
        return sock


class _HTTPPoolConnection(_PoolConnection, HTTPConnection):
    pass


class _HTTPSPoolConnection(_PoolConnection, HTTPSConnection):
    pass


class _HTTPPool(HTTPConnectionPool):
    ConnectionCls = _HTTPPoolConnection


class _HTTPSPool(HTTPSConnectionPool):
    ConnectionCls = _HTTPSPoolConnection


class UpdaterProxyEnvironment:
    """Use TUF's own proxy routing, with the updater's TCP connection classes."""

    def __init__(self, base):
        self._base = base

    def request(self, method, url, **kwargs):
        address = parse_url(url)
        manager = self._base.get_pool_manager(address.scheme, address.host)
        manager.pool_classes_by_scheme = {'http': _HTTPPool, 'https': _HTTPSPool}
        return manager.request(method, url, **kwargs)


class _RangeConnection:
    def __init__(self, *args, **kwargs):
        super().__init__(*args, **kwargs)
        self._create_connection = _connect_tcp


class _HTTPRangeConnection(_RangeConnection, http.client.HTTPConnection):
    pass


class _HTTPSRangeConnection(_RangeConnection, http.client.HTTPSConnection):
    pass


class _RangeHTTPHandler(HTTPHandler):
    def http_open(self, request):
        return self.do_open(_HTTPRangeConnection, request)


class _RangeHTTPSHandler(HTTPSHandler):
    def https_open(self, request):
        return self.do_open(_HTTPSRangeConnection, request, context=self._context)


@lru_cache(maxsize=1)
def _range_opener():
    return build_opener(_RangeHTTPHandler, _RangeHTTPSHandler)


def open_range_request(request, *, timeout):
    return _range_opener().open(request, timeout=timeout)
