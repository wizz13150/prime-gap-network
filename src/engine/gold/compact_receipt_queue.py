"""Share verified active Gold receipts and recover them from disconnected blocks."""

from contextlib import closing
from threading import Lock
import sqlite3

from genesis_audit_queue import settled_audit_requests
from gold_audit_proof import (MAX_GOLD_SCRIPT_BYTES, publication_receipt_budget, receipt_batch,
                              receipt_batch_bytes)
from light_gateway import CoreObservationError, HeadChanged, InvalidScope, _hash, _wire


class CompactReceiptQueue:
    def __init__(self, gateway, database):
        self.gateway, self.database = gateway, database
        self._lock = Lock()
        with closing(sqlite3.connect(database)) as db, db:
            db.execute("""CREATE TABLE IF NOT EXISTS compact_gold_receipts (
                genesis TEXT NOT NULL, request_id TEXT NOT NULL, entry BLOB NOT NULL,
                checked_head TEXT NOT NULL, PRIMARY KEY(genesis,request_id))""")
            db.execute("""CREATE TABLE IF NOT EXISTS compact_gold_receipt_head (
                genesis TEXT PRIMARY KEY, head TEXT NOT NULL)""")

    def _native(self, head, kind, value):
        g = self.gateway
        try:
            result = g.rpc.call("getpgncompactreceipts",[head,kind,value])
        except Exception as exc:
            if str(exc) == "The accepted tip changed":
                raise HeadChanged("The receipt branch changed") from None
            if getattr(exc,"code",None) == -25 and str(exc) == "Gold audit receipt is stale, invalid or already settled":
                raise InvalidScope("A compact receipt is stale or settled") from None
            if kind == "block" and getattr(exc,"code",None) == -8 and str(exc) == "Expected a validated orphan Gold block":
                # Administrative invalidation can leave a disconnected block
                # that Core cannot use to recover receipts. Continue the walk.
                return []
            raise CoreObservationError("Native compact receipt verifier unavailable") from None
        _wire(result.get("genesis")==g.genesis and result.get("head_hash")==head
              and type(result.get("entries")) is list,"native compact receipt response")
        parsed = []
        for entry in result["entries"]:
            request,encoded = entry.get("request_id"),entry.get("entry")
            _wire(_hash(request) and type(encoded) is str and 192<len(encoded)<=2*MAX_GOLD_SCRIPT_BYTES,
                  "bounded native compact receipt")
            try:
                raw = bytes.fromhex(encoded)
            except ValueError:
                raise CoreObservationError("Invalid native compact receipt encoding") from None
            _wire(raw.hex()==encoded and raw[:32]==bytes.fromhex(request)[::-1],"native compact receipt identity")
            parsed.append((request,raw))
        return parsed

    def _save(self,db,head,entries):
        db.executemany("""INSERT INTO compact_gold_receipts VALUES (?,?,?,?)
                          ON CONFLICT(genesis,request_id) DO UPDATE SET entry=excluded.entry,
                          checked_head=excluded.checked_head""",
                       ((self.gateway.genesis,request,entry,head) for request,entry in entries))

    def stage(self,payload):
        if (type(payload) is not dict or payload.keys() != {"head_hash","receipt"} or not _hash(payload["head_hash"])
                or type(payload["receipt"]) is not str or not 0<len(payload["receipt"])<=2*MAX_GOLD_SCRIPT_BYTES):
            raise InvalidScope("Expected a bounded, branch-scoped Gold receipt")
        g = self.gateway
        head = g._ready_head(payload["head_hash"],"compact receipt submission")
        with self._lock:
            entries = self._native(head["head_hash"],"script",payload["receipt"])
            g._ready_head(head["head_hash"],"compact receipt submission")
            try:
                with closing(sqlite3.connect(self.database)) as db, db:
                    self._save(db,head["head_hash"],entries)
            except sqlite3.Error as error:
                raise CoreObservationError("Active compact receipt storage unavailable") from error
        return {"schema":"PGN_LIGHT_COMPACT_RECEIPTS_V1",**head,"staged":[request for request,_ in entries]}

    def _header(self,block):
        """The header of block, or None when this Core never held it (-5)."""
        try:
            return self.gateway.rpc.call("getblockheader",[block])
        except Exception as exc:
            if getattr(exc,"code",None) == -5:
                return None
            raise CoreObservationError("Core read getblockheader failed") from None

    def _from_disconnected(self,head,old):
        recovered = {}
        while old and old != head:
            header = self._header(old)
            if header is None:
                # The remembered head belongs to a chain this Core never held, as after a
                # chain rebuild: it carries no receipt to take back. Raising here refused
                # every collection, and with it every Gold block (WIZZ, 8 Dec, 8 hours).
                break
            if header["confirmations"] >= 0:
                break
            for request,entry in self._native(head,"block",old):
                recovered.setdefault(request,entry)
            old = header.get("previousblockhash")
        return recovered

    def _refresh(self,head,entries):
        # Most new tips retain every anchor. Verify the whole stale batch once,
        # splitting only around an entry the native verifier rejected.
        if not entries:
            return []
        try:
            return self._native(head,"script",receipt_batch(entry for _,entry in entries))
        except InvalidScope:
            if len(entries)==1:
                return []
            middle=len(entries)//2
            return self._refresh(head,entries[:middle])+self._refresh(head,entries[middle:])

    def _mark_head(self,db,head):
        db.execute("""INSERT INTO compact_gold_receipt_head VALUES (?,?)
                      ON CONFLICT(genesis) DO UPDATE SET head=excluded.head""",(self.gateway.genesis,head))

    def _collect(self,head):
        g = self.gateway
        with closing(sqlite3.connect(self.database)) as db:
            previous = db.execute("SELECT head FROM compact_gold_receipt_head WHERE genesis=?",(g.genesis,)).fetchone()
            rows = db.execute("""SELECT request_id,entry,checked_head FROM compact_gold_receipts
                                 WHERE genesis=? ORDER BY rowid""",(g.genesis,)).fetchall()
        stale = [(request,entry,checked) for request,entry,checked in rows if checked != head]
        settled = set()
        if len(stale) > 1:
            # Ordinary Gold inclusion may settle a whole batch. Resolve those
            # identities on the exact current branch before validating the
            # remaining receipts and splitting around stale audit anchors.
            for first in range(0,len(stale),100):
                requests = [request for request,_,_ in stale[first:first+100]]
                settled.update(settled_audit_requests(g._call,requests,head))
        # Each off-chain verification call is bounded by the native script limit.
        refreshed={}
        part,size=[],0
        for request,entry,_ in stale:
            if request in settled:
                continue
            if part and receipt_batch_bytes(len(part) + 1, size + len(entry)) > MAX_GOLD_SCRIPT_BYTES:
                refreshed.update(self._refresh(head,part))
                part,size=[],0
            part.append((request,entry))
            size+=len(entry)
        refreshed.update(self._refresh(head,part))
        recovered = self._from_disconnected(head,previous[0]) if previous else {}
        live=dict((request,entry) for request,entry,checked in rows if checked==head)
        live.update(refreshed)
        live.update(recovered)
        g._ready_head(head,"compact receipt collection")
        with closing(sqlite3.connect(self.database)) as db, db:
            db.executemany("""DELETE FROM compact_gold_receipts
                              WHERE genesis=? AND request_id=? AND checked_head=?""",
                           ((g.genesis,request,checked) for request,_,checked in stale if request not in live))
            self._save(db,head,{**refreshed,**recovered}.items())
            self._mark_head(db,head)
        # Revalidation must not put older rows behind newly staged receipts.
        return {request: live[request] for request, _, _ in rows if request in live} | recovered

    def collect(self,payload):
        if (type(payload) is not dict or payload.keys() != {"head_hash","winner","max_bytes"}
                or not _hash(payload["head_hash"]) or not _hash(payload["winner"])
                or type(payload["max_bytes"]) is not int or not 0<payload["max_bytes"]<=MAX_GOLD_SCRIPT_BYTES):
            raise InvalidScope("Expected a Gold parent, winner and receipt byte budget")
        g = self.gateway
        head = g._ready_head(payload["head_hash"],"compact receipt collection")
        with self._lock:
            try:
                entries = self._collect(head["head_hash"])
            except sqlite3.Error as error:
                raise CoreObservationError("Active compact receipt storage unavailable") from error
        maximum = min(payload["max_bytes"], publication_receipt_budget("", ""))
        selected,size=[],0
        for request,entry in entries.items():
            if request != payload["winner"] and receipt_batch_bytes(len(selected) + 1, size + len(entry)) <= maximum:
                selected.append(entry)
                size+=len(entry)
        return {"schema":"PGN_LIGHT_COMPACT_RECEIPTS_V1",**head,
                "receipt":receipt_batch(selected) if selected else None}

    def settled(self,head):
        with self._lock:
            try:
                # The Core now rejects the included receipts as settled. Keep
                # their block hash through the observed head, not their bytes.
                self._collect(head)
            except sqlite3.Error as error:
                raise CoreObservationError("Could not retire settled receipt bytes") from error
