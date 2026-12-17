"""Hold independently verified near-miss claims until a Gold block carries them.

The claims of every finder wait here, not only this node's own: each one travels neighbour to neighbour
(relay_reports.RosetteKind) and the next Gold block of any miner carries them all, oldest first, up to the
bytes the block has left (Robert, 17 Dec 2026). Core pays each claim to the owner of its report and refuses
a near miss already paid, so a claim held by many nodes is still paid once.
"""

from contextlib import closing
from itertools import chain
import logging
import sqlite3

from gold_audit_proof import MAX_GOLD_SCRIPT_BYTES, ROSETTE_TAG, rosette_batch
from gold_publication import pushed_payload
from horizon_core_rpc import CoreRpcError
from horizon_gold_proof import canonical_hex, compact
from horizon_gold_publications import Reader
from light_gateway import CoreObservationError, InvalidScope, _hash, _wire
from relay_open_audits import SETTLE_DEPTH as _KEEP_DEPTH

# One new confirmation head per tip plus one older head to catch up after
# downtime. Queue scheduling never determines eligibility or payment.
_ANCHORS_PER_BLOCK = 1 + 1
# Selections one Gold block may make: claims another Gold just paid, or Core refuses at this tip, leave room
# for the claims behind them. The sweep at each new head makes a second selection rare.
_SELECTIONS = 4
_SWEEP = 32             # waiting claims looked at again per relay turn after a new head
MAX_WAITING = 8192      # claims held before neighbours' ones wait at their sender (about 32 MB); own ones always enter
_ANNOUNCED_BYTES = 8 << 20
_GOLD_DOMAINS = {b"PGN/SCIENCE-BLOCK/1\0": False, b"PGN/SCIENCE-BLOCK/2\0": True}  # -> individual membership proof


def claim_wire_key(entry):
    if len(entry) < 39:
        raise ValueError("Truncated rosette claim")
    prefix = entry[36]
    width = 1 if prefix < 253 else 1 + (2 << (prefix - 253))
    record = prefix if width == 1 else int.from_bytes(entry[37:36 + width], "little")
    if compact(record) != entry[36:36 + width]:
        raise ValueError("Noncanonical rosette claim record")
    segment = int.from_bytes(entry[32:36], "little") & 0x7fff_ffff
    return entry[:32], segment, record


def _lower_prime(evidence):
    reader = Reader(evidence)
    reader.domain(b"PGN certified gap V" + (b"2" if evidence[19:20] == b"2" else b"1") + b"\0")
    return reader.integer()


def claim_position(entry):
    """(request, lower prime) of one complete claim; ValueError unless it is exactly one canonical claim.

    The records of a report are committed by segment, and by lower prime inside a segment: the lower prime
    orders them exactly like (segment_index, record_index)."""
    request, _, _ = claim_wire_key(entry)
    reader = Reader(entry)
    reader.take(32)
    opens_roots = int.from_bytes(reader.take(4), "little") >> 31
    reader.count()
    siblings = reader.count()
    if siblings > 32:
        raise ValueError("Rosette branch exceeds its bound")
    reader.take(32 * siblings)
    if not reader.field(len(entry)):
        raise ValueError("Empty rosette segment")
    lower = _lower_prime(reader.field(len(entry)))
    if opens_roots:
        reader.take(64)
    reader.end()
    return request, lower


def gold_position(proof):
    """(request, lower prime) of the Gold a native block proof publishes."""
    payload = pushed_payload(canonical_hex(proof), b"PGNPROOF-UNAPPROVED-1")
    reader = Reader(payload)
    membership = _GOLD_DOMAINS.get(reader.take(20))
    if membership is None:
        raise ValueError("Foreign Gold proof")
    request = reader.take(32)
    reader.take(32)
    reader.field(10_000)
    if membership:
        # This form names the Gold's place among the Golds only, without its segment: the lower prime is its place.
        reader.take(48)
        reader.take(32 * reader.count())
    else:
        reader.field(len(payload))
        reader.take(4)
        reader.take(32 * reader.count())
        reader.take(8)
    lower = _lower_prime(reader.field(len(payload)))
    reader.end()
    return request, lower


