"""What passes between two computers of one person, over the PGN network and nothing else.

Frames of the Core lane `pgndevice`, the relay that any node offers, and TLS 1.3 where each side accepts exactly one
certificate. A relay sees random tags and ciphertext. The model is Syncthing's: device certificates, relays that cannot
read, and both computers adding each other.
"""

from dataclasses import dataclass, field
import ctypes
from hashlib import sha256
import json
import os
import re
import secrets
import ssl
from struct import Struct
import sys
import time
import zlib

from pgn_session import atomic_bytes


LOCAL = -1  # this computer itself, as a peer of its own relay
REGISTER, OPEN, OFFER, ACCEPT, DATA, CLOSE = range(1, 7)
HEADER = Struct('!BB16sI')
FRAGMENT = 4096
MAX_APP = 32768     # on the wire, compressed
MAX_DOCUMENT = 262144
MAX_DEPTH = 24
MAX_FIELDS = 4096
CIRCUIT_SECONDS = 120
CIRCUIT_BYTES = 128 * 1024
LOCAL_CIRCUIT_SECONDS = 600
LOCAL_CIRCUIT_BYTES = 4 * 1024 * 1024
RESERVATION_SECONDS = 60
MAX_CIRCUITS = 32
MAX_RESERVATIONS = 256
MAX_PER_PEER = 10
SIZE = Struct('!I')
COMPRESSED = 1 << 31
# Version 5 adds the order to rebuild lists, version 4 adds OpenCL card tokens, version 3 adds extra corpus state.
OPENCL_CARD_VERSION = 4
RECOVER_VERSION = 5
ALPN = {'pgn-dev/5': RECOVER_VERSION, 'pgn-dev/4': OPENCL_CARD_VERSION, 'pgn-dev/3': 3, 'pgn-dev/2': 2}
JSON_MARKS = re.compile(rb'\\.|["{}\[\],:]')


@dataclass(frozen=True)
class Pulse:
    age_ms: int


if sys.platform == 'win32':
    _ticks = ctypes.WinDLL('kernel32').GetTickCount64
    _ticks.argtypes = []
    _ticks.restype = ctypes.c_ulonglong

    def elapsed_seconds():
        """Time that also passes while the computer sleeps, and that no clock change moves."""
        return _ticks() / 1000
else:
    def elapsed_seconds():
        return time.clock_gettime(time.CLOCK_BOOTTIME)


def canonical(value):
    return json.dumps(value, ensure_ascii=True, sort_keys=True, separators=(',', ':'), allow_nan=False).encode('ascii')


def parse_canonical(raw, limit):
    if type(raw) is not bytes or len(raw) > limit:
        raise ValueError('Invalid document size')
    depth = fields = 0
    quoted = False
    for match in JSON_MARKS.finditer(raw):
        mark = match.group()
        if mark == b'"':
            quoted = not quoted
        elif not quoted:
            if mark in (b'{', b'['):
                depth += 1
                fields += 1
            elif mark in (b'}', b']'):
                depth -= 1
            elif mark in (b',', b':'):
                fields += 1
            if not 0 <= depth <= MAX_DEPTH or fields > MAX_FIELDS:
                raise ValueError('Device document is too complex')
    value = json.loads(raw.decode('ascii'))
    if raw != canonical(value):
        raise ValueError('Noncanonical document')
    return value


def exact_fields(value, names):
    return type(value) is dict and value.keys() == set(names.split())


def hex_token(value, size=32):
    return type(value) is str and re.fullmatch(r'[0-9a-f]{%d}' % (2 * size), value) is not None


def frame(kind, token, body=b'', sequence=0):
    raw = HEADER.pack(1, kind, token, sequence) + body
    parse_frame(raw)
    return raw


def parse_frame(raw):
    if type(raw) is not bytes or not HEADER.size <= len(raw) <= HEADER.size + FRAGMENT:
        raise ValueError('Invalid device frame length')
    version, kind, token, sequence = HEADER.unpack_from(raw)
    size = len(raw) - HEADER.size
    if version != 1 or kind not in (REGISTER, OPEN, OFFER, ACCEPT, DATA, CLOSE):
        raise ValueError('Invalid device frame header')
    if kind == DATA:
        if not size:
            raise ValueError('Empty device stream fragment')
    elif sequence or size != (16 if kind in (OPEN, OFFER) else 0):
        raise ValueError('Invalid device frame fields')
    return kind, token, sequence, raw[HEADER.size:]


