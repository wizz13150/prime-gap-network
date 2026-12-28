"""Hold independently verified near-miss claims until a Gold block carries them.

The claims of every finder wait here, not only this node's own: each one travels neighbour to neighbour
(relay_reports.RosetteKind) and the next Gold block of any miner carries them all, oldest first, up to the
bytes the block has left (Robert, 17 Dec 2026). Core pays each claim to the owner of its report and refuses
a near miss already paid, so a claim held by many nodes is still paid once.
"""

from contextlib import closing
from decimal import Decimal, localcontext
from hashlib import sha256
from itertools import chain
import json
import logging
import sqlite3
from time import time

from gold_audit_proof import GoldReport, MAX_GOLD_SCRIPT_BYTES, ROSETTE_TAG, rosette_batch
from gold_chain_rules import rules_for
from gold_publication import pushed_payload
from horizon_core_rpc import CoreRpcError
from horizon_gold_proof import canonical_hex, compact
from horizon_gold_publications import Reader
from light_gateway import CoreObservationError, HeadChanged, InvalidScope, _hash, _wire
from relay_open_audits import SETTLE_DEPTH as _KEEP_DEPTH
from self_reservations import reading

# One new confirmation head per tip plus one older head to catch up after
# downtime. Queue scheduling never determines eligibility or payment.
_ANCHORS_PER_BLOCK = 1 + 1
# Selections one Gold block may make: claims another Gold just paid, or Core refuses at this tip, leave room
# for the claims behind them. The sweep at each new head makes a second selection rare.
_SELECTIONS = 4
_SWEEP = 32             # waiting claims looked at again per relay turn after a new head
MAX_WAITING = 8192      # claims held before neighbours' ones wait at their sender (about 32 MB); own ones always enter
_ANNOUNCED_BYTES = 8 << 20
# Claims handed over with their report, before a block carries its audit: Core cannot judge them yet. They wait here
# like Bitcoin's orphan transactions for their parent (TxOrphanage), bounded, and are judged again at each new head.
MAX_EARLY = 16384
MAX_EARLY_BYTES = 64 << 20
MAX_EARLY_REPORT_BYTES = 2 * MAX_GOLD_SCRIPT_BYTES  # what one rosette-claims call can carry
# No near miss is dropped for being late (Alex, 23 Dec 2026): each one waits for the block of its ticket. Only a full
# table forgets, to take new ones, and only those older than a day.
_EARLY_FORGOTTEN = 86400
# Those handed over at another node take half of the room at most: this node's own miners always find theirs.
MAX_EARLY_RELAYED = MAX_EARLY // 2
MAX_EARLY_RELAYED_BYTES = MAX_EARLY_BYTES // 2
_EARLY_STATES = 100         # keys per getpgnauditstate call (Core's batch bound)
_EARLY_JUDGED = 64          # audited reports whose early claims are judged in one relay turn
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


def _claims(script):
    """The payload of a canonical rosette claim output, its reader at the first claim, and how many it holds."""
    payload = pushed_payload(canonical_hex(script), ROSETTE_TAG)
    reader = Reader(payload)
    reader.domain(b"PGN/GOLD-ROSETTE-CLAIMS/2\0" if payload.startswith(b"PGN/GOLD-ROSETTE-CLAIMS/2\0")
                  else b"PGN/GOLD-ROSETTE-CLAIMS/1\0")
    return payload, reader, reader.count()


def rosettes_in(script):
    return _claims(script)[2]


def rosette_entries(script):
    """Each claim of a canonical rosette claim output, with its key, as rosette_batch takes them."""
    payload, reader, count = _claims(script)
    entries = []
    for _ in range(count):
        start = reader.at
        reader.take(32)
        opens_roots = int.from_bytes(reader.take(4), "little") >> 31
        reader.count()
        reader.take(32 * reader.count())
        reader.field(len(payload))
        reader.field(len(payload))
        if opens_roots:
            reader.take(64)
        entry = payload[start:reader.at]
        entries.append((claim_wire_key(entry), entry))
    reader.end()
    return entries


def _key_or_none(wire):
    try:
        return claim_wire_key(wire) if type(wire) is bytes else None
    except ValueError:
        return None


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


