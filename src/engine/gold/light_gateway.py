"""Typed backing functions for the private light-miner gateway."""

from base64 import b64decode, b64encode
from binascii import Error as Base64Error
from contextlib import contextmanager
import re
from threading import Lock, Thread, local
from time import monotonic, time

from gold_chain_rules import SHORT_MATURITY_FROM
from horizon_core_rpc import CoreRpcError


MAX_REQUEST_IDS = 8
HASH = re.compile(r"[0-9a-f]{64}")
ADDRESS = re.compile(r"[A-Za-z0-9]{1,128}")
SCRIPT = re.compile(r"(?:[0-9a-f]{2}){1,520}")
DECIMAL = re.compile(r"0|[1-9][0-9]{0,159}")
DUTY_STATUS = frozenset({
    "not_activated", "ready", "audit_permission_required", "audit_work_required",
    "audit_reference_required", "audit_already_used", "invalid_context",
})
JOB_STATUS = frozenset({"assigned", "committed", "passed", "failed"})
TICKET_PROPOSAL_FIELDS = frozenset({
    "schema", "request_body_version", "deadline_clock", "lease_seconds", "genesis",
    "anchor", "anchor_height", "request_id", "challenge", "miner_script", "reward_script",
})
REPORT_PROPOSAL_FIELDS = frozenset({
    "genesis", "parent", "request_id", "ticket", "report_root", "report_id", "challenge", "accepted",
})
SWEEP_HEAD_SECONDS = 0.5  # see LightGateway.sweep_head
HEAD_WAIT_MS = 500  # see LightGateway.watch_head
OPENING_SECONDS, ASLEEP_SECONDS = 20.0, 60.0  # see LightGateway._caught_up
HEAD_MEMORY_SECONDS = 1.0
GENESIS_CHECK_SECONDS = 60.0
ENVELOPE = re.compile(r"(?:[0-9a-f]{2}){1,4096}")


class InvalidScope(ValueError):
    """The caller supplied a noncanonical or oversized resume scope."""


class CoreObservationError(RuntimeError):
    """Core could not supply a supported, coherent observation."""


class BlockUnknown(CoreObservationError):
    """Core never held the block asked for (getblockheader -5), as one of a chain since rebuilt."""


class HeadChanged(CoreObservationError):
    """The request must be retried against an explicitly refreshed head."""


class RoundAlreadyAudited(CoreObservationError):
    """The authenticated miner's archived round is audited on the requested head."""


class ActorOrRoundNotAssigned(CoreObservationError):
    """Core rejected this actor or round against the verified Gold plan."""


class TicketPlanInactive(CoreObservationError):
    """Core rejected the plan at the exact requested head."""


class TicketAssignmentRejected(CoreObservationError):
    """Core definitively rejected the supplied Gold assignment proof."""


class SelfReservationNotAdmitted(CoreObservationError):
    """Core's verdict on a self-signed reservation at its tip (for instance the range was closed by the miner's
    own Gold). Still answered "try later" (503) as before; only its name says it is a verdict, not a failure."""


class IdentityPlaceHeld(CoreObservationError):
    """The place this node's own card asked for is mined by another computer of the identity (self_reservations.PlaceHeld).
    shared: the card has a ticket there too and finishes it first; else it tries the next place at once."""

    def __init__(self, shared):
        super().__init__("identity_place_shared" if shared else "identity_place_held")


def _validate_signature(signature):
    if not isinstance(signature, str) or not 0 < len(signature) <= 2048:
        raise InvalidScope("Expected a bounded native signature")
    try:
        decoded = b64decode(signature, validate=True)
    except (Base64Error, ValueError):
        raise InvalidScope("Expected a canonical native signature") from None
    if not decoded or b64encode(decoded).decode("ascii") != signature:
        raise InvalidScope("Expected a canonical native signature")


def _hash(value):
    return isinstance(value, str) and HASH.fullmatch(value) is not None and value != "0" * 64


def _uint(value, bound):
    return type(value) is int and 0 <= value < bound


def _wire(condition, field):
    if not condition:
        raise CoreObservationError(f"Invalid Core observation: {field}")


def _resume_scope(payload):
    if type(payload) is not dict or not {"actor", "request_ids"} <= payload.keys() or (
        payload.keys() - {"actor", "request_ids", "head_hash"}
    ):
        raise InvalidScope("Expected actor, request_ids, and an optional head_hash")
    actor = payload["actor"]
    request_ids = payload["request_ids"]
    if not isinstance(actor, str) or ADDRESS.fullmatch(actor) is None:
        raise InvalidScope("Canonical miner address required")
    if (type(request_ids) is not list or len(request_ids) > MAX_REQUEST_IDS
            or any(not _hash(item) for item in request_ids)
            or len(set(request_ids)) != len(request_ids)):
        raise InvalidScope(f"At most {MAX_REQUEST_IDS} distinct canonical request IDs required")
    expected_head = payload.get("head_hash")
    if "head_hash" in payload and not _hash(expected_head):
        raise InvalidScope("Canonical expected head hash required")
    return actor, tuple(request_ids), expected_head


def _exact_row(rows, key, request_id):
    _wire(type(rows) is list and len(rows) <= 1, key)
    if not rows:
        return None
    row = rows[0]
    _wire(type(row) is dict and row.get(key) == request_id, key)
    return row


def _deadline(row):
    clock = row.get("deadline_clock")
    if clock == "ledger_height":
        _wire(_uint(row.get("deadline"), 1 << 31), "deadline")
        return {"deadline_clock": clock, "deadline": row["deadline"]}
    _wire(clock == "median_chain_time" and _uint(row.get("deadline_time"), 1 << 63),
          "deadline_time")
    return {"deadline_clock": clock, "deadline_time": row["deadline_time"]}