def invalid_endpoint(peer, raw):
    if type(raw) is bytes and len(raw) >= HEADER.size:
        return peer, HEADER.unpack_from(raw)[2]
    return None


@dataclass
class Circuit:
    client: tuple
    host: tuple
    expires: float
    budget: int
    accepted: bool = False
    sequence: list = field(default_factory=lambda: [0, 0])
    used: list = field(default_factory=lambda: [0, 0])


class DeviceRelay:
    def __init__(self, send, *, elapsed=elapsed_seconds):
        self.send, self.elapsed = send, elapsed
        self.reservations, self.circuits = {}, {}

    def _close(self, circuit, *, notify=True):
        for endpoint in (circuit.client, circuit.host):
            self.circuits.pop(endpoint, None)
        if notify:
            for peer, token in (circuit.client, circuit.host):
                self.send(peer, frame(CLOSE, token))

    def expire(self):
        now = self.elapsed()
        for tag, (_, expiry) in tuple(self.reservations.items()):
            if expiry <= now:
                del self.reservations[tag]
        for endpoint, circuit in tuple(self.circuits.items()):
            if endpoint == circuit.client and circuit.expires <= now:
                self._close(circuit)

    def receive(self, peer, raw):
        try:
            kind, token, sequence, body = parse_frame(raw)
        except ValueError:
            circuit = self.circuits.get(invalid_endpoint(peer, raw))
            if circuit is not None:
                self._close(circuit)
            return
        self.expire()
        now = self.elapsed()
        endpoint = peer, token
        circuit = self.circuits.get(endpoint)
        if circuit is not None and kind not in (ACCEPT, DATA, CLOSE):
            self._close(circuit)
            return
        if kind == REGISTER:
            reservation = self.reservations.get(token)
            if reservation is not None and reservation[0] != peer:
                return
            if reservation is None and (len(self.reservations) >= MAX_RESERVATIONS or
                    sum(owner == peer for owner, _ in self.reservations.values()) >= MAX_PER_PEER):
                return
            self.reservations[token] = peer, now + RESERVATION_SECONDS
            return
        if kind == OPEN:
            reservation = self.reservations.get(body)
            if reservation is None or reservation[0] == peer or len(self.circuits) >= 2 * MAX_CIRCUITS:
                self.send(peer, frame(CLOSE, token))
                return
            host_peer = reservation[0]
            if any(sum(owner == candidate for owner, _ in self.circuits) >= MAX_PER_PEER
                   for candidate in (peer, host_peer)):
                self.send(peer, frame(CLOSE, token))
                return
            host = host_peer, secrets.token_bytes(16)
            if host in self.circuits or not self.send(host_peer, frame(OFFER, host[1], body)):
                self.send(peer, frame(CLOSE, token))
                return
            local = LOCAL in (peer, host_peer)
            circuit = Circuit(endpoint, host, now + (LOCAL_CIRCUIT_SECONDS if local else CIRCUIT_SECONDS),
                              LOCAL_CIRCUIT_BYTES if local else CIRCUIT_BYTES)
            self.circuits[endpoint] = self.circuits[host] = circuit
            return
        if circuit is None:
            return
        from_client = endpoint == circuit.client
        destination = circuit.host if from_client else circuit.client
        if kind == CLOSE:
            self._close(circuit, notify=False)
            self.send(destination[0], frame(CLOSE, destination[1]))
            return
        if kind == ACCEPT and not from_client and not circuit.accepted:
            circuit.accepted = True
        elif kind == DATA and circuit.accepted:
            side = int(not from_client)
            if sequence != circuit.sequence[side] or circuit.used[side] + len(body) > circuit.budget:
                self._close(circuit)
                return
            circuit.used[side] += len(body)
            circuit.sequence[side] += 1
        else:
            self._close(circuit)
            return
        if not self.send(destination[0], frame(kind, destination[1], body, sequence)):
            self._close(circuit)