def _below_window(entry, target_q16):
    """Whether this near miss is more than three below the Gold target: no block pays it."""
    try:
        reader = Reader(entry)
        reader.take(36)
        reader.count()
        reader.take(32 * reader.count())
        reader.field(len(entry))
        pair = Reader(reader.field(len(entry)))
        pair.domain(b"PGN certified gap V" + (b"2" if pair.data[19:20] == b"2" else b"1") + b"\0")
        lower, gap = pair.integer(), pair.integer()
        with localcontext() as context:
            context.prec = 60
            return gap * 65536 < Decimal(lower).ln() * (target_q16 - 3 * 65536)
    except ValueError:
        return False  # Core judges it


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


def _preview_record(entry):
    """Match the exact committed record. This does not certify primes or payment."""
    request, slot, record = claim_wire_key(entry)
    r = Reader(entry)
    r.take(32)
    combined = int.from_bytes(r.take(4), "little") >> 31
    r.count()
    if slot >= 100 or r.count() != 7:
        raise ValueError("Invalid rosette inclusion path")
    path = [r.take(32) for _ in range(7)]
    raw = r.field(32768)
    cert = Reader(r.field(MAX_GOLD_SCRIPT_BYTES))
    cert.domain(b"PGN certified gap V" + (b"2" if cert.data[19:20] == b"2" else b"1") + b"\0")
    lower, gap = cert.integer(), cert.integer()
    if lower < 3 or not 0 < gap <= 1 << 32:
        raise ValueError("Invalid rosette pair")
    s = Reader(raw)
    s.domain(b"PGN segment result V1\0")
    ticket = s.take(32)
    start, width = s.integer(), s.integer()
    if not width or s.count() != 100 or s.count() != slot:
        raise ValueError("Invalid rosette segment")
    count = s.count()
    if not record < count <= 100:
        raise ValueError("Missing rosette record")
    position = start + width * slot // 100
    for i in range(count):
        delta, distance, merit = s.integer(), s.integer(), s.count()
        position += delta
        if ((i and not delta) or not distance or merit >= 1 << 32
                or position >= start + width * (slot + 1) // 100
                or (i == record and (position, distance) != (lower, gap))):
            raise ValueError("Rosette does not match the committed record")
    s.end()
    node, n = sha256(raw).digest(), 100
    for sibling in path:
        if slot + 1 == n and n % 2 and sibling != node:
            raise ValueError("Noncanonical rosette branch")
        pair = sibling + node if slot % 2 else node + sibling
        node = sha256(b"PGN result node V1\0" + pair).digest()
        slot, n = slot // 2, (n + 1) // 2

    def integer(value):
        size = (value.bit_length() + 7) // 8
        return compact(size) + value.to_bytes(size, "big")

    identity = ticket + integer(start) + integer(width) + compact(100)
    root = sha256(b"PGN range root V1\0" + identity + node).digest()
    if combined:
        if r.take(32) != root:
            raise ValueError("Rosette opening differs from the report")
        root = sha256(b"PGN/GOLD-SCIENTIFIC-ROOT/2\0" + root + r.take(32)).digest()
    r.end()
    return (request[::-1].hex(), ticket.hex(), start, start + width, root.hex()), (lower, gap)


