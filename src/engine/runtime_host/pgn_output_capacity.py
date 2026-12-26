"""Coarse shared admission for modern native-output spools, never an ACK.

An unfinished owner is charged its complete 128 MiB possible output. A sealed
owner cannot append again and is charged its actual retained log bytes.
The directory itself is the durable reservation. No PID expiry, timer or absent
controller can release it. This is a per-state-root spool pool, not a quota for
wallets, archives, old stdout.log files, or the whole machine.
"""
from contextlib import contextmanager, nullcontext
from pathlib import Path
import json
import os
import re
import stat

OWNER_CAPACITY = 128 * 1024 * 1024
POOL_CAPACITY = 2 * 1024 * 1024 * 1024
TICKET_NAME = re.compile('[0-9a-f]{64}')
OWNER_NAME = re.compile('native-owner-[0-9a-f]{32}')
OWNER_LIST = '.output-owners.json'


class OutputCapacityExceeded(BufferError):
    code = 'NATIVE_OUTPUT_POOL_FULL'


class OutputCapacityBusy(RuntimeError):
    code = 'NATIVE_OUTPUT_POOL_BUSY'


def _plain_metadata(value, directory=False):
    if (stat.S_ISLNK(value.st_mode)
            or getattr(value, 'st_file_attributes', 0) & 0x400
            or not (stat.S_ISDIR(value.st_mode) if directory else stat.S_ISREG(value.st_mode))):
        raise ValueError('Native output capacity path is redirected or unsupported')


def _plain(path, directory=False):
    _plain_metadata(path.lstat(), directory)


def scope(output, token):
    """Only the exact normal Horizon namespace opts into automatic admission."""
    output = Path(output).absolute()
    owner, ticket = output.parent, output.parent.parent
    tickets = ticket.parent
    if (output.name != 'output' or owner.name != 'native-owner-' + token
            or not TICKET_NAME.fullmatch(ticket.name) or tickets.name != 'tickets'):
        return None
    for path in (owner, ticket, tickets, tickets.parent):
        _plain(path, directory=True)
    return tickets


def _matching(directory, matches):
    with os.scandir(directory) as items:
        for item in items:
            if matches(item.name):
                yield item


def _owners(tickets):
    """The owners that may hold output. A computer keeps every ticket it computed: opening 22,113 of them held the card
    for 17 s at each launch, 53 s once Windows had restarted (WIZZ, 26 Dec 2026). They are looked through once; then
    each admission names its owner in a list, under the lock and before the directory exists."""
    path = tickets / OWNER_LIST
    if path.exists() or path.is_symlink():
        _plain(path)
        try:
            names = [(ticket, owner) for ticket, owner in json.loads(path.read_bytes())
                     if TICKET_NAME.fullmatch(ticket) and OWNER_NAME.fullmatch(owner)]
        except (TypeError, ValueError):
            pass  # Not a list any more: it is made again.
        else:
            return [tickets / ticket / owner for ticket, owner in names]
    found = []
    for ticket in _matching(tickets, TICKET_NAME.fullmatch):
        _plain(Path(ticket.path), directory=True)
        found += [Path(owner.path) for owner in _matching(ticket.path, OWNER_NAME.fullmatch)]
    return found


def _reservation(owner):
    """Bytes charged to one owner; None without segmented output."""
    output = owner / 'output'
    if not output.exists() and not output.is_symlink():
        return None  # Retired with its ticket, or historical output, outside this pool.
    for path in (owner.parent, owner, output):
        _plain(path, directory=True)
    index = output / 'index.json'
    finished = False
    if index.exists() or index.is_symlink():
        _plain(index)
        if index.stat().st_size > 65536:
            raise ValueError('Native output capacity index exceeds metadata budget')
        value = json.loads(index.read_bytes())
        if (not isinstance(value, dict) or value.get('schema') != 'PGN_OUTPUT_SPOOL_V1'
                or value.get('token') != owner.name[len('native-owner-'):]):
            raise ValueError('Native output capacity identity changed')
        finished = value.get('finished') is True
    # A missing initial index still reserves maximum future growth.
    # A finished Writer has closed its stream before publishing this
    # seal and refuses further append. Charge every retained byte,
    # including unacknowledged data or files Windows could not unlink.
    retained = 0
    for item in _matching(output, lambda name: name.endswith('.log')):
        path = Path(item.path)
        _plain(path)
        # Windows directory entries can cache a growing log's size.
        retained += path.stat().st_size
        if retained > OWNER_CAPACITY:
            raise OutputCapacityExceeded('Existing native output exceeds its owner capacity; preserve it for recovery')
    return retained if finished else OWNER_CAPACITY


def _reservations(tickets):
    return {owner: size for owner in _owners(tickets) if (size := _reservation(owner)) is not None}


@contextmanager
def _admit(tickets, asking):
    lock = tickets / '.output-capacity.lock'
    if lock.exists() or lock.is_symlink():
        _plain(lock)
    fd = os.open(lock, os.O_RDWR | os.O_CREAT | getattr(os, 'O_NOFOLLOW', 0), 0o600)
    locked = False
    try:
        os.set_inheritable(fd, False)
        if os.fstat(fd).st_size == 0:
            os.write(fd, b'0')
        os.lseek(fd, 0, os.SEEK_SET)
        try:
            if os.name == 'nt':
                import msvcrt
                msvcrt.locking(fd, msvcrt.LK_NBLCK, 1)
            else:
                import fcntl
                fcntl.flock(fd, fcntl.LOCK_EX | fcntl.LOCK_NB)
            locked = True
        except OSError as error:
            raise OutputCapacityBusy('Another native output admission is in progress; retry without launching work') from error
        reservations = _reservations(tickets)
        if sum(reservations.values()) + OWNER_CAPACITY > POOL_CAPACITY:
            raise OutputCapacityExceeded('Native output pool is full; preserve pending work and retire acknowledged closed output before retry')
        from pgn_session import atomic_bytes
        names = [[owner.parent.name, owner.name] for owner in {**reservations, asking: 0}]
        atomic_bytes(tickets / OWNER_LIST, json.dumps(names).encode())
        # The caller creates its directory and publishes its initial index while
        # this lock remains held. A crash after mkdir conservatively keeps credit.
        yield
    finally:
        if locked:
            os.lseek(fd, 0, os.SEEK_SET)
            if os.name == 'nt':
                import msvcrt
                msvcrt.locking(fd, msvcrt.LK_UNLCK, 1)
            else:
                import fcntl
                fcntl.flock(fd, fcntl.LOCK_UN)
        os.close(fd)


def admit(output, token):
    tickets = scope(output, token)
    return nullcontext() if tickets is None else _admit(tickets, Path(output).absolute().parent)