def _job_identity(row):
    _wire(type(row) is dict and _uint(row.get("slot"), 2)
          and _uint(row.get("attempt"), 1 << 32), "audit identity")
    return {"slot": row["slot"], "attempt": row["attempt"]}


def _commitment(row):
    value = row.get("commitment")
    _wire(isinstance(value, str) and HASH.fullmatch(value) is not None, "audit commitment")
    return value


def _ticket(row):
    start, end = row.get("start"), row.get("end")
    _wire(all(isinstance(x, str) and DECIMAL.fullmatch(x) is not None for x in (start, end))
          and int(start) < int(end), "ticket range")
    _wire(row.get("state") in ("assigned", "submitted_pending_audits"), "ticket state")
    number = row.get("ticket_number")
    _wire(isinstance(number, str) and DECIMAL.fullmatch(number) is not None
          and number != "0", "ticket number")
    ticket = {"state": row["state"], "ticket_number": number, "start": start, "end": end}
    ticket.update(_deadline(row))
    if row["state"] == "submitted_pending_audits":
        _wire(_hash(row.get("report_root")), "ticket report root")
        ticket["report_root"] = row["report_root"]
    return ticket


def _report(row, audit_state, head_height):
    _wire(_hash(row.get("report_root")) and _hash(row.get("block")) and _hash(row.get("ticket"))
          and _uint(row.get("height"), head_height + 1), "report location")
    if audit_state is not None:
        _wire(type(audit_state.get("audited")) is bool, "report audit status")
    return {
        "ticket": row["ticket"],
        "report_root": row["report_root"],
        "block": row["block"],
        "height": row["height"],
        "audited": audit_state["audited"] if audit_state is not None else None,
    }


def _own_audits(state, script):
    if state is None:
        return []
    jobs = state.get("jobs")
    _wire(type(jobs) is list and len(jobs) <= 2, "audit jobs")
    projected = []
    slots = set()
    for row in jobs:
        job = _job_identity(row)
        _wire(job["slot"] not in slots, "duplicate audit slot")
        slots.add(job["slot"])
        _wire(isinstance(row.get("actor"), str) and SCRIPT.fullmatch(row["actor"]) is not None,
              "audit actor")
        if row["actor"] != script:
            continue
        stage = row.get("state")
        _wire(isinstance(stage, str) and stage in JOB_STATUS and type(row.get("expired")) is bool,
              "audit state")
        job.update(state=stage, expired=row["expired"])
        job.update(_deadline(row))
        if "commitment" in row:
            job["commitment"] = _commitment(row)
        projected.append(job)
    return projected


