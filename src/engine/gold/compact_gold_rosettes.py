"""Hold independently verified near-miss claims until a Gold block carries them."""

from contextlib import closing
from itertools import chain
import sqlite3

from gold_audit_proof import MAX_GOLD_SCRIPT_BYTES, ROSETTE_TAG, rosette_batch
from gold_publication import pushed_payload
from horizon_core_rpc import CoreRpcError
from horizon_gold_proof import canonical_hex, compact
from light_gateway import CoreObservationError, InvalidScope, _hash, _wire
from relay_open_audits import SETTLE_DEPTH as _KEEP_DEPTH

# One new confirmation head per tip plus one older head to catch up after
# downtime. Queue scheduling never determines eligibility or payment.
_ANCHORS_PER_BLOCK = 1 + 1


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

class CompactGoldRosettes:
    def __init__(self, gateway, database):
        self.gateway = gateway
        self.database = database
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
        return {"schema": "PGN_LIGHT_ROSETTE_CLAIMS_V1", **head, "verified": len(rows),
                "combined_rosettes_retained": True}

    def for_block(self, head, max_bytes):
        if max_bytes <= 0:
            return None
        genesis = self.gateway.genesis
        selected = []
        keys = set()
        returning = set()
        body = 0
        # Admission is bounded by the remaining base block bytes, after audits.
        try:
            self._recover(head, genesis)
        except sqlite3.Error:
            pass  # A busy reserve must not withhold normal claims or a Gold.
        try:
            with closing(sqlite3.connect(self.database)) as db:
                # Stream both indexes from one snapshot. A combined ORDER BY
                # would copy the entire proof queue into a temporary sort.
                db.execute("BEGIN")
                active = db.execute("""SELECT gap,entry,0 FROM compact_gold_rosette_claims
                                       WHERE genesis=? ORDER BY gap""", (genesis,))
                retries = db.execute("""SELECT gap,entry,1 FROM compact_gold_rosette_reserve
                                        WHERE genesis=? AND anchor='' ORDER BY gap""", (genesis,))
                for gap, wire, retry in chain(active, retries):
                    if type(wire) is not bytes or body + len(wire) + 80 > max_bytes:
                        continue
                    # A damaged row or a second claim for the same record must not stop the
                    # Gold block: rosette_batch would refuse the whole set with a ValueError.
                    try:
                        key = claim_wire_key(wire)
                    except ValueError:
                        continue
                    if key in keys:
                        continue
                    keys.add(key)
                    if retry:
                        returning.add(gap)
                    selected.append((gap, key, wire))
                    body += len(wire)
        except sqlite3.Error as error:
            raise CoreObservationError("Gold rosette claim queue is unavailable") from error
        if not selected:
            return None

        # Verify at the publication tip so a reorganization cannot make an
        # old queued claim invalidate the winning Gold block.
        def qualified(entries):
            script = rosette_batch((key, wire) for _, key, wire in entries)
            try:
                return self._checked(head, script)
            except InvalidScope:
                if len(entries) == 1:
                    return []
                middle = len(entries) // 2
                return qualified(entries[:middle]) + qualified(entries[middle:])

        verified = qualified(selected)
        confirmed = [(gap, wire) for gap, _, wire, seen in verified if seen]
        if confirmed or returning:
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
        claims = [(key, wire) for _, key, wire, seen in verified if not seen]
        return rosette_batch(claims) if claims else None