class CompactGoldRosettes:
    def __init__(self, gateway, database):
        self.gateway = gateway
        self.database = database
        self.revision = 0       # moves with the waiting claims: the relay rebuilds its list only then
        self._swept = None, None
        with closing(sqlite3.connect(database)) as db, db:
            db.execute("""CREATE TABLE IF NOT EXISTS compact_gold_rosette_claims (
                       genesis TEXT NOT NULL, gap TEXT NOT NULL, entry BLOB NOT NULL,
                       PRIMARY KEY(genesis,gap))""")
            db.execute("""CREATE TABLE IF NOT EXISTS compact_gold_rosette_reserve (
                       genesis TEXT NOT NULL, gap TEXT NOT NULL, entry BLOB NOT NULL, anchor TEXT NOT NULL,
                       PRIMARY KEY(genesis,gap))""")
            db.execute("""CREATE INDEX IF NOT EXISTS compact_gold_rosette_anchor
                       ON compact_gold_rosette_reserve(genesis,anchor,gap)""")
            db.execute("""CREATE TABLE IF NOT EXISTS compact_gold_rosette_heads (
                       genesis TEXT NOT NULL, anchor TEXT NOT NULL, checked TEXT NOT NULL,
                       PRIMARY KEY(genesis,anchor))""")
            for table in ("claims", "reserve"):
                db.execute(f"""CREATE INDEX IF NOT EXISTS compact_gold_rosette_{table}_request
                           ON compact_gold_rosette_{table}(genesis,substr(entry,1,32))""")

    @staticmethod
    def _confirmed(db, genesis, head, gap, wire, *, staged=False):
        # A concurrent offer may have replaced our snapshot. Never remove its
        # new entry or a pending alternative for the same gap.
        removed = db.execute("""DELETE FROM compact_gold_rosette_claims
                                WHERE genesis=? AND gap=? AND entry=?""", (genesis, gap, wire))
        returned = db.execute("""DELETE FROM compact_gold_rosette_reserve
                                 WHERE genesis=? AND gap=? AND entry=? AND anchor=''""", (genesis, gap, wire))
        if not staged and not removed.rowcount and not returned.rowcount:
            return
        added = db.execute("INSERT OR IGNORE INTO compact_gold_rosette_reserve VALUES (?,?,?,?)",
                           (genesis, gap, wire, head))
        if added.rowcount:
            db.execute("INSERT OR IGNORE INTO compact_gold_rosette_heads VALUES (?,?,?)", (genesis, head, head))

    def _recover(self, head, genesis):
        """Check a bounded number of confirmation heads. Never call Core under a write lock."""
        with closing(sqlite3.connect(self.database, timeout=0)) as db:
            anchors = db.execute("""SELECT rowid,anchor FROM compact_gold_rosette_heads
                                    WHERE genesis=? AND anchor<>? AND checked<>? ORDER BY rowid LIMIT ?""",
                                 (genesis, head, head, _ANCHORS_PER_BLOCK)).fetchall()
            for row, anchor in anchors:
                if not _hash(anchor):
                    continue
                depth = None
                try:
                    header = self.gateway._call("getblockheader", [anchor])
                    if (type(header) is dict and header.get("hash") == anchor
                            and type(header.get("confirmations")) is int):
                        depth = header["confirmations"]
                except CoreObservationError:
                    pass  # Leave it in reserve. The active queue still gets a turn.
                with db:
                    key = (genesis, anchor)
                    if not db.execute("""DELETE FROM compact_gold_rosette_heads
                                         WHERE genesis=? AND anchor=? AND rowid=?""", (*key, row)).rowcount:
                        continue
                    if depth == -1:
                        # A displaced proof can be invalid on this branch. Leave it behind
                        # active claims until it passes the ordinary verifier again.
                        db.execute("""UPDATE compact_gold_rosette_reserve SET anchor=''
                                      WHERE genesis=? AND anchor=?""", key)
                        self.revision += 1
                    elif depth is not None and depth > _KEEP_DEPTH:
                        db.execute("DELETE FROM compact_gold_rosette_reserve WHERE genesis=? AND anchor=?", key)
                    else:
                        # Reinsert at the tail. A busy or unreadable old anchor cannot starve the others.
                        db.execute("INSERT INTO compact_gold_rosette_heads VALUES (?,?,?)", (*key, head))

    def _checked(self, head, script):
        try:
            result = self.gateway.rpc.call("getpgnrosetteclaims", [head, script])
        except CoreRpcError as error:
            if error.code in (-8, -25):
                raise InvalidScope("Rosette claim rejected at the selected Gold tip") from None
            raise CoreObservationError("Native rosette verifier unavailable") from error
        _wire(type(result) is dict and result.get("head") == head
              and isinstance(result.get("claims"), list) and bool(result["claims"]), "verified rosette claims")
        rows = []
        for claim in result["claims"]:
            _wire(type(claim) is dict and _hash(claim.get("gap")) and _hash(claim.get("request"))
                  and type(claim.get("confirmed")) is bool, "verified rosette claim identity")
            try:
                wire = canonical_hex(claim["entry"])
                key = claim_wire_key(wire)
                if key[0][::-1].hex() != claim["request"]:
                    raise ValueError("Conflicting request")
            except (KeyError, TypeError, ValueError) as error:
                raise CoreObservationError("Invalid native rosette claim encoding") from error
            rows.append((claim["gap"], key, wire, claim["confirmed"]))
        return rows

    def stage(self, payload):
        if (type(payload) is not dict or set(payload) != {"head_hash", "claims"}
                or not _hash(payload["head_hash"]) or not isinstance(payload["claims"], str)
                or not 0 < len(payload["claims"]) <= 2 * MAX_GOLD_SCRIPT_BYTES):
            raise InvalidScope("Expected a bounded Gold rosette claim output")
        try:
            pushed_payload(canonical_hex(payload["claims"]), ROSETTE_TAG)
        except ValueError:
            raise InvalidScope("Expected a canonical Gold rosette claim output") from None
        head = self.gateway._ready_head(payload["head_hash"], "Gold rosette claims")
        rows = self._checked(head["head_hash"], payload["claims"])
        self.gateway._ready_head(head["head_hash"], "Gold rosette claims")
        genesis = self.gateway.genesis
        try:
            with closing(sqlite3.connect(self.database)) as db, db:
                removed = False
                for gap, _, wire, confirmed in rows:
                    if confirmed:
                        self._confirmed(db, genesis, head["head_hash"], gap, wire, staged=True)
                    else:
                        if db.execute("DELETE FROM compact_gold_rosette_reserve WHERE genesis=? AND gap=?",
                                      (genesis, gap)).rowcount:
                            removed = True
                        db.execute("""INSERT INTO compact_gold_rosette_claims VALUES (?,?,?)
                                   ON CONFLICT(genesis,gap) DO UPDATE SET entry=excluded.entry""", (genesis, gap, wire))
                if removed:
                    db.execute("""DELETE FROM compact_gold_rosette_heads WHERE genesis=? AND NOT EXISTS (
                                  SELECT 1 FROM compact_gold_rosette_reserve WHERE genesis=?
                                  AND anchor=compact_gold_rosette_heads.anchor)""", (genesis, genesis))
        except sqlite3.Error as error:
            raise CoreObservationError("Gold rosette claim queue is unavailable") from error
        self.revision += 1
        return {"schema": "PGN_LIGHT_ROSETTE_CLAIMS_V1", **head, "verified": len(rows),
                "combined_rosettes_retained": True}

    # ------------------------------------------------------------ claims travelling between nodes
    def held(self, entry):
        """True when this exact claim is held, False when another proof of the same near miss is, else None."""
        key = claim_wire_key(entry)
        found = None
        with closing(sqlite3.connect(self.database)) as db:
            for table in ("claims", "reserve"):
                for wire, in db.execute(f"""SELECT entry FROM compact_gold_rosette_{table}
                                            WHERE genesis=? AND substr(entry,1,32)=?""",
                                        (self.gateway.genesis, entry[:32])):
                    if wire == entry:
                        return True
                    try:
                        if type(wire) is bytes and claim_wire_key(wire) == key:
                            found = False
                    except ValueError:
                        pass
        return found

    def room(self):
        with closing(sqlite3.connect(self.database)) as db:
            return db.execute("SELECT COUNT(*) FROM compact_gold_rosette_claims WHERE genesis=?",
                              (self.gateway.genesis,)).fetchone()[0] < MAX_WAITING

    def check(self, head, entry):
        """Core's verdict on one neighbour's claim at this head: (gap, key, wire, confirmed)."""
        rows = self._checked(head, rosette_batch([(claim_wire_key(entry), entry)]))
        if len(rows) != 1 or rows[0][2] != entry:
            raise CoreObservationError("Core answered for another rosette claim")
        return rows[0]

    def receive(self, row):
        """Keep a neighbour's claim Core verified here. A near miss already held keeps the proof it has."""
        gap, _, wire, confirmed = row
        if confirmed:
            return False
        genesis = self.gateway.genesis
        with closing(sqlite3.connect(self.database)) as db, db:
            added = db.execute("""INSERT OR IGNORE INTO compact_gold_rosette_claims SELECT ?,?,? WHERE NOT EXISTS (
                                  SELECT 1 FROM compact_gold_rosette_reserve WHERE genesis=? AND gap=?)""",
                               (genesis, gap, wire, genesis, gap)).rowcount > 0
        self.revision += added
        return added

    def waiting(self, limit):
        """The unpaid claims held here, oldest first, within a bounded count and size."""
        entries, size = [], 0
        with closing(sqlite3.connect(self.database)) as db:
            for wire, _ in self._oldest(db, self.gateway.genesis, "entry"):
                if type(wire) is not bytes:
                    continue
                size += len(wire)
                if len(entries) >= limit or size > _ANNOUNCED_BYTES:
                    break
                entries.append(wire)
        return entries

    @staticmethod
    def _oldest(db, genesis, columns):
        # Read in arrival order. NOT INDEXED: an index would make SQLite sort a copy of every proof.
        return chain(
            db.execute(f"""SELECT {columns},0 FROM compact_gold_rosette_claims NOT INDEXED
                           WHERE genesis=? ORDER BY rowid""", (genesis,)),
            db.execute(f"""SELECT {columns},1 FROM compact_gold_rosette_reserve NOT INDEXED
                           WHERE genesis=? AND anchor='' ORDER BY rowid""", (genesis,)))

    def sweep(self, head):
        """Set aside what the blocks up to this head paid, a bounded number of claims per call.

        Every node now holds the claims of all miners, and one that finds no Gold would keep the paid ones for
        ever: announced again, and first in line at its next Gold. Returns False once nothing is left to look at."""
        genesis = self.gateway.genesis
        if self._swept[0] != head:
            self._recover(head, genesis)
            self._swept = head, 0
        after = self._swept[1]
        if after is None:
            return False
        with closing(sqlite3.connect(self.database)) as db:
            rows = db.execute("""SELECT rowid,gap,entry FROM compact_gold_rosette_claims NOT INDEXED
                                 WHERE genesis=? AND rowid>? ORDER BY rowid LIMIT ?""",
                              (genesis, after, _SWEEP)).fetchall()
        entries = {}
        for _, gap, wire in rows:
            try:
                if type(wire) is bytes:
                    entries.setdefault(claim_wire_key(wire), (gap, wire))
            except ValueError:
                continue
        if entries:
            self._settle(head, self._qualified(head, [(gap, key, wire) for key, (gap, wire) in entries.items()]))
        self._swept = head, rows[-1][0] if len(rows) == _SWEEP else None
        return self._swept[1] is not None

    # ------------------------------------------------------------ the claims one Gold block carries
    def _qualified(self, head, entries):
        """Verify at the publication tip so a reorganization cannot make an old queued claim invalidate the
        winning Gold block."""
        script = rosette_batch((key, wire) for _, key, wire in entries)
        try:
            return self._checked(head, script)
        except InvalidScope:
            if len(entries) == 1:
                return []
            middle = len(entries) // 2
            return self._qualified(head, entries[:middle]) + self._qualified(head, entries[middle:])

    def _settle(self, head, verified, returning=()):
        """Set paid claims aside, and put back in line those a reorganisation returned."""
        genesis = self.gateway.genesis
        confirmed = [(gap, wire) for gap, _, wire, seen in verified if seen]
        if not confirmed and not returning:
            return
        try:
            with closing(sqlite3.connect(self.database)) as db, db:
                for gap, wire in confirmed:
                    self._confirmed(db, genesis, head, gap, wire)
                for gap, _, wire, seen in verified:
                    if seen or gap not in returning:
                        continue
                    removed = db.execute("""DELETE FROM compact_gold_rosette_reserve
                                           WHERE genesis=? AND gap=? AND entry=? AND anchor=''""",
                                         (genesis, gap, wire))
                    if removed.rowcount:
                        db.execute("INSERT OR IGNORE INTO compact_gold_rosette_claims VALUES (?,?,?)",
                                   (genesis, gap, wire))
        except sqlite3.Error as error:
            raise CoreObservationError("Gold rosette claim queue is unavailable") from error
        self.revision += 1

    @staticmethod
    def _later_in_range(wire, gold):
        """A near miss found after this Gold in the Gold's own range waits for the next Gold (Robert)."""
        request, position = gold
        if wire[:32] != request:
            return False
        try:
            return position is None or claim_position(wire)[1] > position
        except ValueError:
            return True

    def _select(self, max_bytes, body, keys, gaps, tried, gold):
        selected, returning = [], set()
        keys = set(keys)
        try:
            with closing(sqlite3.connect(self.database)) as db:
                # Stream both tables from one snapshot.
                db.execute("BEGIN")
                for gap, wire, retry in self._oldest(db, self.gateway.genesis, "gap,entry"):
                    if type(wire) is not bytes or body + len(wire) + 80 > max_bytes or gap in gaps or (gap, wire) in tried:
                        continue
                    # A damaged row or a second claim for the same record must not stop the
                    # Gold block: rosette_batch would refuse the whole set with a ValueError.
                    try:
                        key = claim_wire_key(wire)
                    except ValueError:
                        continue
                    if key in keys or (gold is not None and self._later_in_range(wire, gold)):
                        continue
                    keys.add(key)
                    if retry:
                        returning.add(gap)
                    selected.append((gap, key, wire))
                    body += len(wire)
        except sqlite3.Error as error:
            raise CoreObservationError("Gold rosette claim queue is unavailable") from error
        return selected, returning

    def for_block(self, head, max_bytes, gold=None):
        """The claims of all finders this Gold block carries, oldest first; the rest waits for the next Gold.

        gold: the (request, native proof) of a further Gold of an already audited range. A range's first Gold
        needs none: Core takes the near misses of a range only once a block carries its audit."""
        if max_bytes <= 0:
            self._nothing_carried(head, max_bytes, None, "no room left")
            return None
        if gold is not None:
            request, proof = canonical_hex(gold[0], 32)[::-1], gold[1]
            try:
                owner, position = gold_position(proof)
                if owner != request:
                    position = None
            except ValueError:
                position = None  # its place is unreadable: every near miss of its own range waits
            gold = request, position
        # Admission is bounded by the remaining base block bytes, after audits.
        try:
            self._recover(head, self.gateway.genesis)
        except sqlite3.Error:
            pass  # A busy reserve must not withhold normal claims or a Gold.
        claims, gaps, tried, body = {}, set(), set(), 0
        for _ in range(_SELECTIONS):
            selected, returning = self._select(max_bytes, body, claims, gaps, tried, gold)
            if not selected:
                break
            try:
                verified = self._qualified(head, selected)
                self._settle(head, verified, returning)
            except CoreObservationError:
                if not claims:
                    self._nothing_carried(head, max_bytes, gold, "Core could not verify them")
                    raise
                break  # what is verified already still rides
            before = len(claims)
            for gap, key, wire, seen in verified:
                if not seen and gap not in gaps:
                    claims[key] = wire
                    body += len(wire)
                gaps.add(gap)  # carried here or paid already: no other proof of it rides in this block
            if len(claims) - before == len(selected):
                break  # every claim that fits is in
            tried.update((gap, wire) for gap, _, wire in selected)
        if claims:
            return rosette_batch(claims.items())
        self._nothing_carried(head, max_bytes, gold, "none to carry")
        return None

    def _nothing_carried(self, head, max_bytes, gold, why):
        """One journal line when a Gold leaves without rosettes: the near misses waiting here, and those of its own
        range kept for a later Gold because they lie after it (banc 2, 18 Dec 2026). It only reads."""
        genesis, waiting, later = self.gateway.genesis, 0, 0
        try:
            with closing(sqlite3.connect(self.database)) as db:
                for table, waits in (("claims", ""), ("reserve", " AND anchor=''")):
                    waiting += db.execute(f"""SELECT COUNT(*) FROM compact_gold_rosette_{table} NOT INDEXED
                                             WHERE genesis=?{waits}""", (genesis,)).fetchone()[0]
                    if gold is not None:
                        later += sum(type(wire) is bytes and self._later_in_range(wire, gold) for wire, in db.execute(
                            f"""SELECT entry FROM compact_gold_rosette_{table}
                                WHERE genesis=? AND substr(entry,1,32)=?{waits}""", (genesis, gold[0])))
        except sqlite3.Error as error:
            logging.warning("Gold at %s carries no rosette (%s); rosette store unreadable: %s", head, why, error)
            return
        logging.warning("Gold at %s carries no rosette (%s): %d waiting here, %d of its own range after its place, "
                        "%d bytes of room", head, why, waiting, later, max_bytes)
