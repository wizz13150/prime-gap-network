"""Exchange independently signed compact audit assignments and answers."""

from contextlib import closing
import json
from secrets import token_hex
import sqlite3
from time import time

from compact_audit_dialogue import dialogue_challenge, job_id
from gold_audit_proof import MAX_GOLD_SCRIPT_BYTES, MAX_SCRIPT_WORK_BYTES
from horizon_gold_proof import canonical_hex
from horizon_gold_publications import Reader
from light_gateway import CoreObservationError, DECIMAL, InvalidScope, SCRIPT, _hash, _validate_signature, _wire
from report_commitment import canonical_bytes


AUDIT_LEASE_SECONDS = 24 * 60 * 60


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
            db.execute("""CREATE TABLE IF NOT EXISTS compact_gold_audit_leases (
                genesis TEXT NOT NULL, id TEXT NOT NULL, actor TEXT NOT NULL,
                lease TEXT NOT NULL, expires_at INTEGER NOT NULL, reassign INTEGER NOT NULL,
                PRIMARY KEY(genesis,id))""")
            db.execute("""CREATE INDEX IF NOT EXISTS compact_gold_audit_expired
                ON compact_gold_audit_leases(genesis,expires_at) WHERE reassign=1""")
            db.execute("""CREATE INDEX IF NOT EXISTS compact_gold_audit_actor_lease
                ON compact_gold_audit_leases(genesis,actor,expires_at)""")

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

    def offer(self, payload):
        if (type(payload) is not dict or payload.keys() != {"head_hash","job","signature"}
                or not _hash(payload["head_hash"])):
            raise InvalidScope("Expected the exact compact audit offer")
        job = payload["job"]
        hashes = {"request_id","report_block","seed_block"}
        required = hashes | {"slot","auditor","salts","start","end"}
        early = type(job) is dict and job.get("early") is True
        if (type(job) is not dict or not required <= job.keys() or job.keys() - required - {"reassign", "early"}
                or ("early" in job and not early)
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
        if not early and len(job["salts"]) != inclusion.get("audit_centiles",5):
            raise InvalidScope("Gold audit offer uses a different centile profile")
        if early and not self._may_replace(head, job["auditor"]):
            raise InvalidScope("Gold audit actor is outside the ticket plan")
        self._verify(inclusion["owner"],job["seed_block"],"offer",job,payload["signature"])
        identity = job_id(job)
        key = g.genesis,identity
        try:
            with closing(sqlite3.connect(self.database)) as db, db:
                g._ready_head(head["head_hash"],"compact audit offer")
                db.execute("""INSERT OR IGNORE INTO compact_gold_audit_slots
                              VALUES (?,?,?,?,?,?,NULL)""",
                           (*key,job["request_id"],job["auditor"],canonical_bytes(job),payload["signature"]))
                # The owner allocates the slot when the signed offer arrives.
                # The expiry clock also runs if the chosen auditor never connects.
                db.execute("""INSERT OR IGNORE INTO compact_gold_audit_leases
                    SELECT genesis,id,auditor,?,?,? FROM compact_gold_audit_slots
                    WHERE genesis=? AND id=? AND answer IS NULL""",
                    (token_hex(32),int(time())+AUDIT_LEASE_SECONDS,int(job.get("reassign",False)),*key))
                answer, assigned, expires = db.execute("""SELECT s.answer,l.actor,l.expires_at
                    FROM compact_gold_audit_slots s LEFT JOIN compact_gold_audit_leases l USING(genesis,id)
                    WHERE s.genesis=? AND s.id=?""",key).fetchone()
        except sqlite3.Error as error:
            raise CoreObservationError("Compact audit offers unavailable") from error
        return {"schema":"PGN_LIGHT_COMPACT_AUDIT_V1",**head,"id":identity,"answer":answer,
                "auditor":assigned or job["auditor"],"expires_at":expires}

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
        return bytes.fromhex(actor) in scripts

    def _self_recheck_activation(self, head):
        g = self.gateway
        metrics = g._call("getpgnnetworkmetrics",[2,60,60])
        _wire(isinstance(metrics,dict) and metrics.get("genesis")==g.genesis
              and metrics.get("bestblockhash")==head["head_hash"],"compact audit operator policy tip")
        policy = metrics.get("audit_operator_policy")
        _wire(isinstance(policy,dict) and policy.get("schema")=="PGN_AUDIT_OPERATOR_POLICY_V1"
              and policy.get("genesis")==g.genesis,"compact audit operator policy")
        activation = policy.get("activation_height")
        if policy.get("self_rechecks_permitted") is True and type(activation) is int and activation>=0:
            return activation
        return None

    def _claim(self, identity, actor, job, previous, *, owner_recheck=False):
        g = self.gateway
        with closing(sqlite3.connect(self.database)) as db, db:
            db.execute("BEGIN IMMEDIATE")
            now = int(time())
            key = (g.genesis,identity)
            current = db.execute("""SELECT s.answer,l.actor,l.lease,l.expires_at
                FROM compact_gold_audit_slots s LEFT JOIN compact_gold_audit_leases l USING(genesis,id)
                WHERE s.genesis=? AND s.id=?""",key).fetchone()
            if current is None or current[0] is not None or tuple(current[1:]) != previous:
                return None
            assigned, old_lease, deadline = previous
            if deadline is not None and now < deadline:
                return (old_lease,deadline) if assigned == actor else None
            if deadline is not None and job.get("reassign") and assigned == actor:
                return None
            if not owner_recheck:
                sibling = db.execute("""SELECT 1 FROM compact_gold_audit_slots s
                    LEFT JOIN compact_gold_audit_leases l USING(genesis,id)
                    WHERE s.genesis=? AND s.request_id=? AND s.id<>? AND COALESCE(l.actor,s.auditor)=?
                    AND json_extract(CAST(s.job AS TEXT),'$.slot')<>?
                    AND json_extract(CAST(s.job AS TEXT),'$.report_block')=?
                    AND json_extract(CAST(s.job AS TEXT),'$.seed_block')=? LIMIT 1""",
                    (g.genesis,job["request_id"],identity,actor,job["slot"],job["report_block"],job["seed_block"])).fetchone()
                if sibling is not None:
                    return None
            lease, expires = token_hex(32), now + AUDIT_LEASE_SECONDS
            db.execute("""INSERT INTO compact_gold_audit_leases VALUES (?,?,?,?,?,?)
                ON CONFLICT(genesis,id) DO UPDATE SET actor=excluded.actor,lease=excluded.lease,
                expires_at=excluded.expires_at""",(*key,actor,lease,expires,int(job.get("reassign",False))))
        return lease,expires

    def take(self, payload):
        if (type(payload) is not dict or payload.keys() != {"head_hash","actor","signature"}
                or not _hash(payload["head_hash"]) or type(payload["actor"]) is not str
                or not SCRIPT.fullmatch(payload["actor"])):
            raise InvalidScope("Expected a signed compact audit lookup")
        g = self.gateway
        head = g._ready_head(payload["head_hash"],"compact audit lookup")
        actor = payload["actor"]
        self._verify(actor,head["head_hash"],"take",{"actor":actor},payload["signature"])
        now = int(time())
        try:
            with closing(sqlite3.connect(self.database)) as db:
                # Look up each eligible group through its own index. A poll
                # with no assignments should not scan other miners' slots.
                slots = db.execute("""WITH eligible AS (
                    SELECT s.rowid AS slot_order, s.id, s.job, s.owner_signature,
                           l.actor, l.lease, l.expires_at
                    FROM compact_gold_audit_slots s LEFT JOIN compact_gold_audit_leases l USING(genesis,id)
                    WHERE s.genesis=:chain AND s.auditor=:actor AND s.answer IS NULL AND l.lease IS NULL
                    UNION ALL
                    SELECT s.rowid, s.id, s.job, s.owner_signature, l.actor, l.lease, l.expires_at
                    FROM compact_gold_audit_leases l JOIN compact_gold_audit_slots s USING(genesis,id)
                    WHERE l.genesis=:chain AND l.actor=:actor AND s.answer IS NULL
                          AND (l.expires_at>:now OR l.reassign=0)
                    UNION ALL
                    SELECT s.rowid, s.id, s.job, s.owner_signature, l.actor, l.lease, l.expires_at
                    FROM compact_gold_audit_leases l JOIN compact_gold_audit_slots s USING(genesis,id)
                    WHERE l.genesis=:chain AND l.reassign=1 AND l.expires_at<=:now AND l.actor<>:actor
                          AND s.answer IS NULL
                    ) SELECT id,job,owner_signature,actor,lease,expires_at FROM eligible
                    ORDER BY COALESCE(expires_at,9223372036854775807),slot_order""",
                    {"chain":g.genesis,"actor":actor,"now":now}).fetchall()
        except sqlite3.Error as error:
            raise CoreObservationError("Compact audit queue unavailable") from error
        replacement_allowed = None
        owner_policy_read = False
        owner_activation_height = None
        for identity,wire,owner_signature,assigned,lease,deadline in slots:
            job = json.loads(wire)
            inclusion = self._inclusion(head,job)
            if inclusion is None:
                continue
            owner_recheck = False
            if assigned is not None and assigned != actor:
                if replacement_allowed is None:
                    replacement_allowed = self._may_replace(head,actor)
                if not replacement_allowed:
                    continue
                if actor == inclusion["owner"]:
                    if not owner_policy_read:
                        owner_activation_height = self._self_recheck_activation(head)
                        owner_policy_read = True
                    owner_recheck = (owner_activation_height is not None
                                     and owner_activation_height<=inclusion["height"]+(0 if job.get("early") else 1))
                    if not owner_recheck:
                        continue
            if job.get("early"):
                inclusion = dict(inclusion)
                work = inclusion.pop("work")
            else:
                observed = g.planned_work(dict(anchor=inclusion["anchor"],actor_script=inclusion["owner"],
                                               round=inclusion["round"],head_hash=head["head_hash"],engine_contract=True),
                                          accepted_report=inclusion["block"])
                work = observed["work"]
            _wire(work.get("request_id")==job["request_id"] and all(work.get(key)==job[key] for key in ("start","end")),
                  "canonical compact audit range")
            try:
                claimed = self._claim(identity,actor,job,(assigned,lease,deadline),owner_recheck=owner_recheck)
            except sqlite3.Error as error:
                raise CoreObservationError("Compact audit lease unavailable") from error
            if claimed is None:
                continue
            return {"schema":"PGN_LIGHT_COMPACT_AUDIT_V1",**head,"assignment":dict(
                id=identity,job=job,inclusion=inclusion,owner_signature=owner_signature,work=work,
                auditor=actor,lease=claimed[0],expires_at=claimed[1])}
        return {"schema":"PGN_LIGHT_COMPACT_AUDIT_V1",**head,"assignment":None}

    def reply(self, payload):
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
                result = db.execute("""UPDATE compact_gold_audit_slots AS s SET answer=?
                    WHERE genesis=? AND id=? AND (answer=? OR (answer IS NULL AND EXISTS (
                      SELECT 1 FROM compact_gold_audit_leases l WHERE l.genesis=s.genesis AND l.id=s.id
                        AND l.lease=? AND l.expires_at>?)))""",
                    (payload["answer"],*key,payload["answer"],payload["lease"],int(time())))
                if result.rowcount != 1:
                    raise InvalidScope("Compact audit lease expired or already answered")
        except sqlite3.Error as error:
            raise CoreObservationError("Compact audit reply unavailable") from error
        return {"schema":"PGN_LIGHT_COMPACT_AUDIT_V1",**head,"id":payload["id"],"staged":True}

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
                           json_extract(value,'$[2]') AS seed_block FROM json_each(?)
                    ) SELECT q.request,json_extract(CAST(s.job AS TEXT),'$.slot'),
                        l.actor,l.expires_at,s.answer IS NOT NULL,
                        json_extract(CAST(s.job AS TEXT),'$.start'),
                        json_extract(CAST(s.job AS TEXT),'$.end')
                        FROM scopes q JOIN compact_gold_audit_slots s ON s.request_id=q.request
                        JOIN compact_gold_audit_leases l USING(genesis,id)
                        WHERE s.genesis=?
                        AND json_extract(CAST(s.job AS TEXT),'$.report_block')=q.report_block
                        AND json_extract(CAST(s.job AS TEXT),'$.seed_block')=q.seed_block
                        ORDER BY l.expires_at DESC""",
                        (json.dumps(scopes, separators=(",", ":")), self.gateway.genesis))
                for request,slot,actor,expires,answered,start,end in rows:
                    slots[request].setdefault(slot,dict(slot=slot,actor=actor,state="committed" if answered else "assigned",
                        deadline_clock="relay_wall_time",deadline_time=expires,expired=not answered and now>=expires,
                        start=start,end=end))
        except sqlite3.Error as error:
            raise CoreObservationError("Compact audit lease overview unavailable") from error
        return {request: list(entries.values()) for request, entries in slots.items()}

    def retire(self, request, report_block, seed_block):
        try:
            with closing(sqlite3.connect(self.database)) as db, db:
                db.execute("PRAGMA secure_delete=ON")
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
