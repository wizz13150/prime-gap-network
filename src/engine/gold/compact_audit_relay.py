"""Exchange independently signed compact audit assignments and answers."""

from contextlib import closing
import json
from secrets import token_hex
import sqlite3
from time import time

from compact_audit_dialogue import (AUDIT_SLOTS_PER_TICKET, MAX_PENDING_REPORTS, audit_draw_key,
                                    dialogue_challenge, job_id)
from gold_audit_proof import MAX_GOLD_SCRIPT_BYTES, MAX_SCRIPT_WORK_BYTES
from horizon_gold_proof import canonical_hex
from horizon_gold_publications import Reader
from light_gateway import CoreObservationError, DECIMAL, InvalidScope, SCRIPT, _hash, _validate_signature, _wire
from lease_epoch import PRIVATE_FRESH_GOLD_GENESIS
from report_commitment import canonical_bytes


AUDIT_LEASE_SECONDS = 60 * 60
PREVIOUS_AUDIT_LEASE_SECONDS = 24 * 60 * 60


class CompactAuditRelay:
    def __init__(self, gateway, settlement, database):
        self.gateway, self.settlement, self.database = gateway, settlement, database
        with closing(sqlite3.connect(database)) as db, db:
            db.execute("""CREATE TABLE IF NOT EXISTS compact_gold_audit_slots (
                genesis TEXT NOT NULL, id TEXT NOT NULL, request_id TEXT NOT NULL, auditor TEXT NOT NULL,
                job BLOB NOT NULL, owner_signature TEXT NOT NULL, answer TEXT,
                PRIMARY KEY(genesis,id))""")
            db.execute("""CREATE INDEX IF NOT EXISTS compact_gold_unanswered
                ON compact_gold_audit_slots(genesis,auditor,answer)""")
            db.execute("""CREATE INDEX IF NOT EXISTS compact_gold_audit_request
                ON compact_gold_audit_slots(genesis,request_id)""")
            db.execute("""CREATE INDEX IF NOT EXISTS compact_gold_audit_open
                ON compact_gold_audit_slots(genesis) WHERE answer IS NULL
                AND json_extract(CAST(job AS TEXT),'$.open')=1""")
            db.execute("""CREATE TABLE IF NOT EXISTS compact_gold_audit_leases (
                genesis TEXT NOT NULL, id TEXT NOT NULL, actor TEXT NOT NULL,
                lease TEXT NOT NULL, expires_at INTEGER NOT NULL, reassign INTEGER NOT NULL,
                PRIMARY KEY(genesis,id))""")
            db.execute("""CREATE INDEX IF NOT EXISTS compact_gold_audit_expired
                ON compact_gold_audit_leases(genesis,expires_at) WHERE reassign=1""")
            db.execute("""CREATE INDEX IF NOT EXISTS compact_gold_audit_actor_lease
                ON compact_gold_audit_leases(genesis,actor,expires_at)""")
            db.execute("""CREATE TABLE IF NOT EXISTS compact_gold_native_audit_routes (
                genesis TEXT NOT NULL, id TEXT NOT NULL, lease TEXT NOT NULL,
                issuer TEXT NOT NULL, expires_at INTEGER NOT NULL,
                PRIMARY KEY(genesis,id,lease))""")
            db.execute("""CREATE INDEX IF NOT EXISTS compact_gold_native_audit_routes_expiry
                ON compact_gold_native_audit_routes(genesis,expires_at)""")
            db.execute("""CREATE TABLE IF NOT EXISTS compact_gold_audit_workers (
                genesis TEXT NOT NULL, id TEXT NOT NULL, lease TEXT NOT NULL, worker TEXT,
                PRIMARY KEY(genesis,id))""")
            db.execute("""CREATE TRIGGER IF NOT EXISTS compact_gold_audit_worker_deleted
                AFTER DELETE ON compact_gold_audit_leases BEGIN
                    DELETE FROM compact_gold_audit_workers WHERE genesis=OLD.genesis AND id=OLD.id;
                END""")
            db.execute("""CREATE TRIGGER IF NOT EXISTS compact_gold_audit_worker_replaced
                AFTER UPDATE OF lease ON compact_gold_audit_leases WHEN OLD.lease<>NEW.lease BEGIN
                    DELETE FROM compact_gold_audit_workers WHERE genesis=OLD.genesis AND id=OLD.id;
                END""")
            db.execute("""CREATE TABLE IF NOT EXISTS compact_gold_local_audit_leases (
                genesis TEXT NOT NULL, actor TEXT NOT NULL, request_id TEXT NOT NULL,
                report_block TEXT NOT NULL, seed_block TEXT NOT NULL, worker TEXT NOT NULL,
                expires_at INTEGER NOT NULL, slots INTEGER NOT NULL, start TEXT NOT NULL, end TEXT NOT NULL,
                PRIMARY KEY(genesis,actor,request_id,report_block,seed_block))""")
            db.execute("""CREATE INDEX IF NOT EXISTS compact_gold_local_audit_expiry
                ON compact_gold_local_audit_leases(genesis,expires_at)""")
            db.execute("""CREATE INDEX IF NOT EXISTS compact_gold_local_audit_report
                ON compact_gold_local_audit_leases(genesis,request_id,report_block,seed_block)""")
            db.execute("""CREATE TABLE IF NOT EXISTS compact_gold_local_audit_progress (
                genesis TEXT NOT NULL, actor TEXT NOT NULL, request_id TEXT NOT NULL,
                report_block TEXT NOT NULL, seed_block TEXT NOT NULL, worker TEXT NOT NULL,
                expires_at INTEGER NOT NULL, slot INTEGER NOT NULL, answer_hash TEXT NOT NULL,
                PRIMARY KEY(genesis,actor,request_id,report_block,seed_block,worker,expires_at,slot))""")
            db.execute("BEGIN IMMEDIATE")
            # Scope retirement owns progress cleanup. Expiring a local grant
            # must not erase the hash already acknowledged for that grant.
            db.execute("DROP TRIGGER IF EXISTS compact_gold_local_audit_progress_retired")
            if any(row[1] == "worker" for row in db.execute("PRAGMA table_info(compact_gold_audit_leases)")):
                # Bring forward private installations that used an inline binding.
                db.execute("""INSERT OR REPLACE INTO compact_gold_audit_workers
                    SELECT genesis,id,lease,worker FROM compact_gold_audit_leases""")
                db.execute("ALTER TABLE compact_gold_audit_leases DROP COLUMN worker")
            # Record the actual token so a rollback that grants a new lease
            # cannot inherit an earlier migration, and a restart cannot shorten it again.
            old_grants = """l.genesis=? AND EXISTS (
                    SELECT 1 FROM compact_gold_audit_slots s
                    WHERE s.genesis=l.genesis AND s.id=l.id AND s.answer IS NULL)
                AND NOT EXISTS (SELECT 1 FROM compact_gold_audit_workers w
                    WHERE w.genesis=l.genesis AND w.id=l.id AND w.lease=l.lease)"""
            db.execute(f"""UPDATE compact_gold_audit_leases AS l SET expires_at=expires_at-?
                WHERE {old_grants}""", (PREVIOUS_AUDIT_LEASE_SECONDS-AUDIT_LEASE_SECONDS,gateway.genesis))
            db.execute(f"""INSERT INTO compact_gold_audit_workers (genesis,id,lease,worker)
                SELECT l.genesis,l.id,l.lease,'' FROM compact_gold_audit_leases l WHERE {old_grants}
                ON CONFLICT(genesis,id) DO UPDATE SET lease=excluded.lease,worker=excluded.worker""",
                (gateway.genesis,))

    def _verify(self, actor, anchor, action, body, signature):
        _validate_signature(signature)
        g = self.gateway
        address = g._call("decodescript",[actor]).get("address")
        _wire(isinstance(address,str) and bool(address),"compact audit actor")
        challenge = dialogue_challenge(g.genesis,anchor,actor,action,body)
        if g._call("verifymessage",[address,signature,challenge]) is not True:
            raise InvalidScope("Compact audit signature does not authorize this operation")
        return address

    def _inclusion(self, head, job):
        if job.get("early") is True:
            if self.gateway.early_audit_challenges is None:
                return None
            return self.settlement.batches.early_audit_assignment(head, job)
        request = job["request_id"]
        snapshot = self.settlement.batches.inclusion(dict(head_hash=head["head_hash"],request_id=request))
        inclusion = snapshot["inclusion"]
        if (inclusion is None or inclusion["block"] != job["report_block"]
                or inclusion.get("seed",{}).get("block") != job["seed_block"]):
            return None
        if inclusion.get("settlement") is not None:
            self.retire(request,job["report_block"],job["seed_block"])
            return None
        return inclusion

    def _slot_conflict(self, db, identity, job, now):
        return db.execute("""SELECT 1 FROM compact_gold_audit_slots s
            LEFT JOIN compact_gold_audit_leases l USING(genesis,id)
            WHERE s.genesis=? AND s.request_id=? AND s.id<>?
            AND json_extract(CAST(s.job AS TEXT),'$.slot')=?
            AND json_extract(CAST(s.job AS TEXT),'$.report_block')=?
            AND json_extract(CAST(s.job AS TEXT),'$.seed_block')=?
            AND (s.answer IS NOT NULL OR l.expires_at>?) LIMIT 1""",
            (self.gateway.genesis,job["request_id"],identity,job["slot"],job["report_block"],job["seed_block"],now)).fetchone()

    def offer(self, payload):
        if (type(payload) is not dict or payload.keys() != {"head_hash","job","signature"}
                or not _hash(payload["head_hash"])):
            raise InvalidScope("Expected the exact compact audit offer")
        job = payload["job"]
        hashes = {"request_id","report_block","seed_block"}
        required = hashes | {"slot","auditor","salts","start","end"}
        early = type(job) is dict and job.get("early") is True
        available = type(job) is dict and job.get("open") is True and job.get("reassign") is True
        if (type(job) is not dict or not required <= job.keys() or job.keys() - required - {"reassign", "early", "open"}
                or ("early" in job and not early)
                or ("open" in job and not available)
                or ("reassign" in job and job["reassign"] is not True)
                or any(not _hash(job[key]) for key in hashes)
                or type(job["slot"]) is not int or job["slot"] not in (0,1)
                or type(job["auditor"]) is not str or not SCRIPT.fullmatch(job["auditor"])
                or any(type(job[key]) is not str or len(job[key]) > 29 or not DECIMAL.fullmatch(job[key])
                       for key in ("start","end"))
                or int(job["start"]) >= int(job["end"])
                or type(job["salts"]) is not list or len(job["salts"]) not in ((0,) if early else (4,5))
                or not all(map(_hash,job["salts"]))):
            raise InvalidScope("Expected an exact Gold audit slot")
        g = self.gateway
        head = g._ready_head(payload["head_hash"],"compact audit offer")
        inclusion = self._inclusion(head,job)
        if inclusion is None:
            raise InvalidScope("The compact audit offer has no canonical report and seed")
        if available and job["auditor"] != inclusion["owner"]:
            raise InvalidScope("Open compact audit offer must name its report owner")
        if not early and len(job["salts"]) != inclusion.get("audit_centiles",5):
            raise InvalidScope("Gold audit offer uses a different centile profile")
        if early and not available and not self._may_replace(head, job["auditor"]):
            raise InvalidScope("Gold audit actor is outside the ticket plan")
        self._verify(inclusion["owner"],job["seed_block"],"offer",job,payload["signature"])
        identity = job_id(job)
        key = g.genesis,identity
        try:
            with closing(sqlite3.connect(self.database)) as db, db:
                g._ready_head(head["head_hash"],"compact audit offer")
                db.execute("BEGIN IMMEDIATE")
                offered_at = int(time())
                if available:
                    answered = db.execute("""SELECT DISTINCT l.actor,s.answer,l.expires_at
                        FROM compact_gold_audit_slots s JOIN compact_gold_audit_leases l USING(genesis,id)
                        WHERE s.genesis=? AND s.request_id=? AND s.answer IS NOT NULL
                        AND json_extract(CAST(s.job AS TEXT),'$.report_block')=?
                        AND json_extract(CAST(s.job AS TEXT),'$.seed_block')=?
                        AND json_extract(CAST(s.job AS TEXT),'$.slot')=? LIMIT 2""",
                        (g.genesis,job["request_id"],job["report_block"],job["seed_block"],job["slot"])).fetchall()
                    if len(answered) == 1:
                        actor, answer, expires_at = answered[0]
                        return {"schema":"PGN_LIGHT_COMPACT_AUDIT_V1",**head,"id":identity,"answer":answer,
                                "auditor":actor,"expires_at":expires_at}
                if self._slot_conflict(db,identity,job,offered_at):
                    raise InvalidScope("A compact audit for this slot is already assigned or answered")
                db.execute("""INSERT OR IGNORE INTO compact_gold_audit_slots
                              VALUES (?,?,?,?,?,?,NULL)""",
                           (*key,job["request_id"],job["auditor"],canonical_bytes(job),payload["signature"]))
                # The owner allocates the slot when the signed offer arrives.
                # The expiry clock also runs if the chosen auditor never connects.
                expires = self._lease_deadline(db,inclusion["owner"],job,offered_at)
                if not available and expires is not None and not self._local_reserved(db,inclusion["owner"],job,offered_at):
                    lease = token_hex(32)
                    inserted = db.execute("""INSERT OR IGNORE INTO compact_gold_audit_leases
                        (genesis,id,actor,lease,expires_at,reassign)
                        SELECT genesis,id,auditor,?,?,? FROM compact_gold_audit_slots
                        WHERE genesis=? AND id=? AND answer IS NULL""",
                        (lease,expires,int(job.get("reassign",False)),*key))
                    if inserted.rowcount:
                        self._bind_worker(db,key,lease,None)
                answer, assigned, expires = db.execute("""SELECT s.answer,l.actor,l.expires_at
                    FROM compact_gold_audit_slots s LEFT JOIN compact_gold_audit_leases l USING(genesis,id)
                    WHERE s.genesis=? AND s.id=?""",key).fetchone()
        except sqlite3.Error as error:
            raise CoreObservationError("Compact audit offers unavailable") from error
        return {"schema":"PGN_LIGHT_COMPACT_AUDIT_V1",**head,"id":identity,"answer":answer,
                "auditor":assigned if available else assigned or job["auditor"],"expires_at":expires}

    def _may_replace(self, head, actor):
        g = self.gateway
        tip = head["head_hash"]
        plan = g._call("getpgngoldticketplan", [tip])
        _wire(isinstance(plan, dict) and plan.get("head_hash") == tip, "compact audit replacement plan tip")
        encoded = plan.get("plan")
        _wire(isinstance(encoded, str) and 34 <= len(encoded) <= 2 * MAX_GOLD_SCRIPT_BYTES,
              "compact audit replacement plan size")
        try:
            reader = Reader(canonical_hex(encoded))
            reader.take(16)  # First range, number of rounds and last report height.
            count = reader.count()
            if not 0 < count <= (len(reader.data) - reader.at) // 2:
                raise ValueError("Invalid Gold plan roster count")
            scripts = [reader.field(MAX_SCRIPT_WORK_BYTES) for _ in range(count)]
            reader.end()
        except ValueError as error:
            raise CoreObservationError("Invalid Core observation: compact audit replacement plan") from error
        g._ready_head(tip, "expired compact audit lease")
        if bytes.fromhex(actor) in scripts:
            return True
        assignments = g.ticket_assignments
        anchor = plan.get("anchor")
        return assignments is not None and _hash(anchor) and assignments.active_owner(g.genesis, anchor, actor)

    def _audit_operator_policy(self, head):
        g = self.gateway
        metrics = g._call("getpgnnetworkmetrics",[2,60,60])
        _wire(isinstance(metrics,dict) and metrics.get("genesis")==g.genesis
              and metrics.get("bestblockhash")==head["head_hash"],"compact audit operator policy tip")
        policy = metrics.get("audit_operator_policy")
        _wire(isinstance(policy,dict) and policy.get("schema")=="PGN_AUDIT_OPERATOR_POLICY_V1"
              and policy.get("genesis")==g.genesis,"compact audit operator policy")
        return policy

    @staticmethod
    def _recheck_activation(policy):
        activation = policy.get("activation_height")
        if policy.get("self_rechecks_permitted") is True and type(activation) is int and activation>=0:
            return activation
        return None

    def _self_recheck_activation(self, head):
        return self._recheck_activation(self._audit_operator_policy(head))

    def _same_auditor_activation(self, head):
        try:
            policy = self._audit_operator_policy(head)
        except CoreObservationError:
            self.gateway._ready_head(head["head_hash"], "optional repeated audit permission")
            return None
        distinct = policy.get("required_distinct_other_operators")
        if type(distinct) is int and distinct == 0:
            return self._recheck_activation(policy)
        return None

    def _early_audit_height(self, inclusion):
        height = inclusion["height"]
        # Core projects each early slot at the height following its anchor.
        if height == 0 and self.gateway.genesis == PRIVATE_FRESH_GOLD_GENESIS:
            return 1
        return height

    @staticmethod
    def _local_scope(genesis, owner, job):
        return (genesis, owner, job["request_id"], job["report_block"], job["seed_block"])

    def _local_reserved(self, db, owner, job, now):
        return db.execute("""SELECT 1 FROM compact_gold_local_audit_leases WHERE genesis=? AND actor=?
            AND request_id=? AND report_block=? AND seed_block=? AND expires_at>?""",
            (*self._local_scope(self.gateway.genesis,owner,job),now)).fetchone() is not None

    def _claim_local(self, actor, worker, job, *, pair=False):
        chain = self.gateway.genesis
        scope = self._local_scope(chain,actor,job)
        slot = 3 if pair else 1 << job["slot"]
        with closing(sqlite3.connect(self.database)) as db, db:
            db.execute("BEGIN IMMEDIATE")
            now = int(time())
            expires_at = self._lease_deadline(db,actor,job,now)
            if expires_at is None:
                return None
            db.execute("DELETE FROM compact_gold_local_audit_leases WHERE genesis=? AND expires_at<=?",(chain,now))
            existing = db.execute("""SELECT worker,expires_at,slots FROM compact_gold_local_audit_leases
                WHERE genesis=? AND actor=? AND request_id=? AND report_block=? AND seed_block=?""",scope).fetchone()
            if existing is not None:
                holder, previous_expiry, held_slots = existing
                if holder != worker:
                    return None
                if (held_slots & slot) == slot:
                    return previous_expiry
                # A scope has one legacy expiry. Keep old bits replayable
                # and issue no new bit under an uncapped expiry.
                if previous_expiry > expires_at:
                    return None
                db.execute("""UPDATE compact_gold_local_audit_leases SET slots=slots | ?
                    WHERE genesis=? AND actor=? AND request_id=? AND report_block=? AND seed_block=?""",(slot,*scope))
                return previous_expiry
            # Local proofs for the same report share one retained receipt. Reserve the report
            # as a unit and leave active or already answered relay work with its original path.
            remote = db.execute("""SELECT 1 FROM compact_gold_audit_slots s
                LEFT JOIN compact_gold_audit_leases l USING(genesis,id)
                WHERE s.genesis=? AND s.request_id=?
                AND json_extract(CAST(s.job AS TEXT),'$.report_block')=?
                AND json_extract(CAST(s.job AS TEXT),'$.seed_block')=?
                AND (s.answer IS NOT NULL OR l.expires_at>?) LIMIT 1""",
                (chain,job["request_id"],job["report_block"],job["seed_block"],now)).fetchone()
            if remote is not None:
                return None
            db.execute("INSERT INTO compact_gold_local_audit_leases VALUES (?,?,?,?,?,?,?,?,?,?)",
                       (*scope,worker,expires_at,slot,job["start"],job["end"]))
        return expires_at

    def _canonical_work(self, head, inclusion, job):
        if job.get("early"):
            work = inclusion["work"]
        else:
            observed = self.gateway.planned_work(dict(anchor=inclusion["anchor"],actor_script=inclusion["owner"],
                round=inclusion["round"],head_hash=head["head_hash"],engine_contract=True),accepted_report=inclusion["block"])
            work = observed["work"]
        _wire(work.get("request_id")==job["request_id"] and all(work.get(key)==job[key] for key in ("start","end")),
              "canonical compact audit range")
        return work

    @staticmethod
    def _bind_worker(db,key,lease,worker):
        # An empty worker preserves unscoped access. NULL means the offer
        # has not yet been delivered, so the first requester can claim it.
        db.execute("""INSERT INTO compact_gold_audit_workers VALUES (?,?,?,?)
            ON CONFLICT(genesis,id) DO UPDATE SET lease=excluded.lease,worker=excluded.worker""",
            (*key,lease,worker))

    def _claim(self, identity, actor, worker, owner, job, previous, *, owner_recheck=False,
               allow_repeated_auditor=False, redraw=False):
        with closing(sqlite3.connect(self.database)) as db, db:
            db.execute("BEGIN IMMEDIATE")
            return self._claim_in_transaction(db, identity, actor, worker, owner, job, previous,
                                              owner_recheck=owner_recheck,allow_repeated_auditor=allow_repeated_auditor,
                                              redraw=redraw)

    def retain_native_routes(self, issuer, assignments):
        chain = self.gateway.genesis
        with closing(sqlite3.connect(self.database, timeout=0.15)) as db, db:
            db.execute("BEGIN IMMEDIATE")
            db.execute("DELETE FROM compact_gold_native_audit_routes WHERE genesis=? AND expires_at<?",
                       (chain, int(time()) - AUDIT_LEASE_SECONDS))
            for assignment in assignments:
                key = chain, assignment["id"], assignment["lease"]
                db.execute("INSERT OR IGNORE INTO compact_gold_native_audit_routes VALUES (?,?,?,?,?)",
                           (*key, issuer, assignment["expires_at"]))
                actual = db.execute("""SELECT issuer FROM compact_gold_native_audit_routes
                    WHERE (genesis,id,lease)=(?,?,?)""", key).fetchone()
                if actual != (issuer,):
                    raise ValueError("This audit lease already belongs to a different native issuer")

    def native_route(self, identity, lease):
        with closing(sqlite3.connect(self.database, timeout=0.15)) as db:
            issuer = db.execute("""SELECT issuer FROM compact_gold_native_audit_routes
                WHERE (genesis,id,lease)=(?,?,?)""", (self.gateway.genesis, identity, lease)).fetchone()
        return issuer[0] if issuer is not None else None

    def _native_owned_offer_eligible(self, head, inclusion, job, actor):
        is_eligible = getattr(self.gateway, "native_owned_audit_eligibility", None)
        return job.get("early") is True and is_eligible is not None and is_eligible(head, inclusion, actor) is True

    def take(self, payload, *, native_owned_only=False):
        if type(payload) is dict and payload.get("paired") is True:
            return self._take_paired(payload, native_owned_only=native_owned_only)
        return self._take_legacy(payload, native_owned_only=native_owned_only)

    def _take_legacy(self, payload, *, native_owned_only=False):
        fields = {"head_hash","actor","signature"}
        batch = type(payload) is dict and "limit" in payload
        keys = payload.keys() if type(payload) is dict else set()
        if (type(payload) is not dict or not fields <= keys or keys - fields - ({"limit","local","worker"} if batch else set())
                or not _hash(payload["head_hash"]) or type(payload["actor"]) is not str
                or not SCRIPT.fullmatch(payload["actor"]) or ("worker" in payload and not _hash(payload["worker"])) or (batch and
                    (type(payload["limit"]) is not int or not 1 <= payload["limit"] <= AUDIT_SLOTS_PER_TICKET))):
            raise InvalidScope("Expected a signed compact audit lookup")
        worker = payload.get("worker","")
        local = payload.get("local",[])
        if type(local) is not list or len(local) > 2 * MAX_PENDING_REPORTS:
            raise InvalidScope("Expected distinct compact audit slots")
        local_slots = {}
        for item in local:
            if worker:
                job = item
                if (type(job) is not dict or job.keys() != {"request_id","slot","report_block","seed_block","start","end","early"}
                        or any(not _hash(job[key]) for key in ("request_id","report_block","seed_block"))
                        or type(job["early"]) is not bool
                        or any(type(job[key]) is not str or len(job[key]) > 29 or not DECIMAL.fullmatch(job[key])
                               for key in ("start","end")) or int(job["start"]) >= int(job["end"])):
                    raise InvalidScope("Expected an exact retained compact audit slot")
                request,slot = job["request_id"],job["slot"]
            else:
                if type(item) is not list or len(item) != 2 or not _hash(item[0]):
                    raise InvalidScope("Expected a compact audit slot")
                request,slot = item
                job = None
            if type(slot) is not int or slot not in (0,1) or (request,slot) in local_slots:
                raise InvalidScope("Expected distinct compact audit slots")
            local_slots[(request,slot)] = job
        g = self.gateway
        head = g._ready_head(payload["head_hash"],"compact audit lookup")
        actor = payload["actor"]
        lookup = {"actor":actor}
        if batch:
            lookup["limit"] = payload["limit"]
        for name in ("local","worker"):
            if name in payload:
                lookup[name] = payload[name]
        self._verify(actor,head["head_hash"],"take",lookup,payload["signature"])
        if native_owned_only:
            local_slots.clear()
        now = int(time())
        local_retries = {}
        try:
            with closing(sqlite3.connect(self.database)) as db:
                if worker and local_slots:
                    pending = db.execute("""SELECT request_id,report_block,seed_block,slots
                        FROM compact_gold_local_audit_leases
                        WHERE genesis=? AND actor=? AND worker=? AND expires_at>?""",
                        (g.genesis,actor,worker,now))
                    local_retries = {(request,report,seed):slots for request,report,seed,slots in pending}
                # Look up each eligible group through its own index. A poll
                # with no assignments should not scan other miners' slots.
                slots = db.execute("""WITH eligible AS (
                    SELECT s.rowid AS slot_order, s.id, s.job, s.owner_signature,
                           l.actor, l.lease, l.expires_at
                    FROM compact_gold_audit_slots s LEFT JOIN compact_gold_audit_leases l USING(genesis,id)
                    WHERE s.genesis=:chain AND s.auditor=:actor AND s.answer IS NULL AND l.lease IS NULL
                          AND COALESCE(json_extract(CAST(s.job AS TEXT),'$.open'),0)<>1
                    UNION ALL
                    SELECT s.rowid, s.id, s.job, s.owner_signature, l.actor, l.lease, l.expires_at
                    FROM compact_gold_audit_slots s LEFT JOIN compact_gold_audit_leases l USING(genesis,id)
                    WHERE s.genesis=:chain AND s.answer IS NULL AND l.lease IS NULL
                          AND json_extract(CAST(s.job AS TEXT),'$.open')=1
                    UNION ALL
                    SELECT s.rowid, s.id, s.job, s.owner_signature, l.actor, l.lease, l.expires_at
                    FROM compact_gold_audit_leases l JOIN compact_gold_audit_slots s USING(genesis,id)
                    WHERE l.genesis=:chain AND l.actor=:actor AND s.answer IS NULL
                          AND (l.expires_at>:now OR l.reassign=0)
                    UNION ALL
                    SELECT s.rowid, s.id, s.job, s.owner_signature, l.actor, l.lease, l.expires_at
                    FROM compact_gold_audit_leases l JOIN compact_gold_audit_slots s USING(genesis,id)
                    WHERE l.genesis=:chain AND l.reassign=1 AND l.expires_at<=:now
                          AND (:batch OR l.actor<>:actor)
                          AND s.answer IS NULL
                    ) SELECT e.id,e.job,e.owner_signature,e.actor,e.lease,e.expires_at,
                        CASE WHEN w.lease IS NULL THEN '' ELSE w.worker END
                    FROM eligible e LEFT JOIN compact_gold_audit_workers w
                        ON w.genesis=:chain AND w.id=e.id AND w.lease=e.lease
                    WHERE e.expires_at IS NULL OR e.expires_at<=:now
                        OR (w.lease IS NULL AND :worker='')
                        OR (w.lease IS NOT NULL AND (w.worker IS NULL OR w.worker=:worker))
                    ORDER BY COALESCE(e.expires_at,9223372036854775807),e.slot_order""",
                    {"chain":g.genesis,"actor":actor,"now":now,"batch":batch,"worker":worker}).fetchall()
        except sqlite3.Error as error:
            raise CoreObservationError("Compact audit queue unavailable") from error
        candidates = ((job["request_id"],job["slot"],row,job) for row in slots for job in (json.loads(row[1]),))
        if batch:
            # Reuse active leases, then use the first beta's queue order:
            # existing relay offers first, retained local reports second.
            retained = ((request,slot,None,job) for (request,slot),job in local_slots.items())
            candidates = [*candidates,*retained]

            def fresh(item):
                request, slot, row, job = item
                if row is not None:
                    return not (worker and row[3] == actor and row[5] > now and row[6] == worker)
                scope = request,job["report_block"],job["seed_block"]
                return not (worker and local_retries.get(scope,0) & (1 << slot))

            candidates.sort(key=fresh)
        assignments = []
        local_choices = []
        chosen_slots, local_requests, remote_requests = set(), set(), set()
        envelope = {"schema":"PGN_LIGHT_COMPACT_AUDIT_V1",**head}
        replacement_allowed = None
        owner_policy_read = False
        owner_activation_height = None

        def may_recheck(inclusion,job):
            nonlocal owner_policy_read, owner_activation_height
            if not owner_policy_read:
                owner_activation_height = self._self_recheck_activation(head)
                owner_policy_read = True
            return (owner_activation_height is not None
                    and owner_activation_height<=(self._early_audit_height(inclusion) if job.get("early") else inclusion["height"] + 1))

        for request_id,slot,row,job in candidates:
            if batch and len(assignments) + len(local_choices) == payload["limit"]:
                break
            slot_key = request_id,slot
            if slot_key in chosen_slots:
                continue
            if row is None:
                if request_id not in remote_requests:
                    choice = [request_id,slot]
                    if worker:
                        inclusion = self._inclusion(head,job)
                        if inclusion is None or inclusion["owner"] != actor or not may_recheck(inclusion,job):
                            continue
                        self._canonical_work(head,inclusion,job)
                        try:
                            deadline = self._claim_local(actor,worker,job)
                            if deadline is None:
                                continue
                        except sqlite3.Error as error:
                            raise CoreObservationError("Local compact audit lease unavailable") from error
                        choice.append(deadline)
                    local_choices.append(choice)
                    local_requests.add(request_id)
                    chosen_slots.add(slot_key)
                continue
            if request_id in local_requests:
                continue
            identity,_,owner_signature,assigned,lease,deadline,holder = row
            inclusion = self._inclusion(head,job)
            if inclusion is None:
                continue
            if native_owned_only and not self._native_owned_offer_eligible(head, inclusion, job, actor):
                continue
            owner_recheck = False
            redraw = batch and deadline is not None and deadline <= now and job.get("reassign") is True
            if (assigned is None and job.get("open") is True) or (assigned is not None and (assigned!=actor or redraw)):
                if actor == inclusion["owner"]:
                    owner_recheck = may_recheck(inclusion,job)
                    if not owner_recheck:
                        continue
                elif not native_owned_only:
                    if replacement_allowed is None:
                        replacement_allowed = self._may_replace(head,actor)
                    if not replacement_allowed:
                        continue
            work = self._canonical_work(head,inclusion,job)
            if job.get("early"):
                inclusion = {key:value for key,value in inclusion.items() if key != "work"}
            try:
                claimed = self._claim(identity,actor,worker,inclusion["owner"],job,(assigned,lease,deadline,holder),
                                      owner_recheck=owner_recheck,redraw=redraw)
            except sqlite3.Error as error:
                raise CoreObservationError("Compact audit lease unavailable") from error
            if claimed is None:
                continue
            assignment = dict(
                id=identity,job=job,inclusion=inclusion,owner_signature=owner_signature,work=work,
                auditor=actor,lease=claimed[0],expires_at=claimed[1])
            if not batch:
                return dict(envelope,assignment=assignment)
            assignments.append(assignment)
            remote_requests.add(request_id)
            chosen_slots.add(slot_key)
        if not batch:
            return dict(envelope,assignment=None)
        if worker:
            envelope["worker"] = worker
        return dict(envelope,assignments=assignments,local=local_choices)

    def _take_paired(self, payload, *, native_owned_only=False):
        fields = {"head_hash","actor","signature"}
        batch = type(payload) is dict and "limit" in payload
        keys = payload.keys() if type(payload) is dict else set()
        if (type(payload) is not dict or not fields <= keys or keys - fields - ({"limit","local","worker","paired"} if batch else set())
                or not _hash(payload["head_hash"]) or type(payload["actor"]) is not str
                or not SCRIPT.fullmatch(payload["actor"]) or ("worker" in payload and not _hash(payload["worker"])) or (batch and
                    (type(payload["limit"]) is not int or not 1 <= payload["limit"] <= AUDIT_SLOTS_PER_TICKET))
                or ("paired" in payload and (payload["paired"] is not True or "worker" not in payload))):
            raise InvalidScope("Expected a signed compact audit lookup")
        worker = payload.get("worker","")
        paired = payload.get("paired") is True
        local = payload.get("local",[])
        if type(local) is not list or len(local) > 2 * MAX_PENDING_REPORTS:
            raise InvalidScope("Expected distinct compact audit slots")
        local_slots = {}
        for item in local:
            if worker:
                job = item
                if (type(job) is not dict or job.keys() != {"request_id","slot","report_block","seed_block","start","end","early"}
                        or any(not _hash(job[key]) for key in ("request_id","report_block","seed_block"))
                        or type(job["early"]) is not bool
                        or any(type(job[key]) is not str or len(job[key]) > 29 or not DECIMAL.fullmatch(job[key])
                               for key in ("start","end")) or int(job["start"]) >= int(job["end"])):
                    raise InvalidScope("Expected an exact retained compact audit slot")
                request,slot = job["request_id"],job["slot"]
            else:
                if type(item) is not list or len(item) != 2 or not _hash(item[0]):
                    raise InvalidScope("Expected a compact audit slot")
                request,slot = item
                job = None
            if type(slot) is not int or slot not in (0,1) or (request,slot) in local_slots:
                raise InvalidScope("Expected distinct compact audit slots")
            local_slots[(request,slot)] = job
        g = self.gateway
        head = g._ready_head(payload["head_hash"],"compact audit lookup")
        actor = payload["actor"]
        lookup = {"actor":actor}
        if batch:
            lookup["limit"] = payload["limit"]
        for name in ("local","worker","paired"):
            if name in payload:
                lookup[name] = payload[name]
        self._verify(actor,head["head_hash"],"take",lookup,payload["signature"])
        if native_owned_only:
            local_slots.clear()
        now = int(time())
        local_retries = {}
        try:
            with closing(sqlite3.connect(self.database)) as db:
                if worker and local_slots:
                    pending = db.execute("""SELECT request_id,report_block,seed_block,slots
                        FROM compact_gold_local_audit_leases
                        WHERE genesis=? AND actor=? AND worker=? AND expires_at>?""",
                        (g.genesis,actor,worker,now))
                    local_retries = {(request,report,seed):slots for request,report,seed,slots in pending}
                # Look up each eligible group through its own index. A poll
                # with no assignments should not scan other miners' slots.
                slots = db.execute("""WITH eligible AS (
                    SELECT s.rowid AS slot_order, s.request_id, s.id, s.job, s.owner_signature,
                           l.actor, l.lease, l.expires_at
                    FROM compact_gold_audit_slots s LEFT JOIN compact_gold_audit_leases l USING(genesis,id)
                    WHERE s.genesis=:chain AND s.auditor=:actor AND s.answer IS NULL AND l.lease IS NULL
                          AND COALESCE(json_extract(CAST(s.job AS TEXT),'$.open'),0)<>1
                    UNION ALL
                    SELECT s.rowid, s.request_id, s.id, s.job, s.owner_signature, l.actor, l.lease, l.expires_at
                    FROM compact_gold_audit_slots s LEFT JOIN compact_gold_audit_leases l USING(genesis,id)
                    WHERE s.genesis=:chain AND s.answer IS NULL AND l.lease IS NULL
                          AND json_extract(CAST(s.job AS TEXT),'$.open')=1
                    UNION ALL
                    SELECT s.rowid, s.request_id, s.id, s.job, s.owner_signature, l.actor, l.lease, l.expires_at
                    FROM compact_gold_audit_leases l JOIN compact_gold_audit_slots s USING(genesis,id)
                    WHERE l.genesis=:chain AND l.actor=:actor AND s.answer IS NULL
                          AND (l.expires_at>:now OR l.reassign=0)
                    UNION ALL
                    SELECT s.rowid, s.request_id, s.id, s.job, s.owner_signature, l.actor, l.lease, l.expires_at
                    FROM compact_gold_audit_leases l JOIN compact_gold_audit_slots s USING(genesis,id)
                    WHERE l.genesis=:chain AND l.reassign=1 AND l.expires_at<=:now
                          AND (:batch OR l.actor<>:actor)
                          AND s.answer IS NULL
                    ) SELECT e.id,e.job,e.owner_signature,e.actor,e.lease,e.expires_at,
                        CASE WHEN w.lease IS NULL THEN '' ELSE w.worker END,
                        CASE WHEN :paired THEN (
                            SELECT min(s.rowid) FROM compact_gold_audit_slots s
                            WHERE s.genesis=:chain AND s.request_id=e.request_id
                            AND json_extract(CAST(s.job AS TEXT),'$.report_block')=json_extract(CAST(e.job AS TEXT),'$.report_block')
                            AND json_extract(CAST(s.job AS TEXT),'$.seed_block')=json_extract(CAST(e.job AS TEXT),'$.seed_block')
                        ) ELSE e.slot_order END,e.slot_order
                    FROM eligible e LEFT JOIN compact_gold_audit_workers w
                        ON w.genesis=:chain AND w.id=e.id AND w.lease=e.lease
                    WHERE e.expires_at IS NULL OR e.expires_at<=:now
                        OR (w.lease IS NULL AND :worker='')
                        OR (w.lease IS NOT NULL AND (w.worker IS NULL OR w.worker=:worker))
                    ORDER BY COALESCE(e.expires_at,9223372036854775807),e.slot_order""",
                    {"chain":g.genesis,"actor":actor,"now":now,"batch":batch,"worker":worker,"paired":paired}).fetchall()
                started = {}
                if paired:
                    started = {(request, report, seed): deadline for request, report, seed, deadline in
                        db.execute("""SELECT s.request_id,json_extract(CAST(s.job AS TEXT),'$.report_block'),
                            json_extract(CAST(s.job AS TEXT),'$.seed_block'),min(COALESCE(l.expires_at,?))
                            FROM compact_gold_audit_slots s LEFT JOIN compact_gold_audit_leases l USING(genesis,id)
                            WHERE s.genesis=? AND (s.answer IS NOT NULL OR l.expires_at>?) GROUP BY 1,2,3""",
                                   (now,g.genesis,now))}
        except sqlite3.Error as error:
            raise CoreObservationError("Compact audit queue unavailable") from error
        candidates = ((job["request_id"],job["slot"],row,job) for row in slots for job in (json.loads(row[1]),))

        def report_scope(request, job):
            return (request,job["report_block"],job["seed_block"]) if job is not None else (request,None,None)

        if batch:
            # Both sources use the same report/slot ranking, stable on retry.
            # An existing relay offer takes precedence only for the same slot.
            candidates = [*candidates, *((request,slot,None,job) for (request,slot),job in local_slots.items())]
            def rank(item):
                request,slot,row,job = item
                if row:
                    resumed = worker and row[3] == actor and row[5] > now and row[6] == worker
                elif worker:
                    resumed = local_retries.get((request,job["report_block"],job["seed_block"]),0) & (1 << slot)
                else:
                    resumed = False
                return not resumed, audit_draw_key(head["head_hash"],actor,request,slot)
            candidates.sort(key=rank)
        assignments = []
        local_choices = []
        chosen_slots, local_requests, remote_requests = set(), set(), set()
        regular_report = None
        envelope = {"schema":"PGN_LIGHT_COMPACT_AUDIT_V1",**head}
        replacement_allowed = None
        native_rosters = {}
        owner_policy_read = False
        owner_activation_height = None

        def may_recheck(inclusion,job):
            nonlocal owner_policy_read, owner_activation_height
            if not owner_policy_read:
                owner_activation_height = self._self_recheck_activation(head)
                owner_policy_read = True
            return (owner_activation_height is not None
                    and owner_activation_height<=(self._early_audit_height(inclusion) if job.get("early") else inclusion["height"] + 1))

        def verify_local(job):
            inclusion = self._inclusion(head,job)
            if inclusion is None or inclusion["owner"] != actor or not may_recheck(inclusion,job):
                return False
            if job.get("early") and not self._native_early_eligible(head,inclusion,actor,native_rosters):
                return False
            self._canonical_work(head,inclusion,job)
            return True

        repeated_policy_read = False
        repeated_activation = None

        def may_repeat(job, inclusion):
            nonlocal repeated_policy_read, repeated_activation
            if job.get("early") is not True:
                return False
            if not repeated_policy_read:
                repeated_activation = self._same_auditor_activation(head)
                repeated_policy_read = True
            return repeated_activation is not None and repeated_activation <= self._early_audit_height(inclusion)

        def prepare_remote(row,job,*,pair=False):
            nonlocal replacement_allowed
            identity,_,owner_signature,assigned,lease,deadline,holder,_,_ = row
            inclusion = self._inclusion(head,job)
            if inclusion is None:
                return None
            early = job.get("early") is True
            if native_owned_only:
                if not self._native_owned_offer_eligible(head, inclusion, job, actor):
                    return None
            elif early and not self._native_early_eligible(head,inclusion,actor,native_rosters):
                return None
            is_owner = actor == inclusion["owner"]
            owner_recheck = pair and is_owner and may_recheck(inclusion,job)
            repeated_auditor = not is_owner and may_repeat(job,inclusion)
            if pair and not (owner_recheck or repeated_auditor):
                return None
            redraw = batch and deadline is not None and deadline <= now and job.get("reassign") is True
            if (assigned is None and job.get("open") is True) or (assigned is not None and (assigned!=actor or redraw)):
                if actor == inclusion["owner"]:
                    owner_recheck = may_recheck(inclusion,job)
                    if not owner_recheck:
                        return None
                elif not early:
                    if replacement_allowed is None:
                        replacement_allowed = self._may_replace(head,actor)
                    if not replacement_allowed:
                        return None
            work = self._canonical_work(head,inclusion,job)
            if early:
                inclusion = {key:value for key,value in inclusion.items() if key != "work"}
            return (identity,actor,worker,inclusion["owner"],job,(assigned,lease,deadline,holder)), {
                "owner_recheck":owner_recheck,"allow_repeated_auditor":repeated_auditor,"redraw":redraw}, dict(
                id=identity,job=job,inclusion=inclusion,owner_signature=owner_signature,work=work,auditor=actor)

        def grant_remote(prepared,db=None):
            arguments, options, assignment = prepared
            try:
                if db is None:
                    claimed = self._claim(*arguments,**options)
                else:
                    claimed = self._claim_in_transaction(db,*arguments,**options)
            except sqlite3.Error as error:
                if (getattr(error, "sqlite_errorcode", None) == sqlite3.SQLITE_CONSTRAINT_TRIGGER
                        and str(error) == "Recovery slot needs a different eligible auditor"):
                    return None
                raise CoreObservationError("Compact audit lease unavailable") from error
            return dict(assignment,lease=claimed[0],expires_at=claimed[1]) if claimed is not None else None

        if paired:
            def audit_priority(item):
                request, _, row, job = item
                fresh, draw = rank(item)
                report_order, slot_order = row[-2:] if row is not None else (float("inf"), float("inf"))
                # Independent miners converge on the oldest common open report.
                # Retries and completing a report already underway take precedence.
                return (fresh, started.get(report_scope(request,job), float("inf")),
                        report_order, slot_order, draw)

            candidates.sort(key=audit_priority)
            grouped = {}
            for item in candidates:
                by_source = grouped.setdefault(report_scope(item[0],item[3]),{})
                by_source.setdefault(item[2] is None,{}).setdefault(item[1],item)
            if payload["limit"] >= 2:
                def owns_pair(group):
                    _, by_source = group
                    return any(len(slots) == 2 and all(not rank(item)[0] for item in slots.values())
                               for slots in by_source.values())

                for scope, by_source in sorted(grouped.items(),key=lambda group: not owns_pair(group)):
                    local = by_source.get(True,{})
                    if len(local) == 2 and all(verify_local(item[3]) for item in local.values()):
                        deadline = self._claim_local(actor,worker,local[0][3],pair=True)
                        if deadline is not None:
                            local_choices = [[scope[0],slot,deadline] for slot in (0,1)]
                            regular_report = scope
                            break
                    remote = by_source.get(False,{})
                    if len(remote) != 2:
                        continue
                    pair = [prepare_remote(item[2],item[3],pair=True) for item in remote.values()]
                    if any(offer is None for offer in pair):
                        continue
                    with closing(sqlite3.connect(self.database)) as db, db:
                        db.execute("BEGIN IMMEDIATE")
                        granted = [grant_remote(offer,db) for offer in pair]
                        if any(offer is None for offer in granted):
                            db.rollback()
                            continue
                    assignments = sorted(granted,key=lambda offer: offer["job"]["slot"])
                    regular_report = scope
                    break

        for request_id,slot,row,job in candidates:
            used = len(assignments) + len(local_choices)
            if batch and (used == payload["limit"] or (paired and used in (1,3))):
                break
            if regular_report is not None and request_id == regular_report[0]:
                continue
            slot_key = request_id,slot
            if slot_key in chosen_slots:
                continue
            if row is None:
                if request_id not in remote_requests:
                    choice = [request_id,slot]
                    if worker:
                        if not verify_local(job):
                            continue
                        try:
                            deadline = self._claim_local(actor,worker,job)
                            if deadline is None:
                                continue
                        except sqlite3.Error as error:
                            raise CoreObservationError("Local compact audit lease unavailable") from error
                        choice.append(deadline)
                    local_choices.append(choice)
                    local_requests.add(request_id)
                    chosen_slots.add(slot_key)
                continue
            if request_id in local_requests:
                continue
            prepared = prepare_remote(row,job)
            assignment = grant_remote(prepared) if prepared is not None else None
            if assignment is None:
                continue
            if not batch:
                return dict(envelope,assignment=assignment)
            assignments.append(assignment)
            remote_requests.add(request_id)
            chosen_slots.add(slot_key)
        if not batch:
            return dict(envelope,assignment=None)
        if worker:
            envelope["worker"] = worker
        if paired:
            envelope["paired_batch"] = True
        return dict(envelope,assignments=assignments,local=local_choices)

    def _claim_in_transaction(self, db, identity, actor, worker, owner, job, previous, *,
                              owner_recheck, redraw, allow_repeated_auditor=False):
        g = self.gateway
        now = int(time())
        expires = self._lease_deadline(db,owner,job,now)
        if expires is None:
            return None
        key = (g.genesis,identity)
        current = db.execute("""SELECT s.answer,l.actor,l.lease,l.expires_at,
                CASE WHEN w.lease IS NULL THEN '' ELSE w.worker END
            FROM compact_gold_audit_slots s LEFT JOIN compact_gold_audit_leases l USING(genesis,id)
            LEFT JOIN compact_gold_audit_workers w ON w.genesis=l.genesis AND w.id=l.id AND w.lease=l.lease
            WHERE s.genesis=? AND s.id=?""",key).fetchone()
        if current is None or current[0] is not None:
            return None
        _, assigned, old_lease, deadline, holder = current
        if deadline is not None and now < deadline:
            if assigned != actor or holder not in (None,worker):
                return None
            if holder is None:
                if expires < deadline:
                    deadline = expires
                    db.execute("""UPDATE compact_gold_audit_leases SET expires_at=?
                        WHERE genesis=? AND id=? AND lease=?""", (deadline,*key,old_lease))
                self._bind_worker(db,key,old_lease,worker)
            return old_lease,deadline
        if tuple(current[1:]) != previous:
            return None
        if deadline is not None and job.get("reassign") and assigned == actor and not redraw:
            return None
        if self._local_reserved(db,owner,job,now):
            return None
        if self._slot_conflict(db,identity,job,now):
            return None
        if not owner_recheck and not allow_repeated_auditor:
            sibling = db.execute("""SELECT 1 FROM compact_gold_audit_slots s
                LEFT JOIN compact_gold_audit_leases l USING(genesis,id)
                WHERE s.genesis=? AND s.request_id=? AND s.id<>? AND COALESCE(l.actor,s.auditor)=?
                AND json_extract(CAST(s.job AS TEXT),'$.slot')<>?
                AND json_extract(CAST(s.job AS TEXT),'$.report_block')=?
                AND json_extract(CAST(s.job AS TEXT),'$.seed_block')=?
                AND (s.answer IS NOT NULL OR l.expires_at>?) LIMIT 1""",
                (g.genesis,job["request_id"],identity,actor,job["slot"],job["report_block"],job["seed_block"],now)).fetchone()
            if sibling is not None:
                return None
        lease = token_hex(32)
        db.execute("""INSERT INTO compact_gold_audit_leases
            (genesis,id,actor,lease,expires_at,reassign) VALUES (?,?,?,?,?,?)
            ON CONFLICT(genesis,id) DO UPDATE SET actor=excluded.actor,lease=excluded.lease,
            expires_at=excluded.expires_at""",
            (*key,actor,lease,expires,int(job.get("reassign",False))))
        self._bind_worker(db,key,lease,worker)
        return lease,expires

    # The audits of a report end with its ticket's hour, unless the ticket is already in a block:
    # then its auditors work on their own clock (audit_relaunch) and the ticket's hour still never moves.
    AUDIT_WINDOW = f"""CASE WHEN audit_relaunch IS NULL THEN audit_deadline
        ELSE max(coalesce(audit_deadline,0),audit_relaunch+{AUDIT_LEASE_SECONDS}) END"""

    def _lease_deadline(self, db, owner, job, now):
        deadline = now + AUDIT_LEASE_SECONDS
        if not job.get("early"):
            return deadline
        row = db.execute(f"""SELECT {self.AUDIT_WINDOW} FROM challenges WHERE chain=? AND owner=? AND request=?
            AND report=? AND head=? AND receipt IS NULL""",
            self._local_scope(self.gateway.genesis,owner,job)).fetchone()
        if row is None or (row[0] is not None and row[0] <= now):
            return None
        return deadline if row[0] is None else min(deadline,row[0])

    def _reply_window_open(self, db, job, now):
        if not job.get("early"):
            return True
        return db.execute(f"""SELECT 1 FROM challenges WHERE chain=? AND request=? AND report=? AND head=?
            AND receipt IS NULL AND ({self.AUDIT_WINDOW} IS NULL OR {self.AUDIT_WINDOW}>?)""",
            (self.gateway.genesis,job["request_id"],job["report_block"],job["seed_block"],now)).fetchone() is not None

    def _native_early_eligible(self,head,inclusion,actor,cache=None):
        work = inclusion["work"]
        anchor = work["anchor"]
        if actor == inclusion["owner"] and work.get("assigned_ticket"):
            return True
        if cache is None:
            cache = {}
        if anchor not in cache:
            g = self.gateway
            plan = g._call("getpgngoldticketplan", [head["head_hash"], anchor])
            _wire(isinstance(plan, dict) and plan.get("head_hash") == head["head_hash"]
                  and plan.get("challenge_anchor") == anchor
                  and plan.get("anchor") == anchor, "early audit native roster anchor")
            reader = Reader(canonical_hex(plan["plan"]))
            try:
                reader.take(16)
                count = reader.count()
                if not 0 < count <= (len(reader.data)-reader.at)//2:
                    raise ValueError("Invalid Gold plan roster count")
                actors = {reader.field(MAX_SCRIPT_WORK_BYTES).hex() for _ in range(count)}
                reader.end()
            except ValueError as error:
                raise CoreObservationError("Invalid native early audit roster") from error
            open_answers = plan.get("open_early_audit_answers", False)
            _wire(type(open_answers) is bool, "early audit native answer eligibility")
            cache[anchor] = open_answers, actors
        open_answers, actors = cache[anchor]
        return actor in actors or (open_answers and actor != inclusion["owner"])

    def reply(self, payload):
        if type(payload) is dict and "local" in payload:
            return self.local_reply(payload)
        parts = {"head_hash","id","answer","signature","lease"}
        if (type(payload) is not dict or payload.keys() != parts or not _hash(payload["head_hash"])
                or not _hash(payload["id"]) or not _hash(payload["lease"])):
            raise InvalidScope("Expected the exact signed compact audit answer")
        _validate_signature(payload["answer"])
        g = self.gateway
        head = g._ready_head(payload["head_hash"],"compact audit answer")
        key = (g.genesis,payload["id"])
        try:
            with closing(sqlite3.connect(self.database)) as db:
                value = db.execute("""SELECT s.job,l.actor,l.expires_at,s.answer FROM compact_gold_audit_slots s
                    JOIN compact_gold_audit_leases l USING(genesis,id) WHERE s.genesis=? AND s.id=? AND l.lease=?""",
                    (*key,payload["lease"])).fetchone()
            if value is None:
                raise InvalidScope("Compact audit lease is no longer assigned")
            job = json.loads(value[0])
            if self._inclusion(head,job) is None:
                raise InvalidScope("The compact audit answer no longer has a canonical report and seed")
            authorization = {field:payload[field] for field in ("id","lease","answer")}
            self._verify(value[1],job["seed_block"],"reply",authorization,payload["signature"])
            g._ready_head(head["head_hash"],"compact audit answer")
            with closing(sqlite3.connect(self.database)) as db, db:
                db.execute("BEGIN IMMEDIATE")
                now = int(time())
                window_open = self._reply_window_open(db,job,now)
                result = db.execute("""UPDATE compact_gold_audit_slots AS s SET answer=?
                    WHERE genesis=? AND id=? AND (answer=? OR (? AND answer IS NULL AND EXISTS (
                      SELECT 1 FROM compact_gold_audit_leases l WHERE l.genesis=s.genesis AND l.id=s.id
                        AND l.lease=? AND l.expires_at>?)))""",
                    (payload["answer"],*key,payload["answer"],window_open,payload["lease"],now))
                if result.rowcount != 1:
                    raise InvalidScope("Compact audit lease expired or already answered")
        except sqlite3.Error as error:
            raise CoreObservationError("Compact audit reply unavailable") from error
        return {"schema":"PGN_LIGHT_COMPACT_AUDIT_V1",**head,"id":payload["id"],"staged":True}

    def _local_early(self, db, progress):
        if self.gateway.early_audit_challenges is None:
            return False
        return db.execute("""SELECT 1 FROM challenges WHERE chain=? AND owner=? AND request=? AND report=? AND head=?""",
            (self.gateway.genesis,progress["actor"],progress["request_id"],progress["report_block"],
             progress["seed_block"])).fetchone() is not None

    def local_reply(self, payload):
        if payload.keys() != {"head_hash", "local", "signature"} or not _hash(payload["head_hash"]):
            raise InvalidScope("Expected a signed local audit answer")
        progress = payload["local"]
        hashes = {"request_id", "report_block", "seed_block", "worker", "answer_hash"}
        if (type(progress) is not dict or progress.keys() != hashes | {"actor", "slot", "expires_at"}
                or any(not _hash(progress[key]) for key in hashes)
                or not isinstance(progress["actor"], str) or not SCRIPT.fullmatch(progress["actor"])
                or type(progress["slot"]) is not int or progress["slot"] not in (0, 1)
                or type(progress["expires_at"]) is not int or not 0 < progress["expires_at"] < 2**63):
            raise InvalidScope("Expected exact local audit lease scope")
        g = self.gateway
        head = g._ready_head(payload["head_hash"], "local audit answer")
        actor = progress["actor"]
        self._verify(actor, progress["seed_block"], "local-reply", progress, payload["signature"])
        slot = progress["slot"]
        key = (g.genesis, actor, progress["request_id"], progress["report_block"], progress["seed_block"],
               progress["worker"], progress["expires_at"])
        try:
            with closing(sqlite3.connect(self.database)) as db, db:
                g._ready_head(head["head_hash"], "local audit answer")
                db.execute("BEGIN IMMEDIATE")
                existing = db.execute("""SELECT answer_hash FROM compact_gold_local_audit_progress
                    WHERE (genesis,actor,request_id,report_block,seed_block,worker,expires_at,slot)
                       = (?,?,?,?,?,?,?,?)""", (*key, slot)).fetchone()
                if existing is not None and existing[0] != progress["answer_hash"]:
                    raise InvalidScope("Local audit answer changed")
                if existing is None:
                    now = int(time())
                    opening = dict(request_id=progress["request_id"],report_block=progress["report_block"],
                                   seed_block=progress["seed_block"],early=True)
                    # Native (non-early) progress may have no early challenge.
                    if self._local_early(db,progress) and self._lease_deadline(db,actor,opening,now) is None:
                        raise InvalidScope("The local audit report deadline elapsed")
                    active = db.execute("""SELECT slots FROM compact_gold_local_audit_leases
                        WHERE (genesis,actor,request_id,report_block,seed_block,worker,expires_at)
                           = (?,?,?,?,?,?,?) AND expires_at>?""", (*key, now)).fetchone()
                    if active is None or not active[0] & (1 << slot):
                        raise InvalidScope("The local worker no longer holds this audit slot")
                    db.execute("INSERT INTO compact_gold_local_audit_progress VALUES (?,?,?,?,?,?,?,?,?)",
                               (*key, slot, progress["answer_hash"]))
        except sqlite3.Error as error:
            raise CoreObservationError("Local audit progress unavailable") from error
        return {"schema": "PGN_LIGHT_COMPACT_AUDIT_V1", **head, "local": progress, "staged": True}

    def public_slots(self, scopes):
        """Expose deadlines and states without salts, openings or signatures."""
        slots = {request: {} for request, _, _ in scopes}
        if not slots:
            return {}
        now = int(time())
        try:
            with closing(sqlite3.connect(self.database)) as db:
                rows = db.execute("""WITH scopes AS (
                    SELECT json_extract(value,'$[0]') AS request,
                           json_extract(value,'$[1]') AS report_block,
                           json_extract(value,'$[2]') AS seed_block FROM json_each(:scopes)
                    ), audit_indices(slot) AS (VALUES (0),(1)), assignments AS (
                        SELECT q.request,json_extract(CAST(s.job AS TEXT),'$.slot'),
                            l.actor,l.expires_at,s.answer IS NOT NULL AS answered,
                            json_extract(CAST(s.job AS TEXT),'$.start'),
                            json_extract(CAST(s.job AS TEXT),'$.end')
                        FROM scopes q JOIN compact_gold_audit_slots s ON s.request_id=q.request
                        JOIN compact_gold_audit_leases l USING(genesis,id)
                        WHERE s.genesis=:genesis
                        AND json_extract(CAST(s.job AS TEXT),'$.report_block')=q.report_block
                        AND json_extract(CAST(s.job AS TEXT),'$.seed_block')=q.seed_block
                        UNION ALL
                        SELECT q.request,i.slot,l.actor,l.expires_at,(p.answer_hash IS NOT NULL AND l.expires_at>:now),
                               l.start,l.end
                        FROM scopes q JOIN compact_gold_local_audit_leases l ON l.genesis=:genesis
                            AND l.request_id=q.request AND l.report_block=q.report_block AND l.seed_block=q.seed_block
                        JOIN audit_indices i ON (l.slots & (1 << i.slot))<>0
                        LEFT JOIN compact_gold_local_audit_progress p ON p.genesis=l.genesis AND p.actor=l.actor
                            AND p.request_id=l.request_id AND p.report_block=l.report_block AND p.seed_block=l.seed_block
                            AND p.worker=l.worker AND p.expires_at=l.expires_at AND p.slot=i.slot
                    ) SELECT * FROM assignments ORDER BY answered DESC,expires_at DESC""",
                        {"scopes":json.dumps(scopes, separators=(",", ":")), "genesis":self.gateway.genesis,"now":now})
                for request,slot,actor,expires,answered,start,end in rows:
                    slots[request].setdefault(slot,dict(slot=slot,actor=actor,state="committed" if answered else "assigned",
                        deadline_clock="relay_wall_time",deadline_time=expires,expired=not answered and now>=expires,
                        start=start,end=end))
        except sqlite3.Error as error:
            raise CoreObservationError("Compact audit lease overview unavailable") from error
        return {request: list(entries.values()) for request, entries in slots.items()}

    def open_early_slots(self, scopes):
        """Return signed, free slots within the current report scopes."""
        if not scopes:
            return set()
        try:
            with closing(sqlite3.connect(self.database)) as db:
                rows = db.execute("""WITH scopes AS (
                    SELECT json_extract(value,'$[0]') AS request,
                           json_extract(value,'$[1]') AS report_block,
                           json_extract(value,'$[2]') AS seed_block FROM json_each(:scopes)
                    ) SELECT DISTINCT q.request, json_extract(CAST(s.job AS TEXT),'$.slot')
                    FROM scopes q JOIN compact_gold_audit_slots s ON s.request_id=q.request
                    LEFT JOIN compact_gold_audit_leases l USING(genesis,id)
                    WHERE s.genesis=:genesis AND s.answer IS NULL AND s.owner_signature IS NOT NULL
                      AND json_extract(CAST(s.job AS TEXT),'$.early')=1
                      AND json_extract(CAST(s.job AS TEXT),'$.open')=1
                      AND json_extract(CAST(s.job AS TEXT),'$.report_block')=q.report_block
                      AND json_extract(CAST(s.job AS TEXT),'$.seed_block')=q.seed_block
                      AND (l.id IS NULL OR (l.reassign=1 AND l.expires_at<=:now))
                      AND NOT EXISTS (SELECT 1 FROM compact_gold_local_audit_leases local
                          WHERE local.genesis=:genesis AND local.request_id=q.request
                          AND local.report_block=q.report_block AND local.seed_block=q.seed_block
                          AND local.expires_at>:now)""",
                    {"scopes":json.dumps(scopes, separators=(",", ":")),
                     "genesis":self.gateway.genesis,"now":int(time())})
                return set(rows)
        except sqlite3.Error as error:
            raise CoreObservationError("Open compact audit slots unavailable") from error

    def retire(self, request, report_block, seed_block):
        try:
            with closing(sqlite3.connect(self.database)) as db, db:
                db.execute("PRAGMA secure_delete=ON")
                db.execute("""DELETE FROM compact_gold_local_audit_progress WHERE genesis=?
                    AND request_id=? AND report_block=? AND seed_block=?""",
                    (self.gateway.genesis,request,report_block,seed_block))
                db.execute("""DELETE FROM compact_gold_local_audit_leases WHERE genesis=?
                    AND request_id=? AND report_block=? AND seed_block=?""",
                    (self.gateway.genesis,request,report_block,seed_block))
                db.execute("""DELETE FROM compact_gold_audit_leases WHERE genesis=? AND id IN (
                              SELECT id FROM compact_gold_audit_slots WHERE genesis=? AND request_id=?
                              AND json_extract(CAST(job AS TEXT),'$.report_block')=?
                              AND json_extract(CAST(job AS TEXT),'$.seed_block')=?)""",
                           (self.gateway.genesis,self.gateway.genesis,request,report_block,seed_block))
                db.execute("""DELETE FROM compact_gold_audit_slots WHERE genesis=? AND request_id=?
                              AND json_extract(CAST(job AS TEXT),'$.report_block')=?
                              AND json_extract(CAST(job AS TEXT),'$.seed_block')=?""",
                           (self.gateway.genesis,request,report_block,seed_block))
        except sqlite3.Error as error:
            raise CoreObservationError("Could not retire the settled compact audit exchange") from error