class LightGateway:
    """The caller supplies the existing trusted loopback Core RPC transport."""

    def __init__(self, rpc, expected_genesis, *, report_publisher=None, ticket_publisher=None,
                 audit_commit_stager=None, audit_openings=None, genesis_work=False):
        if not _hash(expected_genesis):
            raise ValueError("Explicit canonical chain genesis required")
        self.rpc = rpc
        self.genesis = expected_genesis
        self.report_publisher = report_publisher
        self.ticket_publisher = ticket_publisher
        self.audit_commit_stager = audit_commit_stager
        self.audit_openings = audit_openings
        self.genesis_work = genesis_work

    def _call(self, method, args=None):
        try:
            return self.rpc.call(method, args)
        except Exception as exc:
            if (method == "pgnpreviewticketlane" and getattr(exc, "code", None) == -8
                    and str(exc) == "Actor or round is absent from the anchored plan"):
                raise ActorOrRoundNotAssigned() from None
            if (method == "pgnpreviewticketlane" and getattr(exc, "code", None) == -25
                    and str(exc) == "Ticket plan is no longer active at this tip"):
                raise TicketPlanInactive() from None
            if (method == "pgnpreviewticketlane" and isinstance(exc, CoreRpcError)
                    and exc.code == -25 and args and len(args) > 13 and args[13] is not None
                    and str(exc) in ("Ticket assignment signature rejected", "Ticket assignment epoch rejected")):
                raise TicketAssignmentRejected() from None
            if (method == "pgnpreviewticketlane" and isinstance(exc, CoreRpcError) and exc.code == -25
                    and str(exc) == "Self reservation rejected"):
                raise SelfReservationNotAdmitted(f"Core read {method} failed") from CoreRpcError(exc.code, exc)
            if (method == "pgnpreviewticketlane" and getattr(exc, "code", None) == -25
                    and str(exc) == "Expected ready chain tip is unavailable"
                    and args and len(args) > 10 and args[10] is not None
                    and self._head()["head_hash"] != args[10]):
                raise HeadChanged("Core moved while reading the Gold plan") from None
            if method == "getblockheader" and getattr(exc, "code", None) == -5:
                raise BlockUnknown(f"Core read {method} failed") from None
            # Avoid returning Core's raw errors, endpoints, or transport details to clients.
            suffix = " is unavailable" if getattr(exc, "code", None) == -32601 else " failed"
            if isinstance(exc, CoreRpcError):
                # Core's own reason stays in this node's gateway log (loopback_http writes the cause), never
                # in an answer: without it a refusal said only "Core read X failed" (WIZZ, 9 Dec 2026).
                raise CoreObservationError(f"Core read {method}{suffix}") from CoreRpcError(exc.code, exc)
            raise CoreObservationError(f"Core read {method}{suffix}") from None

    _sweep = local()  # per thread: the head the relay's announce sweep is opening its lists on

    @contextmanager
    def sweep_head(self):
        """The relay lists what each kind of piece announces every two seconds. Each list begins by reading the head:
        eight readings a sweep, 250 of the 300 a minute a node asked its Core (bench zero-doublon44, 20 Dec 2026).
        The first reading of a list may be the one another list of this thread made less than SWEEP_HEAD_SECONDS ago.
        Every later check of that list, and all that is judged or written elsewhere, reads Core as before."""
        self._sweep.opening = True
        try:
            yield
        finally:
            self._sweep.opening = False

    def watch_head(self, stop):
        """One thread of a full node keeps Core's head in memory; every other reading of the head takes it from there.
        Course zero-doublon52 (WIZZ, 20 Dec 2026, 25 miners, load 35 on 8 cores): each node asked its Core for the head
        2,500 to 4,000 times a minute (getblockchaininfo, getblockhash 0), each call in the queue of the heavy ones
        (a block template, a ticket plan: up to 4.2 s), and one head read waited up to 3.9 s; the miner asking with it.
        Here Core is read once, then waitfornewblock (Core's own tip notification, no lock while it waits) answers
        within milliseconds of a new tip or after HEAD_WAIT_MS: about 240 calls a minute, from one thread. A head older
        than HEAD_MEMORY_SECONDS (Core silent) is never served: the reading falls back to Core, as before. Nothing is
        judged on memory alone that was not before: every Core call given a head still refuses a tip that moved."""
        while not stop.is_set():
            try:
                head = self._read_head()
                before = self.__dict__.get("_memory")
                self._memory = monotonic(), head
                if before is None or before[1]["head_hash"] != head["head_hash"]:
                    for wake in list(self.__dict__.get("tip_listeners", ())):  # the audit service, at once
                        try:
                            wake()
                        except Exception:
                            pass
                    Thread(target=self._read_gold_target, args=(head["head_hash"],), name="gold-target", daemon=True).start()
                self._call("waitfornewblock", [HEAD_WAIT_MS, head["head_hash"]])
            except Exception:
                self._memory = None
                stop.wait(0.2)
        self._memory = None

    def _read_gold_target(self, tip):
        """The Gold target of the block after this tip, read once a block and beside the questions, for status()."""
        try:
            state = self._call("getpgnstate", [0, 1])
            if state["bestblockhash"] == tip and _uint(state["merit_target_q16"], 1 << 23):
                self._gold_target = tip, state["merit_target_q16"]
        except Exception:
            pass  # the miners keep the target of their ticket

    def _remembered(self):
        """The head the watching thread read less than HEAD_MEMORY_SECONDS ago, or None."""
        memory = self.__dict__.get("_memory")
        if memory is None or monotonic() - memory[0] >= HEAD_MEMORY_SECONDS:
            return None
        return dict(memory[1])

    def _head(self):
        remembered = self._remembered()
        if remembered is not None:
            return remembered
        sweep = self._sweep
        if not getattr(sweep, "opening", False):
            return self._read_head()
        sweep.opening, now = False, monotonic()
        owner, at, head = getattr(sweep, "known", (None, 0.0, None))
        if owner is not self or now - at >= SWEEP_HEAD_SECONDS or not head["ready"]:
            head = self._read_head()
            sweep.known = self, now, head
        return dict(head)

    opens_with_neighbours = False  # True on the gateway of a full node of the network

    @property
    def opened_at(self):
        """When this gateway last came level with its neighbours; None until then. The relay listens to them from there."""
        return self.__dict__.get("_opened_at") if self.opens_with_neighbours else 0.0

    _opening_turn = Lock()  # one reading of the neighbours at a time: an opening has one time only

    def _caught_up(self, height):
        if not self.opens_with_neighbours:
            return True
        with self._opening_turn:
            level = self._level(height)
            if not level:
                self._opened_at = None
            elif self.opened_at is None:
                self._opened_at = monotonic()
            return level

    def _level(self, height):
        """Whether a node that opens has the blocks its neighbours have. Core cannot tell by itself: it indexes a block
        with its body only, and leaves its initial download at once when its last block is less than a day old. A
        ticket drawn before the first neighbour answers can be one the network finished while this computer was off.
        What a neighbour announces is only its word: more of them must be level than ahead, and blocks announced that
        do not come within OPENING_SECONDS of the last one are not waited for (the network's own come minutes apart).
        Then it is open, later blocks being the network's ordinary delay, until Core itself goes back (one that
        crashed reopens without its last blocks) or the computer slept: the head is read twice a second, so a minute
        without a reading is a sleep, and only what neighbours say after it counts. A node nobody answers works alone
        after OPENING_SECONDS, but still listens: a computer often opens Horizon before its network."""
        now, clock = monotonic(), time()
        opened, seen, awake = self.__dict__.get("_open_state", (None, clock, 0))
        if abs(clock - seen) >= ASLEEP_SECONDS:
            opened, awake, self._opening, self._opened_at = None, int(clock), None, None
        if opened is not None and height >= opened:
            self._open_state = height, clock, awake
            return True
        self._open_state = None, clock, awake
        announced = [peer["pgn_announced_height"] for peer in self._call("getpeerinfo")
                     if type(peer.get("pgn_announced_height")) is int and peer["pgn_announced_height"] >= 0
                     and peer.get("lastrecv", awake) >= awake]
        opening = self.__dict__.get("_opening")
        # The first announcement starts the wait again; a neighbour that leaves does not.
        waiting_for = height if announced or opening is not None and opening[0] is not None else None
        if opening is None or opening[0] != waiting_for:
            opening = self._opening = waiting_for, now
        waited = now - opening[1] >= OPENING_SECONDS
        if announced and (waited or 2 * sum(blocks > height + 1 for blocks in announced) < len(announced)):
            self._open_state, self._opening = (height, clock, awake), None
            return True
        return waited

    def _read_head(self):
        info = self._call("getblockchaininfo")
        _wire(type(info) is dict, "chain info")
        blocks, headers = info.get("blocks"), info.get("headers")
        _wire(_hash(info.get("bestblockhash")) and _uint(blocks, 1 << 31)
              and _uint(headers, 1 << 31) and type(info.get("initialblockdownload")) is bool,
              "chain head")
        if _uint(info.get("mediantime"), 1 << 63):
            self._median_time = info["mediantime"]
        return {
            "genesis": self.genesis,
            "head_hash": info["bestblockhash"],
            "head_height": blocks,
            "ready": headers == blocks and (not info["initialblockdownload"] or
                (self.genesis_work and blocks == 0 and info["bestblockhash"] == self.genesis))
                and self._caught_up(blocks),
        }

    def status(self):
        """GET /v1/status. Reporting readiness does not grant mining permission.
        While the head is watched (watch_head), block 0 is read once a minute, never for each question: the 1,538
        status questions a minute of course zero-doublon52 each read it."""
        if self._remembered() is not None:
            self._check_genesis()
        else:
            _wire(self._call("getblockhash", [0]) == self.genesis, "chain genesis")
        status = {"schema": "PGN_LIGHT_STATUS_V1", **self._head()}
        if self.__dict__.get("head_pushed") is True and self._remembered() is not None:
            status["status_next"] = True  # this node pushes its next block (loopback_http._status_next)
        tip, target = self.__dict__.get("_gold_target", (None, 0))
        if tip == status["head_hash"]:
            status["gold_target_q16"] = target
        if SHORT_MATURITY_FROM.get(self.genesis) and "_median_time" in self.__dict__:
            status["median_time"] = self._median_time  # a wallet without a node judges its mined coins with it
        return status

    def _check_genesis(self):
        if monotonic() - self.__dict__.get("_genesis_checked", -GENESIS_CHECK_SECONDS) >= GENESIS_CHECK_SECONDS:
            _wire(self._call("getblockhash", [0]) == self.genesis, "chain genesis")
            self._genesis_checked = monotonic()

    def _match_head(self, exact, head):
        _wire(type(exact) is dict and exact.get("genesis") == self.genesis, "native genesis")
        _wire(_hash(exact.get("bestblockhash")) and _uint(exact.get("height"), 1 << 31),
              "native head")
        if exact["bestblockhash"] != head["head_hash"] or exact["height"] != head["head_height"]:
            raise HeadChanged("Core moved during reconcile")

    def _actor_script(self, actor):
        result = self._call("validateaddress", [actor])
        _wire(type(result) is dict and type(result.get("isvalid")) is bool, "address validation")
        if not result["isvalid"] or result.get("address") != actor:
            raise InvalidScope("Canonical miner address required")
        script = result.get("scriptPubKey")
        _wire(isinstance(script, str) and SCRIPT.fullmatch(script) is not None, "actor script")
        return script

    def _duty(self, actor, head):
        raw = self._call("getpgnworkdutystatus", [actor])
        self._match_head(raw, head)
        status = raw.get("status")
        _wire(raw.get("schema") == "PGN_NATIVE_WORK_DUTY_STATUS_V1"
              and type(raw.get("enforced")) is bool and isinstance(status, str)
              and status in DUTY_STATUS and raw["enforced"] == (status != "not_activated"),
              "work-duty status")
        duty = {"enforced": raw["enforced"], "status": status}
        if not duty["enforced"]:
            return duty
        refs = raw.get("credits")
        _wire(type(raw.get("may_request")) is bool and type(refs) is list and len(refs) <= 2,
              "work-duty references")
        credits = []
        seen = set()
        for row in refs:
            credit = _job_identity(row)
            request = row.get("request_id")
            key = (request, credit["slot"], credit["attempt"]) if _hash(request) else None
            _wire(key is not None and key not in seen, "work-duty reference")
            seen.add(key)
            credits.append({"request_id": request, **credit, "commitment": _commitment(row)})
        duty.update(may_request=raw["may_request"], credits=credits)
        return duty

    def _work_view(self, request_id, head):
        view = self._call("getpgnworkview", ["audits", 0, 1, request_id])
        _wire(type(view) is dict and view.get("schema") == "PGN_WORK_VIEW_V1"
              and view.get("kind") == "audits" and view.get("request_id") == request_id,
              "exact work projection")
        native = view.get("state")
        self._match_head(native, head)
        return view

    def _item(self, request_id, script, head):
        view = self._work_view(request_id, head)
        native = view["state"]
        lease = _exact_row(native.get("leases"), "request", request_id)
        report = _exact_row(view.get("reports"), "request_id", request_id)
        audits = _exact_row(view.get("audits"), "request_id", request_id)
        for row in (lease, report):
            if row is not None:
                owner = row.get("miner_script")
                _wire(isinstance(owner, str) and SCRIPT.fullmatch(owner) is not None, "owner script")
        if lease is not None and report is not None:
            _wire(lease["miner_script"] == report["miner_script"]
                  and lease.get("report_root") == report.get("report_root"), "lease/report binding")
        own_ticket = _ticket(lease) if lease is not None and lease["miner_script"] == script else None
        own_report = _report(report, audits, head["head_height"]) if (
            report is not None and report["miner_script"] == script
        ) else None
        own_audits = _own_audits(audits, script)
        return {
            "request_id": request_id,
            "observed": own_ticket is not None or own_report is not None or bool(own_audits),
            "ticket": own_ticket,
            "report": own_report,
            "audits": own_audits,
        }

    def reconcile(self, payload):
        """POST /v1/reconcile. Clients refresh status before retrying a moved head."""
        actor, request_ids, expected_head = _resume_scope(payload)
        head = self._ready_head(expected_head, "reconcile")
        script = self._actor_script(actor)
        duty = self._duty(actor, head)
        items = [self._item(request_id, script, head) for request_id in request_ids]
        if self._head() != head:
            raise HeadChanged("Core moved during reconcile")
        return {"schema": "PGN_LIGHT_RECONCILE_V1", **head, "work_duty": duty, "items": items}

    def _ready_head(self, expected_head, operation):
        # While the head is watched, the head alone: the whole status packet (plan, epoch, door fields) was built
        # here for each miner request and thrown away but for these four keys.
        status = self.status() if self._remembered() is None else (self._check_genesis() or self._head())
        head = {key: status[key] for key in ("genesis", "head_hash", "head_height", "ready")}
        if expected_head is not None and expected_head != head["head_hash"]:
            raise HeadChanged("Expected head is no longer current")
        if not head["ready"]:
            raise CoreObservationError(f"Core is not ready for {operation}")
        return head

    def ticket_work(self, payload):
        scope = {"actor", "head_hash", "request_id"}
        if type(payload) is not dict or payload.keys() != scope:
            raise InvalidScope("Expected an exact ticket scope")
        actor, head_hash, request = (payload[key] for key in ("actor", "head_hash", "request_id"))
        if not isinstance(actor, str) or not ADDRESS.fullmatch(actor) or not all(map(_hash, (head_hash, request))):
            raise InvalidScope("Expected a canonical ticket identity")
        head = self._ready_head(head_hash, "ticket work")
        script = self._actor_script(actor)
        state = self._work_view(request, head)["state"]
        lease = _exact_row(state.get("leases"), "request", request)
        if lease is None or lease.get("miner_script") != script or lease.get("state") != "assigned":
            raise InvalidScope("No active ticket assigned to this actor")
        ticket = _ticket(lease)
        work = self._call("getpgnscientificwork", [request, "0" * 64])
        if self._head() != head:
            raise HeadChanged("Core moved during ticket work")
        _wire(type(work) is dict and work.get("schema") == "PGN_NATIVE_SCIENTIFIC_WORK1"
              and work.get("genesis") == self.genesis and work.get("parent") == head_hash
              and work.get("accepted") is False and work.get("request_id") == request
              and work.get("miner_script") == script and work.get("reward_script") == lease.get("reward_script")
              and work.get("segments") == 100 and work.get("report_root") == "0" * 64
              and _hash(work.get("ticket")) and _hash(work.get("work_id")), "native ticket work binding")
        length, numerator, denominator = (work.get(key) for key in ("length", "target_numerator", "target_denominator"))
        _wire(all(isinstance(value, str) and DECIMAL.fullmatch(value) and int(value) > 0
                  for value in (length, numerator, denominator))
              and work.get("start") == ticket["start"] and int(length) == int(ticket["end"]) - int(ticket["start"]),
              "native ticket target and range")
        return {"schema": "PGN_LIGHT_TICKET_WORK_V1", **head, "assignment": {
            **ticket, "request_id": request, "ticket": work["ticket"], "actor": script, "work_id": work["work_id"],
            "target_numerator": numerator, "target_denominator": denominator,
        }}

    def audit_work(self, payload):
        """Return the current assignment and scientific target for its exact owner."""
        required = {"actor", "head_hash", "request_id", "slot", "attempt"}
        if type(payload) is not dict or payload.keys() != required:
            raise InvalidScope("Expected a confirmed audit scope")
        actor, request_id, head_hash = payload["actor"], payload["request_id"], payload["head_hash"]
        slot, attempt = payload["slot"], payload["attempt"]
        if (not isinstance(actor, str) or ADDRESS.fullmatch(actor) is None
                or not _hash(request_id) or not _hash(head_hash)
                or not _uint(slot, 2) or not _uint(attempt, 1 << 32)):
            raise InvalidScope("Canonical audit identity and head required")

        head = self._ready_head(head_hash, "audit work")
        script = self._actor_script(actor)
        view = self._work_view(request_id, head)
        report = _exact_row(view.get("reports"), "request_id", request_id)
        audits = _exact_row(view.get("audits"), "request_id", request_id)
        jobs = audits.get("jobs") if audits else []
        _wire(type(jobs) is list and len(jobs) <= 2, "audit work slots")
        matches = [job for job in jobs if _job_identity(job) == {"slot": slot, "attempt": attempt}]
        if self._head() != head:
            raise HeadChanged("Core moved during audit work")
        if (report is None or len(matches) != 1 or matches[0].get("actor") != script
                or matches[0].get("state") != "assigned" or matches[0].get("expired") is not False
                or matches[0].get("actor_policy_accepted") is not True):
            raise InvalidScope("No active audit with this actor, slot and attempt")

        job = matches[0]
        ticket, report_root = report.get("ticket"), report.get("report_root")
        _wire(_hash(ticket) and _hash(report_root), "audit work report binding")
        work = self._call("getpgnscientificwork", [request_id, report_root])
        if self._head() != head:
            raise HeadChanged("Core moved during scientific work")
        _wire(type(work) is dict and work.get("schema") == "PGN_NATIVE_SCIENTIFIC_WORK1"
              and work.get("genesis") == self.genesis and work.get("parent") == head_hash
              and work.get("accepted") is False and work.get("request_id") == request_id
              and work.get("ticket") == ticket and work.get("report_root") == report_root
              and work.get("segments") == 100, "scientific audit work binding")
        start, length = work.get("start"), work.get("length")
        numerator, denominator = work.get("target_numerator"), work.get("target_denominator")
        _wire(all(isinstance(x, str) and DECIMAL.fullmatch(x) for x in (start, length, numerator, denominator))
              and int(length) >= 100 and int(numerator) > 0 and int(denominator) > 0, "audit work policy")
        ranges = job.get("ranges")
        _wire(type(ranges) is list and len(ranges) == 5, "five assigned audit ranges")
        origin, width = int(start), int(length)
        seen = set()
        for item in ranges:
            _wire(type(item) is dict and set(item) == {"index", "start", "end"}
                  and _uint(item["index"], 100), "audit partition")
            part = item["index"]
            _wire(part not in seen and item["start"] == str(origin + width * part // 100)
                  and item["end"] == str(origin + width * (part + 1) // 100), "audit partition geometry")
            seen.add(part)
        return {"schema": "PGN_LIGHT_AUDIT_WORK_V1", **head, "assignment": {
            "request_id": request_id, "slot": slot, "attempt": attempt, "actor": script,
            "ticket": ticket, "report_root": report_root, "ranges": ranges,
            "target_numerator": numerator, "target_denominator": denominator, **_deadline(job),
        }}

    def prepare(self, payload):
        """POST /v1/prepare. Returns only a typed unsigned Core proposal."""
        if type(payload) is dict and payload.get("kind") == "audit_commit":
            return self._prepare_audit_commit(payload)
        if type(payload) is dict and payload.get("kind") == "report_commit":
            return self._prepare_report_commit(payload)
        if (type(payload) is not dict or payload.keys() != {"kind", "actor", "reward", "head_hash"}
                or payload["kind"] != "ticket" or not _hash(payload["head_hash"])):
            raise InvalidScope("Expected an unsigned ticket scope and canonical head hash")
        actor, reward = payload["actor"], payload["reward"]
        if any(not isinstance(value, str) or ADDRESS.fullmatch(value) is None
               for value in (actor, reward)):
            raise InvalidScope("Canonical miner and reward addresses required")

        head_hash = payload["head_hash"]
        head = self._ready_head(head_hash, "prepare")
        miner_script = self._actor_script(actor)
        reward_script = miner_script if reward == actor else self._actor_script(reward)
        try:
            proposal = self._call("getpgnticketrequest", [actor, reward, None, head_hash])
        except CoreObservationError:
            if self._head() != head:
                raise HeadChanged("Core moved during prepare") from None
            raise
        if self._head() != head:
            raise HeadChanged("Core moved during prepare")

        _wire(type(proposal) is dict and proposal.keys() == TICKET_PROPOSAL_FIELDS
              and proposal["schema"] == "PGN_TICKET_REQUEST_RPC_V2", "unsigned ticket proposal")
        _wire(proposal["genesis"] == self.genesis and proposal["anchor"] == head_hash
              and type(proposal["anchor_height"]) is int
              and proposal["anchor_height"] == head["head_height"], "ticket proposal anchor")
        _wire(proposal["miner_script"] == miner_script and proposal["reward_script"] == reward_script,
              "ticket proposal scripts")
        version, lease = proposal["request_body_version"], proposal["lease_seconds"]
        _wire(type(version) is int and _uint(lease, 1 << 32)
              and ((version == 1 and lease == 0 and proposal["deadline_clock"] == "ledger_height")
                   or (version == 2 and lease > 0 and proposal["deadline_clock"] == "median_chain_time")),
              "ticket proposal lease")
        challenge = proposal["challenge"]
        _wire(_hash(proposal["request_id"]) and isinstance(challenge, str)
              and 0 < len(challenge) <= 4096 and challenge.isascii(), "ticket proposal challenge")
        return {"schema": "PGN_LIGHT_PREPARE_V1", "kind": "ticket", **head, "proposal": proposal}

    def submit_ticket(self, payload):
        """Verify a locally signed request and confirm its inclusion on the current branch."""
        fields = {"head_hash", "actor", "reward", "request_id", "signature"}
        if (type(payload) is not dict or payload.keys() != fields
                or not _hash(payload["head_hash"]) or not _hash(payload["request_id"])
                or any(not isinstance(payload[key], str) or not ADDRESS.fullmatch(payload[key])
                       for key in ("actor", "reward"))):
            raise InvalidScope("Expected a signed ticket scope")
        signature = payload["signature"]
        _validate_signature(signature)
        if self.ticket_publisher is None:
            raise CoreObservationError("Ticket publication is unavailable")
        parent, request, actor, reward = (payload[key] for key in ("head_hash", "request_id", "actor", "reward"))
        head = self._head()
        if not head["ready"]:
            raise HeadChanged("Core is not ready for ticket submission")
        miner_script = self._actor_script(actor)
        reward_script = miner_script if actor == reward else self._actor_script(reward)
        try:
            signed = self._call("getpgnticketrequest", [actor, reward, signature, parent])
        except CoreObservationError:
            if self._head() != head:
                raise HeadChanged("Core moved during ticket submission") from None
            raise
        _wire(type(signed) is dict and signed.keys() == TICKET_PROPOSAL_FIELDS | {"envelope"}
              and signed["schema"] == "PGN_TICKET_REQUEST_RPC_V2" and signed["genesis"] == self.genesis
              and signed["anchor"] == parent and _uint(signed["anchor_height"], 1 << 31)
              and signed["miner_script"] == miner_script and signed["reward_script"] == reward_script
              and signed["request_id"] == request and isinstance(signed["envelope"], str)
              and ENVELOPE.fullmatch(signed["envelope"]), "signed native ticket request")
        if self._head() != head:
            raise HeadChanged("Core moved before ticket publication")
        height = signed["anchor_height"] + 1
        published = None
        if head["head_hash"] == parent:
            _wire(height == head["head_height"] + 1, "ticket publication height")
            published = self.ticket_publisher(parent, signed["envelope"])
            _wire(_hash(published), "ticket inclusion block")
            head = self._head()
        if not head["ready"] or head["head_height"] < height:
            raise HeadChanged("Ticket inclusion was not observed on the current branch")
        block = self._call("getblockhash", [height])
        _wire(_hash(block), "canonical ticket inclusion block")
        if published is not None and published != block:
            raise HeadChanged("Ticket publication moved to a different branch")
        accepted = self._call("getblock", [block, 2])
        _wire(type(accepted) is dict and accepted.get("hash") == block
              and accepted.get("previousblockhash") == parent and accepted.get("height") == height,
              "ticket inclusion block scope")
        transactions = accepted.get("tx")
        _wire(type(transactions) is list and transactions and type(transactions[0]) is dict
              and type(transactions[0].get("vout")) is list, "ticket inclusion coinbase")
        outputs = transactions[0]["vout"]
        included = any(type(output) is dict and type(output.get("scriptPubKey")) is dict
                       and output["scriptPubKey"].get("hex") == signed["envelope"] for output in outputs)
        if not included or self._head() != head:
            raise HeadChanged("Signed ticket inclusion was not observed on the current branch")
        return {"schema": "PGN_LIGHT_TICKET_INCLUSION_V1", **head,
                "request_id": request, "anchor": parent, "block": block, "inclusion_height": height}

    def _prepare_report_commit(self, payload):
        if (payload.keys() != {"kind", "head_hash", "request_id", "report_root"}
                or not all(_hash(payload[field]) for field in ("head_hash", "request_id", "report_root"))):
            raise InvalidScope("Expected a report commitment and its exact ticket and chain head")
        parent, request, root = (payload[field] for field in ("head_hash", "request_id", "report_root"))
        head = self._ready_head(parent, "report commit prepare")
        try:
            proposal = self._call("getpgnreportcommit", [request, root])
        except CoreObservationError:
            if self._head() != head:
                raise HeadChanged("Core moved during report commit prepare") from None
            raise
        if self._head() != head:
            raise HeadChanged("Core moved during report commit prepare")
        _wire(type(proposal) is dict and proposal.keys() == REPORT_PROPOSAL_FIELDS
              and proposal["accepted"] is False and proposal["genesis"] == self.genesis
              and proposal["parent"] == parent and proposal["request_id"] == request
              and proposal["report_root"] == root and _hash(proposal["ticket"])
              and _hash(proposal["report_id"]) and isinstance(proposal["challenge"], str)
              and 0 < len(proposal["challenge"]) <= 1024 and proposal["challenge"].isascii(),
              "unsigned native report commitment proposal")
        return {"schema": "PGN_LIGHT_PREPARE_V1", "kind": "report_commit", **head, "proposal": proposal}

    def submit_report(self, payload):
        """Accept a signed commitment through the owned publication path."""
        fields = {"head_hash", "request_id", "report_root", "report_id", "signature"}
        if (type(payload) is not dict or payload.keys() != fields
                or not all(_hash(payload[field]) for field in fields - {"signature"})):
            raise InvalidScope("Expected the signed report commitment scope")
        signature = payload["signature"]
        _validate_signature(signature)
        if self.report_publisher is None:
            raise CoreObservationError("Report publication is unavailable")
        parent, request, root, report_id = (payload[field] for field in ("head_hash", "request_id", "report_root", "report_id"))
        head = self._ready_head(parent, "report submission")
        try:
            signed = self._call("getpgnreportcommit", [request, root, signature])
        except CoreObservationError:
            if self._head() != head:
                raise HeadChanged("Core moved during report submission") from None
            raise
        _wire(type(signed) is dict and signed.keys() == REPORT_PROPOSAL_FIELDS | {"envelope"}
              and signed["accepted"] is False and signed["genesis"] == self.genesis
              and signed["parent"] == parent and signed["request_id"] == request
              and signed["report_root"] == root and signed["report_id"] == report_id
              and isinstance(signed["envelope"], str) and ENVELOPE.fullmatch(signed["envelope"]),
              "signed native report commitment")
        if self._head() != head:
            raise HeadChanged("Core moved before report publication")
        observed = head
        block = self._observed_report_block(signed, observed)
        if block is None:
            block = self.report_publisher(parent, signed["envelope"])
            _wire(_hash(block), "report inclusion block")
            observed = self._head()
            if self._observed_report_block(signed, observed) != block:
                raise HeadChanged("Report inclusion was not observed on the current branch")
        return {"schema": "PGN_LIGHT_REPORT_INCLUSION_V1", **observed,
                "request_id": request, "report_id": report_id, "report_root": root, "block": block}

    def _observed_report_block(self, signed, head):
        if not head["ready"]:
            raise HeadChanged("Core became unavailable while observing report inclusion")
        request = signed["request_id"]
        view = self._work_view(request, head)
        row = _exact_row(view.get("reports"), "request_id", request)
        if self._head() != head:
            raise HeadChanged("Core moved while observing report inclusion")
        if row is None:
            return None
        _wire(row.get("ticket") == signed["ticket"] and row.get("report_root") == signed["report_root"]
              and _hash(row.get("block")), "confirmed native report identity")
        return row["block"]

    def prepare_opening(self, payload):
        return self._opening(payload, signed=False)

    def submit_opening(self, payload):
        return self._opening(payload, signed=True)

    def _opening(self, payload, *, signed):
        fields = {"action", "actor", "head_hash", "request_id", "slot", "attempt", "body"}
        if signed:
            fields.add("signature")
        if type(payload) is not dict or payload.keys() != fields:
            raise InvalidScope("Expected the exact native opening scope")
        action, actor, head_hash, request, slot, attempt, body = (
            payload[key] for key in ("action", "actor", "head_hash", "request_id", "slot", "attempt", "body"))
        if (action not in ("reveal", "reveal_report") or not isinstance(actor, str) or not ADDRESS.fullmatch(actor)
                or not _hash(head_hash) or not _hash(request) or not _uint(slot, 2) or not _uint(attempt, 1 << 32)
                or (action == "reveal_report" and (slot != 0 or attempt != 0))
                or not isinstance(body, str) or not 0 < len(body) <= 131072
                or re.fullmatch(r"(?:[0-9a-f]{2})+", body) is None):
            raise InvalidScope("Invalid native opening scope")
        signature = payload.get("signature")
        if signed:
            _validate_signature(signature)
        if self.audit_openings is None:
            raise CoreObservationError("Audit opening staging is unavailable")
        head = self._ready_head(head_hash, "audit opening")
        script = self._actor_script(actor)
        view = self._work_view(request, head)
        report = _exact_row(view.get("reports"), "request_id", request)
        audit = _exact_row(view.get("audits"), "request_id", request)
        jobs = audit.get("jobs") if audit else None
        if (report is None or type(jobs) is not list or len(jobs) != 2
                or any(type(job) is not dict or job.get("state") not in ("committed", "passed", "failed")
                       for job in jobs)):
            raise InvalidScope("Report is waiting for both audit commitments")
        if action == "reveal_report":
            allowed = report.get("miner_script") == script
        else:
            allowed = any(job.get("slot") == slot and job.get("attempt") == attempt
                          and job.get("actor") == script for job in jobs)
        if not allowed:
            raise InvalidScope("Opening does not belong to this actor")
        prefix = self.audit_openings.prefix(head_hash, request)
        proposal = self._call("getpgnauditevent", [action, actor, request, slot, attempt, body, signature, prefix])
        if self._head() != head:
            raise HeadChanged("Core moved during audit opening")
        _wire(type(proposal) is dict and proposal.get("accepted") is False and proposal.get("available") is True
              and proposal.get("genesis") == self.genesis and proposal.get("parent") == head_hash
              and proposal.get("request_id") == request and proposal.get("actor") == script
              and proposal.get("slot") == slot and proposal.get("attempt") == attempt
              and proposal.get("proposal_context_version") == 1 and proposal.get("preceding_event_count") == len(prefix),
              "native audit opening proposal")
        result = {**head, "request_id": request, "actor": script, "action": action, "slot": slot, "attempt": attempt}
        if not signed:
            challenge = proposal.get("challenge")
            _wire(isinstance(challenge, str) and 0 < len(challenge) <= 4096 and challenge.isascii()
                  and "envelope" not in proposal, "unsigned opening challenge")
            return {"schema": "PGN_LIGHT_OPENING_PREPARE_V1", **result, "challenge": challenge}
        envelope = proposal.get("envelope")
        _wire(isinstance(envelope, str) and 0 < len(envelope) <= 163840
              and re.fullmatch(r"(?:[0-9a-f]{2})+", envelope), "signed opening envelope")
        self.audit_openings.stage(head_hash, request, prefix, (action, slot, attempt), envelope)
        return {"schema": "PGN_LIGHT_OPENING_STAGED_V1", **result}

    def _prepare_audit_commit(self, payload):
        return self._audit_commit(payload, "kind")

    def submit_audit_commit(self, payload):
        if type(payload) is not dict:
            raise InvalidScope("Expected a signed audit commitment scope")
        return self._audit_commit(payload, "signature")

    def _audit_commit(self, payload, mode_field):
        required = {mode_field, "actor", "head_hash", "request_id", "slot", "attempt", "commitment"}
        if payload.keys() != required:
            raise InvalidScope("Expected an exact audit commitment scope")
        actor, request_id = payload["actor"], payload["request_id"]
        head_hash, commitment = payload["head_hash"], payload["commitment"]
        slot, attempt = payload["slot"], payload["attempt"]
        if (not isinstance(actor, str) or ADDRESS.fullmatch(actor) is None
                or not all(_hash(x) for x in (request_id, head_hash, commitment))
                or not _uint(slot, 2) or not _uint(attempt, 1 << 32)):
            raise InvalidScope("Canonical audit identity, head and commitment required")

        signed = mode_field == "signature"
        args = ["commit", actor, request_id, slot, attempt, commitment]
        if signed:
            _validate_signature(payload["signature"])
            if self.audit_commit_stager is None:
                raise CoreObservationError("Audit commitment staging is unavailable")
            args.append(payload["signature"])
        head = self._ready_head(head_hash, "audit commit")
        script = self._actor_script(actor)
        try:
            proposal = self._call("getpgnauditevent", args)
        except CoreObservationError:
            if self._head() != head:
                raise HeadChanged("Core moved during audit commit") from None
            raise
        if self._head() != head:
            raise HeadChanged("Core moved during audit commit")

        keys = {
            "accepted", "genesis", "parent", "actor", "proposal_context_version",
            "preceding_event_count", "available", "request_id", "slot", "attempt", "challenge",
        }
        if signed:
            keys.add("envelope")
        _wire(type(proposal) is dict and proposal.keys() == keys, "audit commitment proposal")
        _wire(proposal["accepted"] is False and proposal["available"] is True
              and proposal["genesis"] == self.genesis and proposal["parent"] == head_hash
              and _uint(proposal["proposal_context_version"], 2) and proposal["proposal_context_version"] == 1
              and _uint(proposal["preceding_event_count"], 1), "audit commitment anchor")
        _wire(proposal["actor"] == script and proposal["request_id"] == request_id
              and _uint(proposal["slot"], 2) and proposal["slot"] == slot
              and _uint(proposal["attempt"], 1 << 32) and proposal["attempt"] == attempt,
              "audit commitment identity")
        challenge = proposal["challenge"]
        _wire(isinstance(challenge, str) and 0 < len(challenge) <= 4096 and challenge.isascii(),
              "audit commitment challenge")
        if signed:
            envelope = proposal["envelope"]
            _wire(isinstance(envelope, str) and ENVELOPE.fullmatch(envelope), "signed audit envelope")
            self.audit_commit_stager(head_hash, (request_id, slot, attempt), envelope)
            return {"schema": "PGN_LIGHT_AUDIT_COMMIT_STAGED_V1", **head, "request_id": request_id,
                    "slot": slot, "attempt": attempt, "commitment": commitment}
        return {"schema": "PGN_LIGHT_PREPARE_V1", "kind": "audit_commit", **head, "proposal": proposal}
