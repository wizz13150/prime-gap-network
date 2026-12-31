"""The other computers of this person, and what each may do with the cards of this one.

Everything here was agreed on this computer, by a person in front of it. No network message ever adds a computer or a
right; a message can only take one away.
"""
from contextlib import contextmanager
from dataclasses import dataclass
import sqlite3

from pgn_native_contract import opencl_identity_from_file_id
from remote_device_wire import certificate_fingerprint, hex_token

MAX_LINKS = 8
MAX_CARDS = 16
MAX_REMOVALS = 64
MAX_ORDERS = 1024
FAREWELL_SECONDS = 30 * 86400    # a removed computer that never comes back is not looked for any longer
CONFIRM_SECONDS = 600           # the other computer must agree within the time of the code
# recover: rebuild the lists missing from the extra corpus there, under the same permission as start.
ACTIONS = 'start', 'stop', 'recover'  # each at once. Power, fans and the rest are not orders.
STATES = 'asked', 'done', 'refused', 'unknown'


@dataclass(frozen=True)
class Link:
    device: str
    pem: bytes
    secret: bytes
    name: str
    subject: str
    linked_at: float
    seen: float
    confirmed: bool


def plain_text(value, most):
    """What another computer wrote, as shown: one printable line that no window reads as a layout."""
    text = ''.join(letter for letter in value if letter.isprintable() and letter not in '<>&') if type(value) is str else ''
    return text.strip()[:most]


def plain_name(value):
    return plain_text(value, 32) or 'Computer'


def valid_card_token(value, *, opencl=True):
    """The CUDA UUID token or the file-safe, reversible OpenCL identity."""
    if hex_token(value, 16):
        return True
    if not opencl or type(value) is not str:
        return False
    for prefix in ('opencl-pci-', 'opencl-uuid-'):
        if value.startswith(prefix):
            return opencl_identity_from_file_id(prefix.upper() + value[len(prefix):]) is not None
    return False


