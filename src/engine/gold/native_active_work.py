"""Pin signed Work availability, its clock and pagination to one native branch."""

from base64 import b64decode, b64encode
from contextlib import closing
from dataclasses import asdict, replace
from functools import lru_cache
import json
import sqlite3
from struct import unpack_from

from active_frontier import Frontier, Grant, ROUTE, Scope, WIDTH, from_wire
from horizon_core_rpc import CoreRpcError
from light_gateway import CoreObservationError, HeadChanged, _hash, _wire
from native_work_transport import call_work_peer, connection_session, verify_work_peer
from tirage_mode import mode_tirage, parts_egales


class NativeActiveWork:
    def __init__(self, path, core, head, epoch, authority):
        self.core, self.epoch, self.authority = core, epoch, authority
        self._released_proofs = frozenset()
        self.scope = Scope(epoch.genesis, epoch.identity, head, self._median_time(head))
        self.require_head()
        self.frontier = Frontier(path, authority.script, epoch.owns, self._branch_time,
                                 self._verify_stamp, self._verify_native, self._current_scope)

    def require_head(self):
        if self.core("getbestblockhash", []) != self.scope.head:
            raise HeadChanged("The accepted Work head changed")

    def _current_scope(self):
        self.require_head()
        return self.scope

    def _median_time(self, block):
        header = self.core("getblockheader", [block, True])
        if (type(header) is not dict or header.get("hash") != block or type(header.get("confirmations")) is not int
                or header["confirmations"] < 1 or type(header.get("mediantime")) is not int
                or not 0 <= header["mediantime"] < 1 << 63):
            raise HeadChanged("The accepted Work median time is unavailable")
        return header["mediantime"]

    @lru_cache(maxsize=256)
    def _accepted_issuance_time(self, block):
        if block == self.scope.head:
            return self.scope.mtp
        state = self.core("getpgngoldticketplan", [self.scope.head, block])
        if (type(state) is not dict or state.get("head_hash") != self.scope.head
                or state.get("challenge_anchor") != block
                or self.epoch.from_core(state, self.scope.genesis) != self.epoch):
            return None
        return self._median_time(block)

    def _branch_time(self, scope, block):
        if scope != self.scope:
            return None
        try:
            return self._accepted_issuance_time(block)
        except (ValueError, HeadChanged):
            return None
        except (CoreRpcError, CoreObservationError) as error:
            # The gateway hides Core's error from its clients but keeps it as context.
            # A grant on an abandoned block must be ignored, not stop every ticket.
            cause = error if isinstance(error, CoreRpcError) else error.__context__
            if (isinstance(cause, CoreRpcError) and cause.code == -25
                    and str(cause) == "Audit challenge is outside the accepted chain"):
                return None
            raise

    def _verify_stamp(self, issuer, challenge, signature):
        return self.authority.verify(issuer, b64encode(bytes.fromhex(signature)).decode("ascii"), challenge)

    def _verify_native(self, scope, grant):
        if scope != self.scope:
            return False
        return self.quote_matches(self.core("pgnpreviewticketlane", {
            "anchor": self.epoch.anchor, "plan_witness": "", "actor": grant.owner,
            "round": grant.ordinal // self.epoch.logical_lanes, "expected_head": scope.head,
            "assigned_ticket": grant.proof,
        }), str(grant.physical))

    def quote_matches(self, quote, physical):
        return (type(quote) is dict and quote.get("verified_head") == self.scope.head
                and quote.get("anchor") == self.epoch.anchor and quote.get("range") == physical
                and _hash(quote.get("request_id")))

    def _range_pages(self):
        previous = self.epoch.first_range_68 - 1
        while previous < self.epoch.end_range_68 - 1:
            request = {"head_hash": self.scope.head, "common_work_window": True}
            if previous >= self.epoch.first_range_68:
                request["common_after_range"] = str(previous)
            state = self.core("getpgngoldticketplan", request)
            self.epoch.require_current(state, self.scope.head)
            rows = state.get("common_work_window")
            _wire(type(rows) is list and len(rows) <= WIDTH, "native common Work range page")
            seen = set()
            for row in rows:
                _wire(type(row) is dict and type(row.get("range")) is str and len(row["range"]) <= 20
                      and row["range"].isascii() and row["range"].isdigit()
                      and type(row.get("ordinal")) is int and row.get("issuer") in self.epoch.issuers,
                      "native common Work range")
                physical, ordinal, issuer = int(row["range"]), row["ordinal"], row["issuer"]
                _wire(previous < physical < self.epoch.end_range_68 and str(physical) == row["range"]
                      and ordinal not in seen and self.epoch.owns(issuer, ordinal), "native physical Work order")
                previous = physical
                seen.add(ordinal)
                yield physical, ordinal, issuer
            if len(rows) < WIDTH:
                break

    def _release_expired_reports(self, db):
        # A report that missed its audit hour gives its range back to the pool. The signed
        # compute day and the chain median clock must not keep holding that range.
        if db.execute("SELECT 1 FROM sqlite_master WHERE type='table' AND name='expired_gold_reports'").fetchone() is None:
            return frozenset()
        rows = db.execute("""SELECT t.ordinal,t.proof FROM work_epoch_leases t JOIN expired_gold_reports e
            ON e.genesis=t.genesis AND e.request_id=t.request_id AND e.lease_proof=t.proof
            WHERE t.epoch=? AND t.issuer=? AND t.submitted=0 AND e.replacement_proof IS NULL
            AND NOT EXISTS (SELECT 1 FROM challenges c WHERE c.chain=t.genesis AND c.request=t.request_id
                            AND c.owner=t.owner AND c.report IS NOT NULL)""",
                          (self.scope.epoch, self.authority.script)).fetchall()
        db.executemany("UPDATE work_epoch_leases SET expires=? WHERE epoch=? AND proof=? AND submitted=0 AND expires>?",
                       [(self.scope.mtp, self.scope.epoch, proof, self.scope.mtp) for _, proof in rows])
        self._released_proofs = frozenset(proof for _, proof in rows)
        return frozenset(unpack_from("<Q", ordinal)[0] for ordinal, _ in rows)

    def window(self, db):
        released = self._release_expired_reports(db)
        observed = {grant.physical for grant in self.frontier._observed(db, self.scope)}
        result = {}
        if parts_egales(mode_tirage(self.frontier.path)):
            # A miner reaches each issuer with odds proportional to its share. Offering exactly
            # that many of its own free ranges gives every ticket of the pool the same chance.
            share = self.epoch.share(self.authority.script)
            for physical, ordinal, issuer in self._range_pages():
                if issuer != self.authority.script or physical in observed and ordinal not in released:
                    continue
                result[ordinal] = str(physical)
                if len(result) == share:
                    break
            return result
        remaining = WIDTH
        for physical, ordinal, issuer in self._range_pages():
            if physical in observed and not (issuer == self.authority.script and ordinal in released):
                continue
            if issuer == self.authority.script:
                result[ordinal] = str(physical)
            remaining -= 1
            if remaining == 0:
                break
        return result

    def free_ranges(self, count):
        """The first free ranges of the common Work window, lowest first, without changing anything.

        Free as window() sees them: no active grant holds the range, or it is one of this issuer's
        ranges given back at its hour. These are the next tickets the issuers can draw.
        """
        with closing(sqlite3.connect(self.frontier.path, timeout=.2)) as db:
            observed = {grant.physical for grant in self.frontier._observed(db, self.scope)}
            released = set()
            if db.execute("SELECT 1 FROM sqlite_master WHERE type='table' AND name='expired_gold_reports'").fetchone():
                released = {unpack_from("<Q", ordinal)[0] for ordinal, in db.execute(
                    """SELECT t.ordinal FROM work_epoch_leases t JOIN expired_gold_reports e
                    ON e.genesis=t.genesis AND e.request_id=t.request_id AND e.lease_proof=t.proof
                    WHERE t.epoch=? AND t.issuer=? AND t.submitted=0 AND e.replacement_proof IS NULL
                    AND NOT EXISTS (SELECT 1 FROM challenges c WHERE c.chain=t.genesis AND c.request=t.request_id
                                    AND c.owner=t.owner AND c.report IS NOT NULL)""",
                    (self.scope.epoch, self.authority.script))}
        free = []
        if count <= 0:
            return free
        for physical, ordinal, issuer in self._range_pages():
            if physical in observed and not (issuer == self.authority.script and ordinal in released):
                continue
            free.append(physical)
            if len(free) == count:
                break
        return free

    @staticmethod
    def signed_deadline(proof):
        return unpack_from("<Q", bytes.fromhex(proof))[0]

    def deadline(self, proof):
        return 0 if proof in self._released_proofs else self.signed_deadline(proof)

    def retry_is_live(self, db, proof, owner):
        if self.signed_deadline(proof) <= self.scope.mtp:
            return False
        rows = db.execute("""SELECT data FROM active_work_grants WHERE (genesis,epoch,proof)=(?,?,?)""",
                          (self.scope.genesis, self.scope.epoch, proof)).fetchall()
        if rows:
            return any(self.frontier._active(self.scope, from_wire(json.loads(row[0]))) for row in rows)
        # A stock proof has no signed issuance head. Replay only the exact existing
        # grant if it still verifies locally. It cannot change the shared physical rank.
        encoded = bytes.fromhex(proof)
        if encoded[-40:-8][::-1].hex() != self.scope.epoch:
            return False
        ordinal = unpack_from("<Q", encoded[-8:])[0]
        if not self.epoch.owns(self.authority.script, ordinal):
            return False
        quote = self.core("pgnpreviewticketlane", {"anchor": self.epoch.anchor, "plan_witness": "",
            "actor": owner, "round": ordinal // self.epoch.logical_lanes, "expected_head": self.scope.head,
            "assigned_ticket": proof})
        return (type(quote) is dict and type(quote.get("range")) is str
                and self.quote_matches(quote, quote["range"]))

    def stamp(self, ordinal, physical, owner, proof):
        self.require_head()
        unsigned = Grant(self.scope.head, self.scope.mtp, ordinal, int(physical), owner,
                         self.authority.script, proof, "")
        signed = self.authority.sign(unsigned.issuer, unsigned.challenge(self.scope))
        return replace(unsigned, signature=b64decode(signed, validate=True).hex())

    def retain(self, db, grant):
        self.require_head()
        self.frontier._retain(db, self.scope, grant)

    def receive(self, payload):
        return self.frontier.native_peer_active_grants(payload)

    def page(self, after):
        # Size is bounded independently of witness count to leave room for the Work frame envelope.
        if type(after) is not int or not 0 <= after < 1 << 63:
            raise ValueError("Invalid Work occupancy cursor")
        self.require_head()
        cursor, entries, budget = after, [], 48 * 1024
        with closing(sqlite3.connect(self.frontier.path)) as db:
            rows = db.execute("""SELECT rowid, data FROM active_work_grants WHERE (genesis,epoch)=(?,?)
                              AND rowid>? ORDER BY rowid LIMIT 100""",
                              (self.scope.genesis, self.scope.epoch, after))
            for sequence, data in rows:
                grant = from_wire(json.loads(data))
                if grant.issuer == self.authority.script and self.frontier._active(self.scope, grant):
                    if len(data) > budget:
                        break
                    entries.append(asdict(grant))
                    budget -= len(data) + 2
                cursor = sequence
        self.require_head()
        return {"scope": asdict(self.scope), "next": cursor, "grants": entries}

    def pull(self, peer, cursors):
        rpc = self.authority.rpc
        session = connection_session(rpc, peer)
        if session is None:
            return
        identity = verify_work_peer(rpc, peer, self.scope.genesis, self.scope.head, self.epoch,
                                    self.authority.verify)
        if identity == self.authority.script:
            return
        key = self.scope, identity, session
        after = cursors.get(key, 0)
        status, response = call_work_peer(rpc, peer, ROUTE, {"scope": asdict(self.scope), "after": after})
        rows = response.get("grants")
        end = response.get("next")
        if (status != 200 or response.get("scope") != asdict(self.scope)
                or type(end) is not int or end < after or type(rows) is not list
                or connection_session(rpc, peer) != session):
            raise CoreObservationError("The Work peer returned an unrelated occupancy page")
        if rows:
            self.receive({"scope": asdict(self.scope), "grants": rows})
        cursors[key] = end