class CompactGoldRosettes:
    def __init__(self, gateway, database, *, clock=time):
        self.gateway = gateway
        self.database = database
        self.clock = clock
        self.revision = 0       # moves with the waiting claims: the relay rebuilds its list only then
        self.early_revision = 0  # the same for the claims waiting for their audit
        self._swept = None, None
        self._ripened = None    # the head at which the early claims were last judged
        self._seen = None, None  # a head and its Gold target: preview shows the early claims it would pay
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
            db.execute("""CREATE TABLE IF NOT EXISTS compact_gold_rosette_early (
                       genesis TEXT NOT NULL, request TEXT NOT NULL, entry BLOB NOT NULL, received INTEGER NOT NULL,
                       PRIMARY KEY(genesis,entry))""")
            for table in ("claims", "reserve"):
                db.execute(f"""CREATE INDEX IF NOT EXISTS compact_gold_rosette_{table}_request
                           ON compact_gold_rosette_{table}(genesis,substr(entry,1,32))""")

    def _preview_binding(self, db, state, lease, row, audit):
        """Use the physical request even when the page presents the owner's audit key."""
        from ticket_intent import _id, _tagged_hash
        request = lease.get("ticket_request", lease["request"])
        owner, root = lease["miner_script"], lease["report_root"]
        number = int(lease["ticket_number"]) - 1  # its place; the range of the chain differs since the search moved
        start = int(state["range_origin"]) + number * int(state["ticket_width"])
        end = min(start + int(state["ticket_width"]), int(state["range_limit"]))
        ticket = _id(_tagged_hash("PGN/TICKET-LANE-TICKET/1", _id(request))).hex()
        if (number < 0 or start >= end or (str(start), str(end)) != (lease["start"], lease["end"])
                or row.get("ticket_request", request) != request or row.get("ticket", ticket) != ticket
                or row.get("miner_script") != owner or row.get("report_root") != root or not _hash(root)
                or audit.get("miner_script", owner) != owner or audit.get("report_root", root) != root):
            return None
        if row.get("source") == "gateway_pending":
            if lease.get("source") != "gateway_pending" or row.get("scientific_accepted") is not False:
                return None
            saved = db.execute("""SELECT range_hex,round,actor_script,count_root,scientific_root
                                  FROM compact_gold_reports WHERE genesis=? AND request_id=?""",
                               (self.gateway.genesis, request)).fetchone()
            physical = rules_for(self.gateway.genesis).ticket_range(number + 1)
            if not saved or int(saved[0], 16) != physical or saved[2] != owner:
                return None
            report = GoldReport(self.gateway.genesis, request, physical, saved[1], owner, saved[3], saved[4])
            if report.identity[::-1].hex() != root:
                return None
            science = report.scientific_root
        else:
            science = audit["details_root"]
            if (not _hash(science) or row.get("ticket") != ticket or row.get("scientific_accepted") is not True
                    or row["height"] != lease["settlement_height"] or audit.get("audited") is not True):
                return None
        return request, ticket, start, end, science

    def preview(self, view, head):
        """Read a bounded slice of the existing queues, never taking the writer's lock or calling Core."""
        import json
        state = view["state"]
        if (view.get("kind") != "tickets" or state.get("genesis") != self.gateway.genesis
                or state.get("bestblockhash") != head["head_hash"] or state.get("height") != head["head_height"]
                or not 0 < len(view["reports"]) <= 100):
            return
        leases = {item["request"]: item for item in state["leases"]}
        audits = {item["request_id"]: item for item in view["audits"]}
        bindings, pairs = {}, {}
        with closing(sqlite3.connect(self.database, timeout=0)) as db:
            db.execute("BEGIN")
            for row in view["reports"]:
                key = row["request_id"]
                try:
                    lease = leases[key]
                    scope = self._preview_binding(db, state, lease, row, audits.get(key, {}))
                except (KeyError, TypeError, ValueError, OverflowError, sqlite3.Error):
                    continue
                if scope:
                    # A wire entry contains no owner. Never guess between two competing generations.
                    bindings[scope] = None if scope in bindings else (lease, row)
            if not bindings:
                return
            requests = sorted({key[0] for key in bindings})
            slots = ",".join("?" * len(requests))
            claims = db.execute(f"""SELECT entry FROM compact_gold_rosette_claims
                                    WHERE genesis=? AND substr(entry,1,32) IN ({slots})
                                    AND length(entry)<=? LIMIT 512""",
                                (self.gateway.genesis, *(bytes.fromhex(k)[::-1] for k in requests), MAX_GOLD_SCRIPT_BYTES))
            early = db.execute(f"""SELECT entry FROM compact_gold_rosette_early
                                   WHERE genesis=? AND request IN ({slots})
                                   AND length(entry)<=? LIMIT 512""",
                               (self.gateway.genesis, *requests, MAX_GOLD_SCRIPT_BYTES))
            remaining = 2 * MAX_GOLD_SCRIPT_BYTES
            starts = self._start_targets()  # a ticket may have started with a lower target than the present one
            lowest = min(target for _, target in starts) if starts else self._seen[1]
            for source in (claims, early):
                for entry, in source:
                    if type(entry) is not bytes:
                        continue
                    remaining -= len(entry)
                    if remaining < 0:
                        break
                    try:
                        scope, pair = _preview_record(entry)
                    except (ValueError, OverflowError):
                        continue
                    if not bindings.get(scope):
                        continue
                    if source is early and lowest and _below_window(entry, lowest):
                        continue
                    group = pairs.setdefault(scope, {})
                    if pair in group or len(group) >= 128:
                        continue
                    lower, gap = pair
                    # Inclusion is observable, unlike the identity of the eventual payee.
                    group[pair] = [str(lower), str(gap)]
        budget = min(65536, 524288 - len(json.dumps(view, separators=(",", ":"))))
        for scope, found in pairs.items():
            lease, row = bindings[scope]
            preview = dict(genesis=self.gateway.genesis, head=head["head_hash"], request=scope[0],
                           details_root=scope[4], pairs=list(found.values()),
                           **{key: lease[key] for key in ("ticket_number", "start", "end", "miner_script", "report_root")})
            size = len(json.dumps({"rosette_preview": preview}, separators=(",", ":")))
            if size <= budget:
                row["rosette_preview"] = preview
                budget -= size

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
        tip, batch, processed = head["head_hash"], None, ()
        try:
            rows = self._checked(tip, payload["claims"])
        except InvalidScope:
            requests = self._too_early(tip, payload["claims"])
            # Its audit may already be in a block, one claim of it refused for another reason: judged now.
            audited = self._audited(tip, requests)
            rows, processed, small = self._judge(tip, audited)
            self._see_target(tip)
            batch = {key for key, _ in rosette_entries(payload["claims"])}
        self.gateway._ready_head(tip, "Gold rosette claims")
        self._keep(tip, rows, processed)
        verified, early = len(rows), 0
        if batch is not None:
            # Claims of the same reports that waited here were judged too: the answer is about this batch alone, for its
            # owner drops it once all of it is kept. One refused now is not, even if another offer of the same batch set
            # it aside again meanwhile. A near miss no block pays is not refused: its owner would send the others again
            # one by one.
            verified = len(batch & {key for _, key, _, _ in rows})
            early = len(batch & (small | self._waiting([request for request in requests if request not in audited])))
            if not verified and not early:
                raise InvalidScope("Rosette claim rejected at the selected Gold tip")
        return {"schema": "PGN_LIGHT_ROSETTE_CLAIMS_V1", **head, "verified": verified, "early": early,
                "combined_rosettes_retained": True}

    def _keep(self, head, rows, processed=()):
        """Queue the claims Core verified at this head and set aside those a block already paid; in the same
        transaction, take the judged early claims out of their table (never before: Astra, 20 Dec 2026, 16:16)."""
        genesis = self.gateway.genesis
        try:
            with closing(sqlite3.connect(self.database)) as db, db:
                removed = False
                for gap, _, wire, confirmed in rows:
                    if confirmed:
                        self._confirmed(db, genesis, head, gap, wire, staged=True)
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
                for wire in processed:
                    db.execute("DELETE FROM compact_gold_rosette_early WHERE genesis=? AND entry=?", (genesis, wire))
        except sqlite3.Error as error:
            raise CoreObservationError("Gold rosette claim queue is unavailable") from error
        self.revision += 1
        self.early_revision += bool(processed)

    # ------------------------------------------------------------ claims handed over before their audit's block
    def _too_early(self, head, script):
        """Core refuses a near miss until a block carries its audit. Its owner hands it over with its report and may
        never come back: computing its next ticket, it no longer looks (bench zero-doublon41-w25, 20 Dec 2026, plages
        71 and 34: no claim ever reached a node). The claims of a report this node holds wait here, judged again once
        a block carries the audit, as Bitcoin keeps an orphan transaction until its parent arrives (TxOrphanage).
        Bounded in count and bytes, per report and in all; one claim per near miss. Returns the requests named."""
        try:
            entries = rosette_entries(script)
        except ValueError:
            raise InvalidScope("Rosette claim rejected at the selected Gold tip") from None
        now = int(self.clock())
        requests = sorted({key[0][::-1].hex() for key, _ in entries})
        refused = InvalidScope("Rosette claim rejected at the selected Gold tip")
        try:
            with closing(sqlite3.connect(self.database, timeout=30, isolation_level=None)) as db:
                db.execute("BEGIN IMMEDIATE")  # the bounds and the insertion in one writer (Astra, point a)
                try:
                    added = self._add_early(db, requests, entries, now, refused)
                    db.execute("COMMIT")
                except BaseException:
                    db.execute("ROLLBACK")
                    raise
        except sqlite3.Error as error:
            raise CoreObservationError("Gold rosette claim queue is unavailable") from error
        self.early_revision += bool(added)
        return requests

    def keep_with_report(self, db, request, script):
        """Keep the near misses that came in the same request as their report, in the transaction that stores it: a
        report this node has accepted never waits for its miner again (bench banc144-4hc, 24 Dec 2026, plage 96: the
        PC went off 79 s after its ticket, and ten rosettes waited 40 minutes for it to come back). Core judges them
        once a block carries the audit (_ripen). Returns how many wait here, 0 when they cannot be kept: the report is
        never refused for them, and its miner hands them over by the ordinary way."""
        try:
            entries = rosette_entries(script)
        except ValueError:
            return 0
        if any(key[0][::-1].hex() != request for key, _ in entries):
            return 0
        refused = InvalidScope("No room for the near misses of this report")
        try:
            self._add_early(db, [request], entries, int(self.clock()), refused)
        except InvalidScope:
            return 0
        return len(entries)

    def _add_early(self, db, requests, entries, now, refused):
        """The bounded insertion itself, inside the caller's transaction. No near miss is written when it raises refused."""
        genesis = self.gateway.genesis
        if db.execute("""SELECT 1 FROM sqlite_master WHERE type='table'
                         AND name='compact_gold_reports'""").fetchone() is None:
            raise refused
        for request in requests:
            if db.execute("SELECT 1 FROM compact_gold_reports WHERE genesis=? AND request_id=?",
                          (genesis, request)).fetchone() is None:
                raise refused  # not a report held here: nothing is kept for a stranger
        held = {}
        for request, wire in db.execute(f"""SELECT request, entry FROM compact_gold_rosette_early
                                            WHERE genesis=? AND request IN ({",".join("?" * len(requests))})""",
                                        (genesis, *requests)):
            held.setdefault(request, []).append(wire)
        keys = {request: {_key_or_none(wire) for wire in wires} for request, wires in held.items()}
        added = []
        for key, wire in entries:
            request = key[0][::-1].hex()
            if key in keys.setdefault(request, set()):
                continue  # one claim per near miss: a second encoding never waits beside the first
            keys[request].add(key)
            held.setdefault(request, []).append(wire)
            added.append((request, wire))

        def full():
            count, size = db.execute("""SELECT COUNT(*), COALESCE(SUM(LENGTH(entry)),0)
                FROM compact_gold_rosette_early WHERE genesis=?""", (genesis,)).fetchone()
            return count + len(added) > MAX_EARLY or size + sum(len(w) for _, w in added) > MAX_EARLY_BYTES

        if full():
            db.execute("DELETE FROM compact_gold_rosette_early WHERE genesis=? AND received<?",
                       (genesis, now - _EARLY_FORGOTTEN))
        if full() or any(sum(map(len, wires)) > MAX_EARLY_REPORT_BYTES for wires in held.values()):
            raise refused
        for request, wire in added:
            db.execute("INSERT OR IGNORE INTO compact_gold_rosette_early VALUES (?,?,?,?)",
                       (genesis, request, wire, now))
        return added

    # A claim waiting for its audit travels too (Alex, 23 Dec 2026: the rosettes of a report not audited yet showed at
    # the node of its miner alone). Core cannot judge it before the audit's block, but its place in the report can be
    # checked here: it opens the scientific root the report was signed with. A neighbour can therefore only pass on
    # what the owner of the report committed, and nothing is paid from here: _ripen asks Core as for any other.
    def early_known(self, entry):
        """True when this near miss waits here for its audit already, whatever the encoding of its proof."""
        key = claim_wire_key(entry)
        with closing(sqlite3.connect(self.database)) as db:
            return any(_key_or_none(wire) == key for wire in self._early_of(db, key[0]))

    def _early_of(self, db, request):
        # An entry starts with its request: the key of the table finds them, no other proof is read.
        return [wire for wire, in db.execute("""SELECT entry FROM compact_gold_rosette_early
                                                WHERE genesis=? AND entry BETWEEN ? AND ?""",
                                             (self.gateway.genesis, request, request + b"\xff" * 8))]

    def early_matches(self, entry):
        """Whether this claim opens the report held here for its ticket; None while no such report is held."""
        from ticket_intent import _id, _tagged_hash
        (request, ticket, _, _, root), _ = _preview_record(entry)  # ValueError: not one committed record
        with closing(sqlite3.connect(self.database)) as db:
            if db.execute("""SELECT 1 FROM sqlite_master WHERE type='table'
                             AND name='compact_gold_reports'""").fetchone() is None:
                return None
            row = db.execute("SELECT scientific_root FROM compact_gold_reports WHERE genesis=? AND request_id=?",
                             (self.gateway.genesis, request)).fetchone()
        if row is None:
            return None
        return row[0] == root and _id(_tagged_hash("PGN/TICKET-LANE-TICKET/1", _id(request))).hex() == ticket

    def early_room(self):
        with closing(sqlite3.connect(self.database)) as db:
            count, size = db.execute("""SELECT COUNT(*), COALESCE(SUM(LENGTH(entry)),0)
                                        FROM compact_gold_rosette_early WHERE genesis=?""",
                                     (self.gateway.genesis,)).fetchone()
        return count < MAX_EARLY_RELAYED and size < MAX_EARLY_RELAYED_BYTES

    def receive_early(self, entry):
        """Keep a neighbour's claim early_matches accepted, within the relayed share of the bounds. Returns whether
        it was added; one already here, or already judged by Core, is not."""
        key, genesis = claim_wire_key(entry), self.gateway.genesis
        request = key[0][::-1].hex()
        if self.held(entry) is not None:
            return False
        with closing(sqlite3.connect(self.database, timeout=30, isolation_level=None)) as db:
            db.execute("BEGIN IMMEDIATE")  # the bounds and the insertion in one writer, as _too_early
            try:
                count, size = db.execute("""SELECT COUNT(*), COALESCE(SUM(LENGTH(entry)),0)
                                            FROM compact_gold_rosette_early WHERE genesis=?""", (genesis,)).fetchone()
                wires = self._early_of(db, key[0])
                added = (count < MAX_EARLY_RELAYED and size + len(entry) <= MAX_EARLY_RELAYED_BYTES
                         and sum(map(len, wires)) + len(entry) <= MAX_EARLY_REPORT_BYTES
                         and all(_key_or_none(wire) != key for wire in wires))
                if added:
                    db.execute("INSERT OR IGNORE INTO compact_gold_rosette_early VALUES (?,?,?,?)",
                               (genesis, request, entry, int(self.clock())))
                db.execute("COMMIT")
            except BaseException:
                db.execute("ROLLBACK")
                raise
        self.early_revision += added
        return added

    def early_waiting(self, limit):
        """The claims waiting here for their audit that the neighbours are told of, the newest first."""
        entries, size = [], 0
        with closing(sqlite3.connect(self.database)) as db:
            for wire, in db.execute("""SELECT entry FROM compact_gold_rosette_early WHERE genesis=? AND received>=?
                                       ORDER BY rowid DESC LIMIT ?""",
                                    (self.gateway.genesis, int(self.clock()) - _EARLY_FORGOTTEN, limit)):
                if type(wire) is not bytes:
                    continue
                size += len(wire)
                if size > _ANNOUNCED_BYTES:
                    break
                entries.append(wire)
        return entries

    def _waiting(self, requests):
        with closing(sqlite3.connect(self.database)) as db:
            return {_key_or_none(wire) for wire, in db.execute(
                f"""SELECT entry FROM compact_gold_rosette_early WHERE genesis=?
                    AND request IN ({",".join("?" * len(requests))})""", (self.gateway.genesis, *requests))}

    def _audited(self, head, requests):
        """The requests whose audit a block of this branch carries, each with the height of the block that took its
        report and, once it judges them, the target of the start of the ticket: Core judges their near misses from then
        on, with that target, or with the one of that block before the rule (ticket_start_target.py). Core
        lists the audit of a Gold under its request, and the one of a ticket without a Gold under a key of its own
        (planned_gold_settlement asks both too): fifty requests a call, Core's own batch bound being a hundred.
        A node cut off for an hour archives the report before it sees that block: its owner is read there then."""
        from ticket_intent import _id, _script, _tagged_hash
        genesis, audited = self.gateway.genesis, {}
        with reading(self.database) as db:
            archived = db.execute("SELECT 1 FROM sqlite_master WHERE name='expired_gold_reports'").fetchone()
            # In one row: a question a request keeps this thread waiting among busy ones (autonomous_rounds._staged).
            (rows,), = db.execute("""SELECT json_group_array(json_array(request_id,owner)) FROM (
                                     SELECT genesis,request_id,actor_script AS owner FROM compact_gold_reports"""
                                  + (""" UNION ALL SELECT genesis,request_id,json_extract(evidence,'$.owner')
                                     FROM expired_gold_reports""" if archived else "")
                                  + ") WHERE genesis=? AND request_id IN (SELECT value FROM json_each(?))",
                                  (genesis, json.dumps(list(requests))))
            owners = dict(json.loads(rows))
        for start in range(0, len(requests), _EARLY_STATES // 2):
            keys = {}
            for request in requests[start:start + _EARLY_STATES // 2]:
                keys[request] = request
                if request in owners:
                    subject = _tagged_hash("PGN/GOLD/TICKET-AUDIT/1", _id(request) + _script(owners[request]))
                    keys[_tagged_hash("PGN/GOLD/CERTIFIED-BATCH-REPORT/1", _id(genesis) + _id(subject))] = request
            rows = self.gateway._call("getpgnauditstate", [0, len(keys), None, list(keys), head])
            if type(rows) is not list:
                raise CoreObservationError("Unreadable audit state")
            for row in rows:
                if type(row) is dict and row.get("audited") is True and row.get("request_id") in keys:
                    jobs = row.get("jobs") or [{}]
                    audited[keys[row["request_id"]]] = jobs[0].get("issued"), row.get("ticket_target_q16")
        return audited

    def _target_q16(self, block):
        target = self.gateway._call("getblockheader", [block]).get("merit_target_q16")
        return target if type(target) is int and target > 3 * 65536 else None

    def _start_targets(self):
        read = getattr(self.gateway, "ticket_targets", None)
        return read() if read is not None else None

    def _see_target(self, head):
        if self._seen[0] != head:
            self._seen = head, self._target_q16(head)

    def _judge(self, head, audited):
        """Core's verdict at this head on the early claims of these audited reports: (verified rows, judged wires, the
        keys of those too small). A miner hands over every near miss a target may still pay (_offer_rosettes); those the
        target of the block that took the report does not pay stop here. Nothing is written here. A batch never exceeds
        the native limit nor holds two claims of one near miss; one claim refused leaves the others through (_qualified).
        """
        genesis, rows, processed, small, targets = self.gateway.genesis, [], [], set(), {None: None}
        for request, (height, started) in audited.items():
            if started is None and height not in targets:
                targets[height] = self._target_q16(self.gateway._call("getblockhash", [height]))
            target = targets[height] if started is None else started
            with closing(sqlite3.connect(self.database)) as db:
                wires = [wire for wire, in db.execute("""SELECT entry FROM compact_gold_rosette_early
                                                         WHERE genesis=? AND request=? ORDER BY rowid""",
                                                      (genesis, request))]
            chunks, chunk, keys = [], [], set()
            for wire in wires:
                key = _key_or_none(wire)
                processed.append(wire)  # judged, damaged or a second encoding: it leaves the table either way
                if key is None or key in keys:
                    continue
                keys.add(key)
                if target and _below_window(wire, target):
                    small.add(key)
                    continue
                try:
                    rosette_batch((k, w) for _, k, w in chunk + [(None, key, wire)])
                    chunk.append((None, key, wire))
                except ValueError:
                    if chunk:
                        chunks.append(chunk)
                    chunk = [(None, key, wire)]
            chunks += [chunk] if chunk else []
            for part in chunks:
                try:
                    rows += self._checked(head, rosette_batch((k, w) for _, k, w in part))
                except InvalidScope:
                    rows += self._qualified(head, part)
                except ValueError:
                    continue  # a single claim over the native limit: it never rides
        return rows, processed, small

    def _ripen(self, head):
        """At each new head, once: read the audit state of every waiting report (at most MAX_EARLY,
        fifty per call: none waits unseen, Astra point 2) and judge those a block now carries, the oldest first,
        _EARLY_JUDGED per relay turn. Never from the Gold block's preparation (Astra, point a).
        A turn that could not finish tries again at the next relay turn."""
        if self._ripened == head:
            return
        genesis = self.gateway.genesis
        with reading(self.database) as db:
            requests = [request for request, in db.execute(
                """SELECT request FROM compact_gold_rosette_early WHERE genesis=?
                   GROUP BY request ORDER BY MIN(rowid)""", (genesis,))]
        if not requests:
            self._ripened = head
            return
        try:
            self._see_target(head)
            known = self._audited(head, requests)  # once: one call per fifty requests
            audited = [request for request in requests if request in known]
            rows, processed, _ = self._judge(head, {request: known[request] for request in audited[:_EARLY_JUDGED]})
            self.gateway._ready_head(head, "early rosette claims")
        except (CoreObservationError, HeadChanged, InvalidScope):
            return  # nothing written: the claims stay for the next turn
        self._keep(head, rows, processed)
        if len(audited) <= _EARLY_JUDGED:
            self._ripened = head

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

    def receive(self, row, head):
        """Keep a neighbour's claim Core verified at this head. A near miss already held keeps the proof it has; one
        a block already paid is set aside with that head."""
        gap, _, wire, confirmed = row
        if confirmed:
            self._keep(head, [row])
            return False
        genesis = self.gateway.genesis
        with closing(sqlite3.connect(self.database)) as db, db:
            added = db.execute("""INSERT OR IGNORE INTO compact_gold_rosette_claims SELECT ?,?,? WHERE NOT EXISTS (
                                  SELECT 1 FROM compact_gold_rosette_reserve WHERE genesis=? AND gap=?)""",
                               (genesis, gap, wire, genesis, gap)).rowcount > 0
        self.revision += added
        return added

    def waiting(self, limit):
        """The unpaid claims held here that the neighbours are told of, within a bounded count and size: the oldest
        and, for half of both bounds, the newest. With the oldest alone, one that arrives behind a long line reaches
        no other node until the line is paid (testnet, 22 Dec 2026: 3,801 waiting, about a hundred a block)."""
        def take(rows, limit, room, known=frozenset()):
            entries, size = [], 0
            for wire, _ in rows:
                if type(wire) is not bytes:
                    continue
                size += len(wire)
                if len(entries) >= limit or size > room or wire in known:
                    break
                entries.append(wire)
            return entries

        genesis = self.gateway.genesis
        with closing(sqlite3.connect(self.database)) as db:
            oldest = take(self._oldest(db, genesis, "entry"), limit, _ANNOUNCED_BYTES)
            newest = take(db.execute("""SELECT entry,0 FROM compact_gold_rosette_claims NOT INDEXED
                                        WHERE genesis=? ORDER BY rowid DESC""", (genesis,)),
                          limit // 2, _ANNOUNCED_BYTES // 2, frozenset(oldest))
            if not newest:
                return oldest  # everything fits, or the line is announced to its end
            kept = take(((wire, 0) for wire in oldest), limit - len(newest), _ANNOUNCED_BYTES - sum(map(len, newest)))
            return kept + newest[::-1]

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
        self._ripen(head)
        if self._swept[0] != head:
            self._recover(head, genesis)
            self._swept = head, 0
        after = self._swept[1]
        if after is None:
            return False
        with reading(self.database) as db:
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

    def for_block(self, head, max_bytes, gold=None, proof=None):
        """The claims of all finders this Gold block carries, oldest first; the rest waits for the next Gold.

        gold: the (request, native proof) of a further Gold of an already audited range. A range's first Gold
        needs none: Core takes the near misses of a range only once a block carries its audit.
        proof: the native proof of this block's Gold, never carried as a rosette too."""
        if max_bytes <= 0:
            self._nothing_carried(head, max_bytes, None, "no room left")
            return None
        # One proof carries them: a long queue in a block of 2 MB never exceeds what that proof may hold.
        max_bytes = min(max_bytes, MAX_GOLD_SCRIPT_BYTES)
        proof = gold[1] if gold is not None else proof
        try:
            # The target fell back: a gap waiting as a rosette can be a Gold again, of its miner or of another one.
            itself = None if proof is None else gold_position(proof)[1]
        except ValueError:
            itself = None
        if gold is not None:
            request = canonical_hex(gold[0], 32)[::-1]
            try:
                owner, position = gold_position(gold[1])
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
                if not seen and gap not in gaps and (itself is None or claim_position(wire)[1] != itself):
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