class DeviceStore:
    def __init__(self, path, network):
        self.db = sqlite3.connect(path, isolation_level=None, timeout=2)
        try:
            self.db.execute('PRAGMA synchronous=FULL')
            with self._transaction():
                self.db.execute('CREATE TABLE IF NOT EXISTS owner (one INTEGER PRIMARY KEY CHECK(one=1), network TEXT NOT NULL)')
                self.db.execute('''CREATE TABLE IF NOT EXISTS links (device TEXT PRIMARY KEY, pem BLOB NOT NULL,
                    secret BLOB NOT NULL, name TEXT NOT NULL, subject TEXT NOT NULL, linked_at REAL NOT NULL,
                    seen REAL NOT NULL DEFAULT 0, confirmed INTEGER NOT NULL DEFAULT 0)''')
                self.db.execute('''CREATE TABLE IF NOT EXISTS rights (device TEXT NOT NULL REFERENCES links, card TEXT NOT NULL,
                    command INTEGER NOT NULL, PRIMARY KEY(device,card))''')
                # A removed computer is told once, then forgotten; the removal itself is kept for the other computers.
                # Not spread: a computer that left by itself. The others are not asked to leave it.
                self.db.execute('''CREATE TABLE IF NOT EXISTS removals (device TEXT PRIMARY KEY, at REAL NOT NULL,
                    pem BLOB, secret BLOB, spread INTEGER NOT NULL)''')
                # Each removal acts once here, even when another computer repeats it after the two were linked again.
                self.db.execute('CREATE TABLE IF NOT EXISTS applied (device TEXT NOT NULL, at REAL NOT NULL, PRIMARY KEY(device,at))')
                self.db.execute('''CREATE TABLE IF NOT EXISTS orders (id TEXT PRIMARY KEY, device TEXT NOT NULL,
                    card TEXT NOT NULL, action TEXT NOT NULL, state TEXT NOT NULL, reason TEXT NOT NULL, at REAL NOT NULL)''')
                known = self.db.execute('SELECT network FROM owner').fetchone()
                if known is None:
                    self.db.execute('INSERT INTO owner VALUES (1,?)', (network,))
                elif known != (network,):
                    raise ValueError('These computers belong to another network')
                # Horizon stopped before it knew the outcome: it never guesses one.
                self.db.execute("UPDATE orders SET state='unknown' WHERE state='asked'")
        except BaseException:
            self.close()
            raise

    def close(self):
        self.db.close()

    @contextmanager
    def _transaction(self):
        self.db.execute('BEGIN IMMEDIATE')
        try:
            yield
            self.db.execute('COMMIT')
        except BaseException:
            if self.db.in_transaction:
                self.db.execute('ROLLBACK')
            raise

    def links(self):
        rows = self.db.execute('SELECT device,pem,secret,name,subject,linked_at,seen,confirmed FROM links ORDER BY linked_at,device')
        return {row[0]: Link(*row[:7], bool(row[7])) for row in rows}

    def link(self, pem, secret, name, subject, cards, now):
        """Written in one go when the person in front of this computer has compared the number and chosen the cards."""
        device = certificate_fingerprint(pem)
        if type(secret) is not bytes or len(secret) != 32 or not (subject == '' or hex_token(subject, 22)):
            raise ValueError('Invalid computer')
        cards = self._cards(cards)
        with self._transaction():
            if self.db.execute('SELECT COUNT(*) FROM links WHERE device<>?', (device,)).fetchone()[0] >= MAX_LINKS:
                raise ValueError('This computer already has %d linked computers' % MAX_LINKS)
            self.db.execute('DELETE FROM rights WHERE device=?', (device,))
            self.db.execute('DELETE FROM removals WHERE device=?', (device,))
            self.db.execute('INSERT OR REPLACE INTO links VALUES (?,?,?,?,?,?,0,0)',
                            (device, pem, secret, plain_name(name), subject, now))
            self.db.executemany('INSERT INTO rights VALUES (?,?,?)', ((device, *row) for row in cards))
        return device

    @staticmethod
    def _cards(cards):
        """[(card, may command)]: a card that is not listed is neither seen nor commanded."""
        rows = sorted({(card, bool(command)) for card, command in cards})
        if len(rows) > MAX_CARDS or not all(valid_card_token(card) for card, _ in rows) or len({row[0] for row in rows}) != len(rows):
            raise ValueError('Invalid card selection')
        return rows

    def allow(self, device, cards):
        cards = self._cards(cards)
        with self._transaction():
            if self.db.execute('SELECT 1 FROM links WHERE device=?', (device,)).fetchone() is None:
                raise ValueError('Unknown computer')
            self.db.execute('DELETE FROM rights WHERE device=?', (device,))
            self.db.executemany('INSERT INTO rights VALUES (?,?,?)', ((device, *row) for row in cards))

    def rights(self, device):
        return {card: bool(command) for card, command in
                self.db.execute('SELECT card,command FROM rights WHERE device=?', (device,))}

    def heard(self, device, name, subject, now):
        """An authenticated answer. True when it is the first: both persons have agreed."""
        row = self.db.execute('SELECT confirmed FROM links WHERE device=?', (device,)).fetchone()
        if row is None:
            return False
        # The chat profile is the one that was agreed on: a message never puts another one in its place.
        self.db.execute("UPDATE links SET confirmed=1,seen=?,name=?,subject=CASE subject WHEN '' THEN ? ELSE subject END WHERE device=?",
                        (now, plain_name(name), subject, device))
        return not row[0]

    def remove(self, device, at, *, said=None, spread=True):
        """This computer refuses the other one from this line on, whatever the network says.
        said: the date another computer gave for it, which acts once here even when it is false."""
        with self._transaction():
            row = self.db.execute('SELECT pem,secret,subject FROM links WHERE device=?', (device,)).fetchone()
            if row is None:
                return None
            self.db.execute('DELETE FROM rights WHERE device=?', (device,))
            self.db.execute('DELETE FROM links WHERE device=?', (device,))
            self.db.execute('INSERT OR REPLACE INTO removals VALUES (?,?,?,?,?)', (device, at, row[0], row[1], spread))
            self.db.executemany('INSERT OR IGNORE INTO applied VALUES (?,?)', ((device, at), (device, at if said is None else said)))
            self.db.execute('''DELETE FROM removals WHERE device IN
                (SELECT device FROM removals ORDER BY at DESC,device LIMIT -1 OFFSET ?)''', (MAX_REMOVALS,))
        return row[2]

    def removals(self):
        return [[device, at] for device, at in self.db.execute('SELECT device,at FROM removals WHERE spread ORDER BY device')]

    def applied(self, device, at):
        return self.db.execute('SELECT 1 FROM applied WHERE device=? AND at=?', (device, at)).fetchone() is not None

    def untold(self, now):
        """Removed computers that still believe they are linked: they are told, and get nothing else."""
        return {device: (pem, secret) for device, pem, secret in
                self.db.execute('SELECT device,pem,secret FROM removals WHERE pem IS NOT NULL AND at>?', (now - FAREWELL_SECONDS,))}

    def told(self, device):
        self.db.execute('UPDATE removals SET pem=NULL,secret=NULL WHERE device=?', (device,))

    def open_order(self, identity, device, card, action, now):
        """True for a new order. The same one again changes nothing: its first outcome stands."""
        with self._transaction():
            row = self.db.execute('SELECT device,card,action FROM orders WHERE id=?', (identity,)).fetchone()
            if row is not None:
                if row != (device, card, action):
                    raise ValueError('This order number belongs to another order')
                return False
            self.db.execute("INSERT INTO orders VALUES (?,?,?,?,'asked','',?)", (identity, device, card, action, now))
            self.db.execute('DELETE FROM orders WHERE id IN (SELECT id FROM orders ORDER BY rowid DESC LIMIT -1 OFFSET ?)', (MAX_ORDERS,))
            return True

    def settle_order(self, identity, state, reason):
        if state not in STATES:
            raise ValueError('Invalid order state')
        self.db.execute("UPDATE orders SET state=?,reason=? WHERE id=? AND state='asked'", (state, plain_text(reason, 200), identity))

    def order(self, identity):
        row = self.db.execute('SELECT id,device,card,action,state,reason FROM orders WHERE id=?', (identity,)).fetchone()
        return None if row is None else dict(zip(('id', 'device', 'card', 'action', 'state', 'reason'), row))

    def last_order(self, device):
        """What a computer asked here last, for the person in front of this one."""
        row = self.db.execute('SELECT card,action,state,at FROM orders WHERE device=? ORDER BY rowid DESC LIMIT 1', (device,)).fetchone()
        return None if row is None else dict(card=row[0], action=row[1], state=row[2], at=int(row[3]))