def _sealed(data, *, open_it=False):
    """Windows ties the credential to this account on this computer: a copy of the file is useless elsewhere.
    Elsewhere its directory, closed to the other accounts, is what protects it."""
    if sys.platform != 'win32':
        return data
    from ctypes import wintypes

    class Blob(ctypes.Structure):
        _fields_ = [('size', wintypes.DWORD), ('data', ctypes.POINTER(ctypes.c_char))]

    crypt32, kernel32 = ctypes.WinDLL('crypt32', use_last_error=True), ctypes.WinDLL('kernel32')
    call = crypt32.CryptUnprotectData if open_it else crypt32.CryptProtectData
    call.argtypes = [ctypes.POINTER(Blob), ctypes.c_void_p, ctypes.POINTER(Blob), ctypes.c_void_p, ctypes.c_void_p,
                     wintypes.DWORD, ctypes.POINTER(Blob)]
    kernel32.LocalFree.argtypes = [ctypes.c_void_p]
    purpose = b'PGN/device-credential/1'
    source = Blob(len(data), ctypes.create_string_buffer(data, len(data)))
    entropy = Blob(len(purpose), ctypes.create_string_buffer(purpose, len(purpose)))
    result = Blob()
    if not call(source, None, entropy, None, None, 1, result):  # 1: never a window
        raise OSError(ctypes.get_last_error(), 'The credential of this computer cannot be opened')
    try:
        return ctypes.string_at(result.data, result.size)
    finally:
        kernel32.LocalFree(result.data)


class DeviceCredential:
    """The certificate of this computer. Its key never leaves the file, which only opens here."""

    def __init__(self, directory):
        self.path = directory / 'device.pem'
        self._lock = directory / 'device.lock'
        if not self.path.exists():
            password = secrets.token_hex(32).encode('ascii')
            atomic_bytes(self._lock, _sealed(password))
            create_device_credential(self.path, password)
        self.password = _sealed(self._lock.read_bytes(), open_it=True)
        raw = self.path.read_bytes().replace(b'\r\n', b'\n')
        self.pem = raw[raw.index(b'-----BEGIN CERTIFICATE-----'):]
        self.device = certificate_fingerprint(self.pem)


def _libcrypto():
    """The OpenSSL that Python's own ssl module has already loaded: the credential and the tunnel share one library."""
    if sys.platform != 'win32':
        return ctypes.CDLL('libcrypto.so.3')
    find = ctypes.WinDLL('kernel32').GetModuleHandleW
    find.argtypes, find.restype = [ctypes.c_wchar_p], ctypes.c_void_p
    for name in ('libcrypto-3.dll', 'libcrypto-3-x64.dll'):
        handle = find(name)
        if handle:
            return ctypes.CDLL(name, handle=handle)
    raise OSError('OpenSSL is not available')


def create_device_credential(path, password):
    """A new Ed25519 key, encrypted, and its self-signed certificate. The certificate names nobody."""
    path.parent.mkdir(mode=0o700, parents=True, exist_ok=True)
    if os.name != 'nt' and path.parent.stat().st_mode & 0o077:
        raise ValueError('Device credential directory must be private')
    lib = _libcrypto()

    def call(name, *args, result=ctypes.c_void_p):
        function = getattr(lib, name)
        function.restype = result
        value = function(*args)
        if not value and result is not None:
            raise OSError('OpenSSL refused ' + name)
        return value

    pointer, integer = ctypes.c_void_p, ctypes.c_int
    key = pointer(call('EVP_PKEY_Q_keygen', None, None, b'ED25519'))
    certificate = pointer(call('X509_new'))
    memory = pointer(call('BIO_new', pointer(call('BIO_s_mem'))))
    try:
        call('X509_set_version', certificate, ctypes.c_long(2), result=integer)
        serial = pointer(call('X509_get_serialNumber', certificate))
        call('ASN1_INTEGER_set_uint64', serial, ctypes.c_uint64(secrets.randbits(63) | 1), result=integer)
        call('X509_gmtime_adj', pointer(call('X509_getm_notBefore', certificate)), ctypes.c_long(-86400))
        call('X509_time_adj_ex', pointer(call('X509_getm_notAfter', certificate)), integer(3650), ctypes.c_long(0), None)
        name = pointer(call('X509_get_subject_name', certificate))
        call('X509_NAME_add_entry_by_txt', name, b'CN', integer(0x1000 | 1), b'PGN device', integer(-1), integer(-1),
             integer(0), result=integer)
        call('X509_set_issuer_name', certificate, name, result=integer)
        call('X509_set_pubkey', certificate, key, result=integer)
        call('X509_sign', certificate, key, None, result=integer)
        call('PEM_write_bio_PKCS8PrivateKey', memory, key, pointer(call('EVP_aes_256_cbc')), password,
             integer(len(password)), None, None, result=integer)
        call('PEM_write_bio_X509', memory, certificate, result=integer)
        out = ctypes.create_string_buffer(8192)
        size = call('BIO_read', memory, out, integer(len(out)), result=integer)
    finally:
        call('BIO_free_all', memory, result=None)
        call('X509_free', certificate, result=None)
        call('EVP_PKEY_free', key, result=None)
    atomic_bytes(path, out.raw[:size], replace=False)


def certificate_fingerprint(public_pem):
    """The name of a computer everywhere here: the SHA-256 of its certificate."""
    if type(public_pem) is not bytes or len(public_pem) > 2048:
        raise ValueError('Invalid device certificate size')
    der = ssl.PEM_cert_to_DER_cert(public_pem.decode('ascii'))
    if ssl.DER_cert_to_PEM_cert(der).encode('ascii') != public_pem:
        raise ValueError('Invalid device certificate encoding')
    return sha256(der).hexdigest()


class PinnedTLS:
    def __init__(self, credential, peer_pem, *, server):
        self.expected_peer = certificate_fingerprint(peer_pem)
        context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER if server else ssl.PROTOCOL_TLS_CLIENT)
        context.minimum_version = context.maximum_version = ssl.TLSVersion.TLSv1_3
        context.check_hostname = False
        context.verify_mode = ssl.CERT_REQUIRED
        context.options |= ssl.OP_NO_TICKET
        if server:
            context.num_tickets = 0
        context.set_alpn_protocols(list(ALPN))
        context.load_verify_locations(cadata=peer_pem.decode('ascii'))
        context.load_cert_chain(credential.path, password=credential.password)
        self.incoming, self.outgoing = ssl.MemoryBIO(), ssl.MemoryBIO()
        self.session = context.wrap_bio(self.incoming, self.outgoing, server_side=server)
        self.authenticated = False
        self.version = None
        self.buffer = bytearray()
        self.length = None
        self.compressed = False

    def handshake(self):
        if self.authenticated:
            return True
        try:
            self.session.do_handshake()
        except ssl.SSLWantReadError:
            return False
        cert = self.session.getpeercert(binary_form=True)
        self.version = ALPN.get(self.session.selected_alpn_protocol())
        if (not cert or sha256(cert).hexdigest() != self.expected_peer or self.session.session_reused
                or self.session.version() != 'TLSv1.3' or self.version is None):
            raise ssl.SSLError('Unexpected device TLS peer')
        self.authenticated = True
        return True

    def write(self, value):
        if not self.authenticated:
            raise ValueError('Device TLS authentication incomplete')
        if type(value) is Pulse:
            self.session.write(SIZE.pack(0) + SIZE.pack(value.age_ms))
            return
        data = canonical(value)
        if len(data) > MAX_DOCUMENT:
            raise ValueError('Device document too long')
        compressed = zlib.compress(data, 6)
        flag = 0
        if len(compressed) < len(data):
            data, flag = compressed, COMPRESSED
        if len(data) > MAX_APP:
            raise ValueError('Device document too long')
        self.session.write(SIZE.pack(len(data) | flag) + data)

    def _fill(self, size):
        while len(self.buffer) < size:
            try:
                chunk = self.session.read(min(FRAGMENT, size - len(self.buffer)))
            except ssl.SSLWantReadError:
                return False
            if not chunk:
                raise ValueError('Device TLS stream closed')
            self.buffer.extend(chunk)
        return True

    def read(self):
        if not self.authenticated:
            return None
        if self.length is None:
            if not self._fill(SIZE.size):
                return None
            header, = SIZE.unpack(self.buffer)
            self.buffer.clear()
            self.compressed = bool(header & COMPRESSED)
            self.length = header & ~COMPRESSED
            if self.length > MAX_APP or not self.length and self.compressed:
                raise ValueError('Invalid device TLS length')
        if not self._fill(self.length or SIZE.size):
            return None
        data = bytes(self.buffer)
        self.buffer.clear()
        length, self.length = self.length, None
        if not length:
            return Pulse(SIZE.unpack(data)[0])
        if self.compressed:
            inflate = zlib.decompressobj()
            try:
                data = inflate.decompress(data, MAX_DOCUMENT + 1)
            except zlib.error as error:
                raise ValueError('Invalid device document') from error
            if len(data) > MAX_DOCUMENT or not inflate.eof or inflate.unused_data or inflate.unconsumed_tail:
                raise ValueError('Invalid device document')
        message = parse_canonical(data, MAX_DOCUMENT)
        if message is None:
            raise ValueError('Invalid device document')
        return message
