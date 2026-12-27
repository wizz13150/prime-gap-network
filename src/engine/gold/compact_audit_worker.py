"""Schedule compact Gold audits on the same owned engine as the next ticket."""

from collections import OrderedDict, deque
from contextlib import closing, nullcontext
from dataclasses import dataclass, replace
from fractions import Fraction
from hashlib import sha256
from heapq import nsmallest
from itertools import chain
import json
from os import name as os_name, scandir
from random import uniform
import re
from secrets import token_hex
import sqlite3
from subprocess import SubprocessError
from threading import Event, Lock, Thread
from time import monotonic, sleep, time

from compact_report_files import compact_report_path, read_state
from compact_audit_dialogue import AUDIT_SLOTS_PER_TICKET, MAX_PENDING_REPORTS, audit_draw_key, dialogue_challenge, job_id
from early_gold_count_proof import EarlyGoldCountProof
from gold_audit_proof import (CountCommitment, EarlyGoldAudit, GoldAudit, GoldReport, MAX_GOLD_SCRIPT_BYTES,
                              receipt_batch, rosette_batch, rosette_claim)
from horizon_gold_proof import build, canonical_hex
from light_work_client import (LightWorkClient, WorkAuditAnswerRefused, WorkAuditPoolUnavailable,
                               WorkConfirmedForAnotherMiner, WorkConfirmedOtherReport, WorkConfirmedReportMismatch,
                               WorkConnectionError, WorkOtherReportIncluded,
                               WorkAuditOfferRejected, WorkPlanInactive, WorkReceiptRejected,
                               WorkRoundAlreadyAudited, WorkServiceUnavailable)
from merit_policy import minimum_gap_ratio
from native_audit_partitions import native_audit_counts, prepare_native_audit
from open_gold_audits import OpenGoldAuditOpening, place_from_wire
from gold_chain_rules import rules_for
from pgn_session import atomic_bytes
from report_commitment import canonical_bytes, hash_text
from self_reservations import AHEAD_WORKERS, SelfReservation, workers_active
from ticket_intent import _script


def error_detail(error):
    """What went wrong, short and free of secrets: the error kind, the route and HTTP status of a refused
    exchange, and the first words of the message (a fixed text or a server error code)."""
    if isinstance(error, OSError):
        # str() of an OSError carries the file path, and with it the Windows user name.
        text = " ".join(part for part in (str(error.errno or ""), error.strerror or "") if part)
    else:
        text = str(error)
    detail = {"error": type(error).__name__, "text": " ".join(text.split())[:240]}
    observation = getattr(error, "observation", None)
    if isinstance(observation, dict):
        detail.update({key: observation[key] for key in ("route", "http_status") if key in observation})
    return detail


# A report whose request the chain settled for another miner is set aside from the active
# folder once that confirmation is this many blocks deep. Until then it is only rechecked
# once per new block, in case a reorganization drops the other confirmation.
SUPERSEDED_ARCHIVE_DEPTH = 6
_ARCHIVE_NAME = re.compile(r"[0-9a-f]{64}\.json\.(?:settled(?:-[0-9a-f]{16})?|(?:expired|superseded)-[0-9a-f]{64})")
_ROSETTE_NAME = re.compile(r"[0-9a-f]{64}\.json\.rosettes(?:-[0-9a-f]{16}|-(?:expired|superseded)-[0-9a-f]{64})?")
_BLOCK_HASH = re.compile(r"[0-9a-f]{64}")
_LATE_ARCHIVES = (".expired-", ".superseded-")
# Issuer-free chains audit a Gold in the open (relay_open_audits): if the block that settled its audit leaves the
# chain, its miner opens the audit again, from this record and the full calculation of its ticket folder. Both are
# kept until the settlement is this deep. Below relay_open_audits.SETTLE_DEPTH (16), so this path always clears
# the record (and offers its rosettes) before the node names the request settled for good.
OPEN_SETTLED_KEEP_DEPTH = 12
# The published node's MAX_MINER_REPORTS limits a single signed work request, not the whole round.
OPEN_REPORTS_PER_REQUEST = 8
# Two signed slots per draw. The reuse limit concerns delivered slots only.
# Pending signatures must survive disconnection, queue pressure and restart.
OPEN_ANSWER_SLOTS = 2 * 4096
# Only local failures spend this budget. A lost connection is not an attempt.
ROSETTE_ATTEMPTS = 6
REPORT_ROSETTES_SECONDS = 2.0  # all the proofs that leave with a report, a few hundredths of a second each
ROSETTES_AGAIN_SECONDS = 3600
ROSETTE_REFUSAL = "Gold accepted · node declined rosette claims at its current head"
GOLD_FLOOR = 55, 2  # 27.5: Core never goes below (TestnetGoldFloorQ16, native_elapsed_retarget.h)
# After this many disagreeing looks in a row, a new block no longer cuts the wait short.
CONFIRMATION_PATIENT_ATTEMPTS = 10
SETTLED_ELSEWHERE = "Gold ticket settled for its next holder. Local report set aside."
OTHER_REPORT = "Gold ticket settled with another report of this miner. Local copy set aside."
# A confirmation that fails the local checks is retried after 2 s, then twice as late at each
# failure on the same head, up to this bound. A new head is always checked at once.
CONFIRMATION_RETRY_LIMIT = 300.0
# An audit answer its relay did not take is tried again about 2 s later, then twice as late at
# each failure, up to one minute, each wait shortened by up to a quarter at random so that
# retained answers do not all retry together. A new lease is a new file and starts at 2 s.
ANSWER_RETRY_FIRST = 2.0
ANSWER_RETRY_LIMIT = 60.0
ANSWER_WAITING = "Gold audit answer retained. Waiting to retry delivery."
ANSWER_EXPIRED = "Gold audit answer expired before delivery. Answer set aside."
ANSWER_REFUSED = "Gold audit answer no longer taken by its relay. Answer set aside."


# A failed audit offer waits before the next try: 5 s, doubling, at most 10 minutes (7 December:
# the same refused offer was sent every 5 s). An "invalid scope" refusal is final for its offer.
OFFER_RETRY_FIRST_SECONDS = 5.0
OFFER_RETRY_CEILING_SECONDS = 600.0
OFFER_REFUSED = "Audit offer refused by its issuer at this block. It is not sent again before the next block."
# A refused offer of a retained report is judged once, from what the miner already holds, and the
# outcome is written into its compact-audits state (the file is never removed for it):
# - "settled": the chain confirms this very report for this miner; it is never offered again.
# - "hour": an early report (not in a block) whose ticket hour E passed; never offered again.
# - "anchor": only this anchor (report block, seed block) is closed; the offer is rebuilt on the
#   anchor the current head gives (a report block's canonical seed, or a renewed early challenge).
OFFER_SETTLED = "Audit offer refused: its Gold is already settled on the chain. It is not offered again."
OFFER_HOUR_OVER = "Audit offer refused after the hour of its ticket. It is not offered again; the report stays on the disk."
OFFER_REANCHORED = "Audit offer refused at its anchor. The next block rebuilds it on the anchor of its head."
OFFER_CHALLENGE_FIXED = ("Audit offer refused at the anchor of its early challenge. It is not offered again "
                         "unless its issuer renews the challenge; the report stays on the disk.")
OFFER_FINAL_OUTCOMES = ("settled", "hour")


def calculate_audit_slot(audit, work, slot, actor, salts, run_jobs, sign, *, observe=None, expires_at=None):
    """One audit slot: the sampled centiles of `work` on the native engine (run_jobs), then actor's signature.

    Every audit answer goes through here: the miner's own slots, leased audits, and the answers
    of a drawn auditor on an issuer-free chain. Returns (counts, signature)."""
    start,end = int(work["start"]),int(work["end"])
    ranges = [dict(index=index,start=str(start+(end-start)*index//100),end=str(start+(end-start)*(index+1)//100))
              for index in audit.partitions[slot]]
    assignment = dict(request_id=audit.report.request,ticket_id=work["ticket"],range=str(audit.report.range_number),
                      slot=slot,attempt=0,ranges=ranges,audit_seed=audit.seed_material,
                      target_numerator=work["target_numerator"],target_denominator=work["target_denominator"])
    if expires_at is not None:
        assignment["expires_at"] = expires_at
    _,jobs = prepare_native_audit(assignment, centiles=audit.centiles)
    # Display context only. Keep the native jobs, sampled partitions and signatures byte-identical.
    with observe(dict(assignment, audit_beacon=audit.seed_block,
                      audit_subject=work.get("display_audit_subject", audit.report.request)), jobs) if observe else nullcontext():
        counts = native_audit_counts(jobs,run_jobs(jobs),centiles=audit.centiles)
    return counts, sign(audit.answer_challenge(slot,actor,tuple(map(str,counts)),salts))


def answer_placed_report(rules, placed, tip_height, draw, curve, actor, slot, compute_centile, sign):
    """A2 from the local block and draw. No call to the original miner."""
    from autonomous_audits import AuditJob
    job = AuditJob.from_draw(rules, placed, tip_height, draw)
    return job.answer(curve, actor, slot, sign, compute=compute_centile)


def answer_open_audit(audit, work, actor, run_jobs, sign, *, observe=None):
    """A drawn auditor's two answers to an issuer-free Gold audit (open_gold_audits): both slots, so the
    receipt needs only one other drawn author. work is read from the auditor's own Core
    (getpgngoldauditdraw), never from the miner."""
    return _open_slots(audit, work, actor, lambda slot: calculate_audit_slot(
        audit, work, slot, actor, None, run_jobs, sign, observe=observe))


def _open_slots(audit, work, actor, answer):
    # work["solo"] comes from the auditor's own Core draw (a bootstrap draw from the solo height on).
    if actor == audit.report.owner and work.get("solo") is not True:
        raise ValueError("The miner never audits its own Gold")
    answers = []
    for slot in range(2):
        counts, signature = answer(slot)
        answers.append(dict(slot=slot, actor=actor, counts=[int(count) for count in counts], signature=signature))
    return answers


def audit_place(audit):
    """The report and the slot an autonomous audit answers, whatever its draw: a redrawn audit is the same one."""
    report = audit.job.draw.report
    return report.request, report.identity, audit.slot


@dataclass(frozen=True)
class RemoteCompactAudit:
    audit: GoldAudit | EarlyGoldAudit
    identity: str
    lease: str
    expires_at: int
    slot: int
    salts: list | None
    work: dict
    gateway: tuple[str, int, str]


@dataclass(frozen=True)
class OpenAuditJob:
    """A drawn audit of an issuer-free Gold, handed by this miner's full node (POST /v1/open-audit-work)."""
    opening: OpenGoldAuditOpening
    work: dict
    expires_at: int | None = None


@dataclass(frozen=True)
class LocalCompactAudit:
    report: tuple
    slot: int
    expires_at: int | None = None
    lease_scope: tuple | None = None


# A node reads a new block in 3 to 6 s (ALEX, 21 Dec 2026). Past this, its "not read yet" counts as "nothing":
# a node that stays behind never holds the card longer.
NODE_READING_WAIT_SECONDS = 8.0
NODE_READING_RETRY_SECONDS = 0.5


class AuditLookupRequest:
    """One request, from the ticket loop, that the relays be asked for audits now.

    `finished` is set when a relay lookup that ends after `asked_at` has found no audit.
    A lookup that finds audits ends `prepare_audits` instead: the caller sees its future complete.
    """

    def __init__(self, asked_at):
        self.asked_at = asked_at
        self.finished = Event()


class RosetteClaimsDeclined(ValueError):
    """The node declined at least one claim on the observed branch."""


class CompactAuditHandoff:
    def __init__(self, cycle, run_jobs, verify, status, observe=None, *, auditors=(), rosette_builder=None,
                 worker_device="", detailed_status=False, autonomous=None):
        self.autonomous = autonomous
        self.cycle, self.client = cycle, cycle.client
        self.run_jobs, self.verify, self.status, self.observe = run_jobs, verify, status, observe
        # detailed_status: the status callable takes a detail= keyword (the desktop worker's JSON line).
        self._detailed_status = detailed_status
        if auditors and (len(auditors) != 2 or len(set(auditors)) != 2):
            raise ValueError("Expected two distinct appointed Gold auditors")
        for auditor in auditors:
            _script(auditor)
        self.auditors = tuple(auditors)
        self.rosette_builder = rosette_builder
        self._worker_device = worker_device
        self._worker_id = None
        self._files = cycle._report_state_lock
        self._archive_scan = None
        self._archive_pending = None
        self._archive_retry = (None, 0.0)
        self._archive_lock = Lock()
        self._last_archive_request = None
        self._cold_after = ""  # filename, including the exact version of a repeated request
        self._reply_in_flight = set()
        self._announced = {}
        self._settled_conflicts = (None, set())
        self._confirmation_retries = OrderedDict()
        self._set_aside_announced = OrderedDict()
        self._answer_retries = {}  # retained answer file -> (failures, monotonic time of the next try)
        self._open_marks = OrderedDict()  # issuer-free Golds: request -> "opened" or "settled" (open_audit_round)
        self._open_asked = OrderedDict()  # issuer-free Golds: request -> monotonic time last on the first page
        self._open_after = ["", ""]  # last first-page request per queue (waiting, opened)
        self._open_resume = None  # last saved waiting cursor, not a settlement or an offer
        self._restart_hint = ""
        self._more_active = False
        self._settled_seen = OrderedDict()  # request -> (observed report generation, first head height)
        # Fresh settlements and idle recovery share a queue, one key per exact archive.
        self._rosettes_due = OrderedDict()
        self._rosette_refusals = OrderedDict()
        self._rosettes_early = OrderedDict()  # Golds already queued at their audit, before their settlement
        self._rosettes_unbuilt = set()  # reports whose proofs were not ready in time to leave with them
        self._rosettes_handed = OrderedDict()  # reports whose rosettes were handed over before their audit's block
        self._handover = None                  # the worker that empties the handover queue
        self._handover_idle = True
        self._handovers = deque()              # (key, path, state, report, transport failures)
        self._rosette_after = ""
        self._rosette_waits = {}  # proof file: the time from which a refused one may be offered again
        self._rosette_scan = self._pending_rosettes(restart=True)
        self._rosettes_again = monotonic() + ROSETTES_AGAIN_SECONDS
        self._tickets_taken = False  # the chain takes the rosettes of a ticket without a Gold (ticket_rosettes_from)
        self._tickets_scanned, self._catch_up_at = False, 0.0  # _catch_up_tickets; None once nothing is left
        self._ticket_scan = self._tickets_without_gold()
        self._rosette_lock = Lock()
        self._round_reached = False
        self._served_local_slots = deque(maxlen=2 * MAX_PENDING_REPORTS)
        # Requests from the ticket loop for a relay lookup now (request_lookup).
        self._lookup_lock = Lock()
        self._lookup_wake = Event()
        self._head_new = False  # set by _head_moved: the next back-off starts again from 1 s
        self._lookup_waiting = []
        self._lookup_asked_at = None
        # A pushed head can refresh a report without authorizing another take.
        self._take_audits, self._left_audits = AUDIT_SLOTS_PER_TICKET, False
        self._node_reading = False  # the node of the last round had not read the new block yet
        self.card_searching = False  # set by the ticket loop while its card searches a ticket: any look may take
        # Audits this card holds and has not computed: the node offers them again to their holder.
        self._in_hand = frozenset()  # those of the lookup before the search still held, while look_during_search runs
        self._extra_in_hand = set()  # those of look_during_search, until extra_done
        self.ticket_ending = False  # set by the ticket loop some seconds before its search ends (look_again)
        self._given_back = set()  # audits of this ticket left to the cards free before this one (gave_back)
        self._lookup_withdrawn = self._taking = False
        self._held_rebind = None
        self.rebind_wake = Event()
        self._rebinding = Lock()
        watchers = getattr(self.client, "head_watchers", None)
        if isinstance(watchers, list):
            watchers.append(self._head_moved)

    def request_lookup(self, *, min_interval=0.0):
        """Ask the background relay lookup (prepare_audits) to look again now, out of its back-off.

        Returns an AuditLookupRequest, or None when the previous request is less than
        `min_interval` seconds old, so that a waiting loop does not ask the relays continuously.
        Thread-safe: the ticket loop calls it from its own thread and from the progress thread.
        """
        with self._lookup_lock:
            now = monotonic()
            if self._lookup_asked_at is not None and now - self._lookup_asked_at < min_interval:
                return None
            self._lookup_asked_at, self._lookup_withdrawn = now, False
            request = AuditLookupRequest(now)
            self._lookup_waiting.append(request)
            self._lookup_wake.set()
            return request

    def withdraw_lookup(self):
        """The ticket loop goes on without waiting any more: no audit is taken until it asks again. Bench
        zero-doublon44 (20 Dec 2026): a request left open took three audits as a ticket began. They stayed closed to
        every other miner, were computed elsewhere, then refused to this one a whole ticket later.
        False: a take is already being signed. The loop waits for it and computes it first."""
        with self._lookup_lock:
            self._lookup_waiting, self._lookup_withdrawn = [], True
            return not self._taking

    def _may_take(self):
        return bool(self._take_audits) and not self._lookup_withdrawn

    def _begin_take(self):
        """One decision with withdraw_lookup: either this take comes back to the loop, or it is never signed."""
        with self._lookup_lock:
            if not self._may_take():
                return False
            self._taking = True
            return True

    def _head_moved(self, head):
        """A new head may carry this miner's audits: the lookup looks now, without asking for an audit to take
        (Astra, 20 Dec 2026: request_lookup would allow a take ahead of the ticket loop)."""
        self._head_new = True  # the back-off starts again from 1 s: the block's openings follow within seconds
        with self._lookup_lock:
            if self.autonomous is not None:
                self._held_rebind = (head,)  # a fresh turn even if a reorg returns to the same head
                self.rebind_wake.set()
        self._lookup_wake.set()

    def _lookup_found_nothing(self, asked):
        """Answers the requests this pass began with. A later one waits for the next pass, which begins at once."""
        with self._lookup_lock:
            self._lookup_waiting = [request for request in self._lookup_waiting if request not in asked]
            self._taking = False
        for request in asked:
            request.finished.set()

    def _sleep_until_requested(self, seconds, cancelled):
        """Back off between two empty lookups; a request_lookup ends the wait at once."""
        while seconds > 0 and not cancelled():
            interval = min(0.25, seconds)
            if self._lookup_wake.wait(interval):
                self._lookup_wake.clear()
                return
            seconds -= interval

    def _active(self):
        warned = False
        for path in sorted((self.cycle.outbox.root / "compact-audits").glob("*.json")):
            try:
                state = read_state(path)
                if (state["genesis"],state["owner"]) != (self.client.genesis,self.cycle.script):
                    raise ValueError("Active compact audit belongs to another miner")
                report = GoldReport(state["genesis"],state["request"],state["range"],state["round"],state["owner"],
                                    state["count_root"],state["scientific_root"],state.get("assigned_ticket"))
                if path != compact_report_path(self.cycle.outbox.root,report.request):
                    raise ValueError("Active compact audit has a different request path")
            except FileNotFoundError:
                continue
            except (KeyError, OSError, TypeError, ValueError, RecursionError) as error:
                if not rules_for(self.client.genesis).open_audits:
                    raise
                # One unreadable active report must not hide the rest of the queue.
                # Preserve the original and retry it at the next scan.
                if not warned:
                    self._attention("Open Gold audit needs attention", error)
                    warned = True
                continue
            yield path,state,report

    def _inspect(self, head, *, rebind, cancelled=None, deferred_unstaged=None):
        observed_head, settled_conflicts = self._settled_conflicts
        if observed_head != head:
            settled_conflicts = set()
            self._settled_conflicts = (head, settled_conflicts)
        for path,state,report in self._active():
            if cancelled is not None and cancelled():
                return
            if not state.get("staged_parent") or report.request in settled_conflicts:
                continue
            with self._files:
                retry = self._confirmation_retries.get(report.request)
            if (retry is not None and (retry[0] == head or retry[1] >= CONFIRMATION_PATIENT_ATTEMPTS)
                    and monotonic() < retry[2]):
                continue
            pledge = state.get("early_pledge")
            try:
                early_anchor = pledge["anchor"] if pledge else None
                gateway = None
                if pledge is not None and state.get("early_receipt_head") == head:
                    observation, gateway = self.client.observe_compact_report(
                        head, report, early_anchor=early_anchor, include_gateway=True)
                else:
                    observation = self.client.observe_compact_report(head, report, early_anchor=early_anchor)
            except WorkOtherReportIncluded:
                # Another generation is included. Keep this report for a reorganization.
                self._record_payment(path, state, None, cancelled)
                continue
            except WorkServiceUnavailable:
                raise
            except WorkConnectionError as observation_error:
                if cancelled is not None and cancelled():
                    return
                if isinstance(observation_error, WorkConfirmedOtherReport):
                    # The chain kept another report of this miner for this request: look again at
                    # the next block only (a reorg), then set the copy aside once deep enough.
                    state = self._record_payment(path, state, None, cancelled)
                    if state is None:
                        continue
                    settled_conflicts.add(report.request)
                    self._set_aside(path, state, report, observation_error, message=OTHER_REPORT)
                    continue
                try:
                    confirmed = self.client.settled_compact_report(head, report.request, report.owner)
                except WorkConfirmedForAnotherMiner as elsewhere:
                    if cancelled is not None and cancelled():
                        return
                    # The hour of this ticket passed and its next holder finished the same
                    # request. Look again at the next block only, then set the copy aside.
                    state = self._record_payment(path, state, None, cancelled)
                    if state is None:
                        continue
                    settled_conflicts.add(report.request)
                    self._set_aside(path, state, report, elsewhere)
                    continue
                except WorkConfirmedReportMismatch:
                    if cancelled is not None and cancelled():
                        return
                    self._defer_confirmation(report.request, head)
                    continue
                if cancelled is not None and cancelled():
                    return
                if confirmed is None:
                    if not isinstance(observation_error, WorkConfirmedReportMismatch):
                        raise
                    self._defer_confirmation(report.request, head)
                else:
                    # Preserve a superseded local report and recheck after a reorg.
                    settled_conflicts.add(report.request)
                continue
            # The reply can outlive its head, even across a return to the same hash.
            if cancelled is not None and cancelled():
                return
            if retry is not None:
                with self._files:
                    self._confirmation_retries.pop(report.request, None)
            if observation.get("confirmed_report") is None and "settlement" not in (observation.get("inclusion") or {}):
                state = self._record_payment(path, state, None, cancelled, reopening=True)
                if state is None:
                    continue
                if pledge is not None:
                    opening = state["early_opening"]
                    if (gateway is not None and "early_receipt" in observation and observation["early_receipt"] != {
                            "anchor": opening["anchor"], "report": opening["report"]}
                            and state.get("early_receipt_head") == head
                            and state.get("early_receipt_gateway") == list(gateway)):
                        state = self._clear_missing_early_receipt(path, state)
                    planned = path, state, report, opening
                    if (deferred_unstaged is not None
                            and observation.get("staged_here") is False
                            and observation.get("inclusion") is None
                            and observation.get("early_receipt") is None
                            and state.get("open_audit_offer") is not None):
                        # A parent-specific miss can still have a valid lease
                        # from an ancestor. Try that offer after visible work.
                        deferred_unstaged.append(planned)
                    else:
                        yield planned
                    continue
            inclusion = observation.get("inclusion")
            if inclusion is None and observation.get("confirmed_report") is None and rebind:
                ready = self._ready(path,None,report)
                if ready is not None:
                    try:
                        if cancelled is not None and cancelled():
                            return
                        # The backup Core verifies the receipt against its own chain.
                        self._share(head,report.request,ready)
                    except WorkReceiptRejected:
                        pass
                    else:
                        continue
                elif not self.auditors:
                    saved = self._retained_inclusion(path,report)
                    if saved is not None and self._refused_scope(state) == list(self._scope(saved["inclusion"])):
                        # Its issuer refused this anchor: stage the report again on this head instead.
                        saved = None
                    if saved is not None:
                        if saved["head"] == head:
                            inclusion = saved["inclusion"]
                        elif observation.get("audit_anchor_recovery") is True:
                            try:
                                observation = self.client.observe_compact_report(head, report, retained=saved["inclusion"])
                            except WorkOtherReportIncluded:
                                continue
                            inclusion = observation.get("inclusion")
            if cancelled is not None and cancelled():
                return
            observed_inclusion = observation.get("inclusion")
            settled = observation.get("confirmed_report") is not None or "settlement" in (observed_inclusion or {})
            if settled:
                payment, keep = self._settlement_retention(state, observation, observed_inclusion)
                if keep:
                    if payment is not None:
                        self._record_payment(path, state, payment, cancelled)
                    continue  # its audit can reopen if the paying block leaves the chain
            if inclusion is None and not settled:
                if rebind and (state["staged_parent"] != head or observation.get("staged_here") is False):
                    # Suppress only this duplicate rebind. Keep the report, its opening and all recovery paths.
                    if observation.get("unbound_ticket") == dict(owner=report.owner,
                            report_root=report.identity[::-1].hex(), details_root=report.scientific_root):
                        continue
                    # The gateway may have archived this reservation while its miner
                    # still holds the report. E governs only a fresh staging attempt, never
                    # the inclusion/receipt checks above or an audit after a reorganisation.
                    rules = rules_for(report.chain)
                    reserved = rules.self_reservation and rules.report_audits_from and report.assigned_ticket is not None
                    if reserved:
                        try:
                            lease = SelfReservation.from_lease(report.chain, report.request, report.range_number,
                                                               report.owner, report.assigned_ticket)
                        except ValueError as error:
                            self._attention("Retained reservation needs attention", error)
                            continue
                        # Both audits done, it waits for its block without an hour, signed again on each new head.
                        if lease.deadline <= time() and observation.get("audited") is not True:
                            continue
                    if cancelled is not None and cancelled():
                        return
                    signature = self.cycle.sign(report.challenge(head))
                    if cancelled is not None and cancelled():
                        return
                    try:
                        extras = {"deposit": state["deposit"]} if state.get("deposit") else {}
                        try:  # a node that does not hold this report has not seen its near misses either
                            near = self._ready_rosettes(path, report) if observation.get("staged_here") is False else None
                        except (OSError, ValueError):
                            near = None
                        if near:
                            extras["rosettes"] = near
                        self.client.stage_compact_report(state["anchor"], head, report, signature, **extras)
                    except (WorkPlanInactive, WorkRoundAlreadyAudited):
                        # A spare can see a closed range before its settlement.
                        # Keep it for a reorg without vetoing another winner.
                        continue
                    except WorkConnectionError as error:
                        if cancelled is not None and cancelled():
                            return
                        # E can pass in flight. A refusal to re-stage this retained
                        # report must not veto an unrelated winner. Retry next scan.
                        response = error.observation or {}
                        if (not reserved or response.get("route") != "/v1/planned-report"
                                or response.get("http_status") not in (400, 503)):
                            raise
                        if response["http_status"] == 503:
                            # Leave this turn pending without displacing a newer block.
                            with self._lookup_lock:
                                if self._taking and self._held_rebind == (head,):
                                    self._held_rebind = (head,)
                        self._attention("Retained report not re-staged. Will recheck inclusion.", error)
                        continue
                    # The request path can be reused by a new lease while the
                    # acknowledgement is in flight. Never restore an old snapshot.
                    with self._files:
                        if cancelled is not None and cancelled():
                            return
                        if path.is_file() and read_state(path) == state and state["staged_parent"] != head:
                            state["staged_parent"] = head
                            atomic_bytes(path, canonical_bytes(state) + b"\n")
                continue
            if settled:
                if rules_for(self.client.genesis).open_audits:
                    # The settlement poll can win the race with open_audit_round.
                    # Neither path waits for the proof builder or the gateway.
                    self._set_settled_aside(path, state, report, cancelled=cancelled)
                    continue
                detailed = self.cycle.outbox.root / "tickets" / hash_text(state["ticket"]) / "network-report.json"
                if self.rosette_builder is not None:
                    key = self._rosette_key(path, report)
                    deferred = self._rosette_refusal_waiting(key)
                    if not deferred:
                        try:
                            self._offer_rosettes(path, state, report, head, detailed)
                        except RosetteClaimsDeclined:
                            self._defer_rosette_refusal(key)
                            deferred = True
                        except (ArithmeticError, KeyError, OSError, RuntimeError, TypeError, ValueError, SubprocessError):
                            self.status("Gold accepted · rosette publication will retry")
                            deferred = True
                    if deferred:
                        if payment is not None:
                            self._record_payment(path, state, payment, cancelled)
                        continue
                with self._files:
                    if cancelled is not None and cancelled():
                        return
                    if self.rosette_builder is not None:
                        self._rosette_refusals.pop(key, None)
                    detailed.unlink(missing_ok=True)
                    self._retire_files(path, report.request)
                continue
            if state.get("deposit"):
                continue  # block-backed audit, never issue a legacy opening
            if "seed" in inclusion:
                if rebind and not self.auditors:
                    current = dict(head=head,inclusion=inclusion)
                    if self._retained_inclusion(path,report) != current:
                        with self._files:
                            if path.is_file() and read_state(path) == state:
                                atomic_bytes(path.with_suffix(".inclusion"),canonical_bytes(current)+b"\n")
                yield path,state,report,inclusion

    @staticmethod
    def _retained_inclusion(path,report):
        try:
            saved = read_state(path.with_suffix(".inclusion"))
            inclusion = saved["inclusion"]
            if (type(inclusion) is not dict or inclusion.get("owner") != report.owner
                    or inclusion.get("count_root") != report.count_root
                    or inclusion.get("scientific_root") != report.scientific_root
                    or inclusion.get("range") != str(report.range_number) or inclusion.get("round") != report.round_index):
                return None
            for anchor in (saved["head"],inclusion["block"],inclusion["parent"],inclusion["anchor"],
                           inclusion["seed"]["block"],inclusion["seed"]["material"]):
                hash_text(anchor)
            LightWorkClient._verify_compact_report_path(report,inclusion)
        except (FileNotFoundError,KeyError,TypeError,ValueError,WorkConnectionError):
            return None
        return saved

    @staticmethod
    def _rosette_path(path):
        # Preserve .json.rosettes from older miners, including the version
        # suffix when another blind for the same request was set aside.
        if path.suffix.startswith(".settled"):
            return path.with_suffix(path.suffix.replace(".settled", ".rosettes"))
        if path.suffix.startswith(_LATE_ARCHIVES):
            return path.with_suffix(".rosettes-" + path.suffix[1:])
        return path.with_suffix(".rosettes")

    def _offered_early(self, path):
        # On these chains an active record only comes here from _early_rosettes.
        return path.suffix == ".json" and rules_for(self.client.genesis).open_audits

    @staticmethod
    def _rosette_key(path, report):
        return report.request + path.suffix.removeprefix(".settled")

    def _late_ack(self, path, state):
        """Where an archive that stays notes its offer done. None: its proof file alone tells what is left to offer."""
        if not path.suffix.startswith(_LATE_ARCHIVES + ((".settled",) if self._tickets_taken else ())):
            return None
        # Two archives can share a request, but have different blinding factors. Until 23 Dec 2026 the mark was named
        # "done", and a node could still drop what it had answered for: those are offered once more.
        return path.with_suffix(".rosettes-kept-" + sha256(canonical_bytes(state)).hexdigest())

    def _early_rosettes(self, path, state, report):
        """Queue the rosettes of a Gold as soon as a block carries its audit: Core takes them from then on.
        Its settlement waits for SETTLE_DEPTH blocks, counted again from zero at each restart of the node, so the
        ranking of a young chain stayed at 0 (17 Dec 2026). The active record does not move, and the settlement
        offers the same proof once more."""
        key = report.request, state.get("report_root")
        if self.rosette_builder is None or path.suffix != ".json":
            return
        with self._files:
            if key in self._rosettes_early:
                return
            self._rosettes_early[key] = None
            while len(self._rosettes_early) > 4096:
                self._rosettes_early.popitem(last=False)
            self._rosettes_due.setdefault(self._rosette_key(path, report), [path, state, report, 0])

    def _handover_rosettes(self, path, state, report, head):
        """Queue the rosettes of a report not audited yet, to hand them over beside the audits: a node that keeps early
        claims (compact_gold_rosettes._too_early) pays them without another look of the owner. One queue, one worker
        that empties it (Astra, 20 Dec 2026: a thread per report quit when another held the lock, and a transport
        failure left its mark set). Never an attempt: a refusal leaves the proof file to the ordinary offer at the
        audit, which does not build it again; three transport failures in a row give the next look its turn."""
        key = report.request, state.get("report_root")
        if self.rosette_builder is None or path.suffix != ".json" or not self._offered_early(path):
            return
        with self._files:
            if key in self._rosettes_handed or key in self._rosettes_early:
                return
            if any(next(path.parent.glob(path.name + late + "*"), None) is not None for late in _LATE_ARCHIVES):
                return  # a report issued again: its late archive offers the same proof (_late_rosettes), once
            self._rosettes_handed[key] = None
            while len(self._rosettes_handed) > 4096:
                self._rosettes_handed.popitem(last=False)
            self._handovers.append((key, path, state, report, 0))
            if not self._handover_idle and self._handover.is_alive():
                return  # the worker takes it in turn
            try:
                self._handover = Thread(target=self._hand_over, daemon=True, name="rosette-handover")
                self._handover.start()
                self._handover_idle = False
            except RuntimeError:
                self._handovers.clear()
                self._rosettes_handed.pop(key, None)

    def _hand_over(self):
        while True:
            with self._files:
                if not self._handovers:
                    # The thread is still alive as it returns, but it can no longer take another report.
                    self._handover_idle = True
                    return
                key, path, state, report, failures = self._handovers.popleft()
            with self._rosette_lock:  # an ordinary offer finishes first; it skips its turn while this one runs
                try:
                    detailed = self.cycle.outbox.root / "tickets" / hash_text(state["ticket"]) / "network-report.json"
                    self._offer_rosettes(path, state, report, self.cycle._ready_head(), detailed, handover=True)
                    failures = None
                except (WorkConnectionError, WorkServiceUnavailable, SubprocessError):
                    # The node or its gateway is unreachable, or the proof builder was stopped or failed: tried again.
                    # Bench zero-doublon56 (WIZZ, 21 Dec 2026): the engine of node A killed at 04:20:29 took its
                    # builder with it; left to the offer at the audit, the rosettes of plage 71 waited for the card to
                    # come back (04:22:28) and three Golds left without them (rosettes_manquantes).
                    failures += 1
                except (ArithmeticError, KeyError, OSError, RuntimeError, TypeError, ValueError):
                    failures = None  # offered again at its audit, as before
            if failures is None:
                continue
            if failures < 3:
                sleep(2.0 * failures)
                with self._files:
                    self._handovers.append((key, path, state, report, failures))
            else:
                with self._files:
                    self._rosettes_handed.pop(key, None)  # the next look hands it over again

    def _late_rosettes(self, path, state, report):
        """A reissued or superseded report can settle on a returning branch, and a ticket without a Gold settles
        before the chain takes its rosettes."""
        if self.rosette_builder is None or self._late_ack(path, state) is None:
            return
        with self._files:
            if self._late_ack(path, state).exists() or path.is_symlink() or read_state(path) != state:
                return
            try:
                atomic_bytes(self._rosette_path(path), b"", replace=False)
            except FileExistsError:
                # The restart scan owns existing jobs and their six-attempt counters.
                return
            self._rosettes_due.setdefault(self._rosette_key(path, report), [path, state, report, 0])

    @staticmethod
    def _retained_rosette_script(raw, report):
        """Check the request of every retained entry. The node still verifies the proof at the new tip."""
        from gold_audit_proof import ROSETTE_TAG
        from gold_publication import pushed_payload
        from horizon_gold_publications import Reader

        script = raw.decode("ascii")
        payload = pushed_payload(canonical_hex(script), ROSETTE_TAG)
        reader = Reader(payload)
        combined = payload.startswith(b"PGN/GOLD-ROSETTE-CLAIMS/2\0")
        reader.domain(b"PGN/GOLD-ROSETTE-CLAIMS/2\0" if combined else b"PGN/GOLD-ROSETTE-CLAIMS/1\0")
        # Follow the same entry boundaries as horizon_range_awards.rosette_claims,
        # stopping at the last identity. Never interpret a scientific proof locally.
        for remaining in range(reader.count(), 0, -1):
            if reader.take(32)[::-1].hex() != report.request:
                raise ValueError("Retained rosette belongs to another request")
            if remaining == 1:
                return script
            opens_roots = int.from_bytes(reader.take(4), "little") >> 31
            reader.count()
            reader.take(32 * reader.count())
            reader.field(len(payload))
            reader.field(len(payload))
            if opens_roots:
                reader.take(64)
        raise ValueError("Empty retained rosette batch")

    def _see_ticket_rosettes(self):
        """Whether the next block may carry the rosettes of the tickets without a Gold (ticket_rosettes_from)."""
        rules = rules_for(self.client.genesis)
        if not self._tickets_taken and rules.ticket_rosettes_from:
            self._tickets_taken = rules.ticket_rosettes_active((self.client.status().get("head_height") or 0) + 1)
        return self._tickets_taken

    def _tickets_without_gold(self):
        """At activation, offer retained proofs and rebuild those discarded by older miners."""
        rules, root = rules_for(self.client.genesis), self.cycle.outbox.root
        if not rules.ticket_rosettes_from:
            return
        while not self._see_ticket_rosettes():
            yield
        if not (root / "compact-audits").is_dir():
            self._tickets_scanned = True
            return
        seen = 0
        for page in self._archive_pages(root / "compact-audits", ""):
            for path in (root / "compact-audits" / name for _, name in page):
                if path.suffix.startswith(".settled"):
                    try:
                        archived = self._archived_report(root, path, rosettes=True)
                        if archived is not None and self._won_no_gold(archived[1]):
                            self._late_rosettes(*archived)
                    except (KeyError, OSError, TypeError, ValueError, RecursionError) as error:
                        self._attention("Retained rosette needs attention", error)
                    seen += 1
                    if seen % OPEN_REPORTS_PER_REQUEST == 0:
                        yield  # a few per look (Astra, 20 Dec 2026: one per look lost the first Golds that could pay)
        self._tickets_scanned = True

    def _catch_up_tickets(self, cancelled):
        """Once the chain takes them, offer the rosettes of the tickets already settled or audited without waiting for
        the miner's next look: a ticket lasts minutes, and three blocks can come in one."""
        if (self._catch_up_at is None or monotonic() < self._catch_up_at or self.rosette_builder is None
                or not rules_for(self.client.genesis).ticket_rosettes_from):
            return
        self._catch_up_at = monotonic() + 10.0
        try:
            if not self._see_ticket_rosettes():
                return
            head = self.cycle._ready_head()
            for path, state, report in self._active():
                self._handover_rosettes(path, state, report, head)
        except (KeyError, OSError, TypeError, ValueError, WorkConnectionError, WorkServiceUnavailable):
            return  # the node is unreachable: tried again
        with self._files:
            if self._tickets_scanned and all(due[3] or self._rosette_refusal_waiting(key)
                                             for key, due in self._rosettes_due.items()):
                self._catch_up_at = None
                return
        self._offer_rosettes_aside(cancelled)

    def _won_no_gold(self, state):
        """True only when the sealed report itself shows that this ticket never had a Gold to claim."""
        if state.get("gold_membership_root") is not None:
            return False
        try:
            _, body = self.cycle._retained_report(state["ticket"], state["report_root"])
            numerator, denominator = int(body["target_numerator"]), int(body["target_denominator"])
            return all(int(gap["gap"]) < minimum_gap_ratio(int(gap["lower_prime"]), numerator, denominator)
                       for gap in body["computed"]["best"])
        except (KeyError, OSError, TypeError, ValueError):
            return False

    def _stage_rosettes(self, head, script, state, *, handover=False):
        """Split a refused batch so its other claims can still reach the relay. False: the node took nothing, its
        proof stays to be offered."""
        def accepted(part):
            try:
                self.client.stage_rosette_claims(head, part)
                return True
            except WorkConnectionError as error:
                if (error.observation or {}).get("http_status") != 400:
                    raise  # an outage: the whole batch stays retained
                return False

        if accepted(script):
            return True
        if handover or (rules_for(self.client.genesis).open_audits and not self._tickets_taken
                        and self._won_no_gold(state)):
            return False
        pending, declined = [self._rosette_entries(script)], False
        while pending:
            entries = pending.pop()
            if len(entries) == 1:
                declined = True
                continue
            middle = len(entries) // 2
            for half in (entries[:middle], entries[middle:]):
                if not accepted(rosette_batch(half)):
                    pending.append(half)
        if declined:
            # HTTP 400 also covers branch-dependent failures. Keep the whole proof.
            raise RosetteClaimsDeclined(ROSETTE_REFUSAL)
        return True

    @staticmethod
    def _rosette_entries(script):
        """Each claim of a batch with its key, as rosette_batch takes them."""
        from compact_gold_rosettes import claim_wire_key
        from gold_audit_proof import ROSETTE_TAG
        from gold_publication import pushed_payload
        from horizon_gold_publications import Reader

        payload = pushed_payload(canonical_hex(script), ROSETTE_TAG)
        reader = Reader(payload)
        reader.take(len(b"PGN/GOLD-ROSETTE-CLAIMS/1\0"))  # checked by _retained_rosette_script
        entries = []
        for _ in range(reader.count()):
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

    def _build_rosettes(self, state, report, seconds=None):
        """The proofs of every near miss of one retained report, as the script a node takes; empty without any.
        seconds: the time all of them may take together."""
        until = None if seconds is None else monotonic() + seconds
        # The exact generation may survive under network-report-<root>.json
        # even if a newer ticket has replaced the unversioned report.
        _, body = self.cycle._retained_report(state["ticket"], state["report_root"])
        computed = body["computed"]
        start, end = int(computed["start"]), int(computed["end"])
        numerator, denominator = int(body["target_numerator"]), int(body["target_denominator"])
        # The chain judges them with the target of the block that takes the report, not known yet: every gap that
        # any target may still pay is handed over, and the node keeps those of that block (_below_window). Once the
        # target of the start of the ticket judges them, it is the sealed one: every near miss lies under it.
        lowest = min((numerator, denominator), GOLD_FLOOR, key=lambda target: Fraction(*target))
        work = dict(ticket=state["ticket"], start=str(start), length=str(end-start))
        claims = []
        opened_roots = ((state["rosette_root"], state["gold_membership_root"])
                        if state.get("gold_membership_root") is not None else None)
        for gap in computed["best"]:
            lower = gap["lower_prime"]
            prime, length = int(lower), int(gap["gap"])
            minimum = minimum_gap_ratio(prime,lowest[0]-3*lowest[1],lowest[1])
            gold = minimum_gap_ratio(prime,numerator,denominator)
            if minimum <= length < gold:
                limit = {} if until is None else dict(timeout=until - monotonic())
                if limit and limit["timeout"] <= 0:
                    raise RuntimeError("The proofs of the near misses take too long")
                evidence = build(self.rosette_builder, work, computed, lower, **limit)
                claims.append(rosette_claim(report, dict(evidence, rosette_opened_roots=opened_roots)))
        return rosette_batch(claims) if claims else ""

    def report_rosettes(self, path, state, report):
        """The same script, to leave in the very request that hands the report over: a miner has nothing to send, nor
        to come back for, once its report is accepted (Alex, 24 Dec 2026). Built beside the card. Empty when there is
        nothing to pay, or when the proofs are not ready within REPORT_ROSETTES_SECONDS, tried once: the next ticket
        waits for this report. They then follow it at once, beside the card (report_left)."""
        key = report.request, state.get("report_root")
        if self.rosette_builder is None or key in self._rosettes_unbuilt or not self._offered_early(path):
            return ""
        try:
            script = self._ready_rosettes(path, report)
            if script is None:
                script = self._build_rosettes(state, report, REPORT_ROSETTES_SECONDS)
                atomic_bytes(self._rosette_path(path), script.encode("ascii"))
            return script
        except Exception:  # whatever stops them, the report leaves
            self._rosettes_unbuilt.add(key)
            return ""

    def _ready_rosettes(self, path, report):
        """The proofs already built for this report; None when they are not."""
        prepared = self._rosette_path(path)
        if prepared.is_symlink() or not prepared.is_file():
            return None
        raw = prepared.read_bytes()
        return self._retained_rosette_script(raw, report) if raw else ""

    def report_left(self, path, state, report, *, kept):
        """Its report is accepted. kept: the node keeps its near misses too, nothing is left to send. Else their proofs
        were late, or the node is an older one: they follow at once, in the background, not at the next look of a
        miner that may be switched off by then. The node holds the report by now: nothing here may stop what follows."""
        if kept:
            with self._files:
                self._rosettes_handed[report.request, state.get("report_root")] = None
            return
        try:
            self._handover_rosettes(path, state, report, None)
        except Exception:
            pass  # offered again at its audit, as before

    def _offer_rosettes(self, path, state, report, head, detailed, *, handover=False):
        prepared = self._rosette_path(path)
        if prepared.is_symlink():
            raise ValueError("Unexpected rosette proof link")
        ack = self._late_ack(path, state)
        if ack is not None and ack.exists():
            prepared.unlink(missing_ok=True)
            return
        if not prepared.is_file() or (path.suffix != ".json" and not prepared.stat().st_size):
            if path.suffix == ".json" and not self._offered_early(path) and not detailed.is_file():
                return
            atomic_bytes(prepared, self._build_rosettes(state, report).encode("ascii"))
        with prepared.open("rb") as stream:
            raw = stream.read(2 * MAX_GOLD_SCRIPT_BYTES + 1)
        if len(raw) > 2 * MAX_GOLD_SCRIPT_BYTES:
            raise ValueError("Retained Gold rosette proof exceeds its bound")
        # A rosette proof cannot reopen a ticket after a settlement reorg.
        # Only the legacy settlement path retires the sealed calculation.
        taken = not raw or self._stage_rosettes(head, self._retained_rosette_script(raw, report), state,
                                                handover=handover)
        if ack is not None:
            if not taken:
                raise RosetteClaimsDeclined(ROSETTE_REFUSAL)
            # Keep the original archive for a later draw. A second cold pass
            # must not rebuild this generation after delivery or an empty result.
            atomic_bytes(ack, b"")
        if self._offered_early(path):
            return  # Offered at its audit: the settlement offers this same proof again, without building it.
        prepared.unlink(missing_ok=True)

    def _pending_rosettes(self, *, restart=False):
        """Page the archive queue independently of the open audit draw."""
        folder = self.cycle.outbox.root / "compact-audits"
        try:
            row = read_state(folder / "rosettes.cursor")
            if row["genesis"] == self.client.genesis and row["owner"] == self.cycle.script:
                if _ROSETTE_NAME.fullmatch(row["after"]):
                    self._rosette_after = row["after"]
                if restart:
                    # Each refused proof keeps its own hour across a restart, and never holds the others.
                    now = time()
                    self._rosette_waits = {name: min(until, now + ROSETTES_AGAIN_SECONDS)
                                           for name, until in row.get("refused", {}).items()
                                           if type(until) is int and until > now}
                    if self._rosette_waits:
                        self._rosettes_again = monotonic() + min(self._rosette_waits.values()) - now
        except FileNotFoundError:
            pass
        except (AttributeError, KeyError, OSError, TypeError, ValueError, RecursionError) as error:
            self._attention("Rosette scan will restart at the beginning", error)
        if folder.is_dir():
            for page in self._archive_pages(folder, self._rosette_after, pattern=_ROSETTE_NAME):
                for _, name in page:
                    yield folder / name

    def _save_rosette_turn(self, prepared, *, refused=False):
        # A failed offer must give the next proof a turn even if the worker
        # restarts between every pair of idle passes. Never trust a cursor as a path.
        if not _ROSETTE_NAME.fullmatch(prepared.name) or (self._rosette_after == prepared.name and not refused):
            return  # an active record's proof is not part of this scan
        try:
            row = dict(genesis=self.client.genesis, owner=self.cycle.script, after=prepared.name)
            waits = {name: until for name, until in self._rosette_waits.items()
                     if until > time() and name != prepared.name}
            if refused:
                waits[prepared.name] = int(time()) + ROSETTES_AGAIN_SECONDS
            self._rosette_waits = dict(sorted(waits.items(), key=lambda wait: wait[1])[-4096:])
            if self._rosette_waits:
                # As many as read_state takes back; the older ones are offered once more after a restart.
                row["refused"] = {name: int(until) for name, until in list(self._rosette_waits.items())[-64:]}
            atomic_bytes(prepared.parent / "rosettes.cursor", canonical_bytes(row))
            self._rosette_after = prepared.name
        except (OSError, TypeError, ValueError) as error:
            self._attention("Rosette scan continues in memory", error)

    def _resume_rosette(self):
        prepared = next(self._rosette_scan, None)
        if prepared is None:
            if monotonic() >= self._rosettes_again:
                self._rosettes_again = monotonic() + ROSETTES_AGAIN_SECONDS
                self._rosette_scan = self._pending_rosettes()
            return
        wait = self._rosette_waits.get(prepared.name, 0) - time()
        if wait > 0:
            self._rosettes_again = min(self._rosettes_again, monotonic() + wait)
            return
        suffix = prepared.suffix.removeprefix(".rosettes")
        late = "." + suffix.removeprefix("-")
        path = prepared.with_suffix(late if late.startswith(_LATE_ARCHIVES) else ".settled" + suffix)
        try:
            if prepared.is_symlink() or not prepared.is_file():
                self._save_rosette_turn(prepared)
                return
            archived = self._archived_report(self.cycle.outbox.root, path, rosettes=True)
            if archived is None:
                raise ValueError("No matching settled report for retained rosette")
            _, state, report = archived
            with self._files:
                key = self._rosette_key(path, report)
                if key not in self._rosettes_due:
                    self._rosettes_due[key] = [path, state, report, 0]
                    self._rosettes_due.move_to_end(key, last=False)
        except (KeyError, OSError, TypeError, ValueError, RecursionError) as error:
            self._attention("Retained rosette needs attention", error)
            self._save_rosette_turn(prepared)

    def _offer_due_rosettes(self, cancelled):
        """Only one idle caller, never hold the audit lock over a scan, build or offer."""
        if cancelled() or not self._rosette_lock.acquire(blocking=False):
            return
        try:
            if self.rosette_builder is not None:
                try:
                    self._resume_rosette()
                except OSError as error:
                    self._rosette_scan = self._pending_rosettes()
                    self._attention("Rosette scan will retry", error)
                try:
                    next(self._ticket_scan, None)
                except (OSError, WorkConnectionError) as error:
                    self._ticket_scan = self._tickets_without_gold()
                    self._attention("Rosette scan will retry", error)
            self._offer_next_rosette(cancelled)
        finally:
            self._rosette_lock.release()

    def _offer_rosettes_aside(self, cancelled):
        """Offer what is due beside the audits just found. A miner with audits waiting at every look never has an
        idle pass: its rosettes would wait as long as the audits last (17 Dec 2026). The audits are handed
        over at once: nothing here delays them or the ticket."""
        if self.rosette_builder is None or self._rosette_lock.locked():
            return

        def offer():
            for _ in range(max(1, len(self._rosettes_due))):
                self._offer_due_rosettes(cancelled)

        try:
            Thread(target=offer, daemon=True, name="rosette-offers").start()
        except RuntimeError as error:
            self._attention("Rosette offers wait for the next look", error)

    def _offer_next_rosette(self, cancelled):
        with self._files:
            if not self._rosettes_due or cancelled():
                return
            request, due = next(iter(self._rosettes_due.items()))
            self._rosettes_due.move_to_end(request)
            if self._rosette_refusal_waiting(request):
                return
            path, state, report, failures = due
            if self._offered_early(path) and not path.is_file():
                self._rosettes_due.pop(request, None)  # set aside meanwhile: its settlement queued the same proof
                return
        prepared = self._rosette_path(path)
        try:
            detailed = self.cycle.outbox.root / "tickets" / hash_text(state["ticket"]) / "network-report.json"
            self._offer_rosettes(path, state, report, self.cycle._ready_head(), detailed)
        except RosetteClaimsDeclined:
            self._defer_rosette_refusal(request)
            if self._offered_early(path):
                return  # The report still has its active proof; the next hourly turn can use it.
            self._save_rosette_turn(prepared, refused=True)
        except (WorkConnectionError, WorkServiceUnavailable):
            self._save_rosette_turn(prepared)
            self.status("Gold accepted · rosette publication will retry")
            return  # the node or its gateway is unreachable: not an attempt, the Gold is already set aside
        except (ArithmeticError, KeyError, OSError, RuntimeError, TypeError, ValueError, SubprocessError):
            due[3] = failures + 1
            self._save_rosette_turn(prepared)
            self.status("Gold accepted · rosette publication will retry")
            if due[3] < ROSETTE_ATTEMPTS:
                return
            # Never given up: the proof file stays, and the next pass over them offers it again (_pending_rosettes).
        else:
            with self._files:
                self._rosette_refusals.pop(request, None)
        with self._files:
            self._rosettes_due.pop(request, None)

    def _rosette_refusal_waiting(self, key):
        return monotonic() < self._rosette_refusals.get(key, 0)

    def _defer_rosette_refusal(self, key):
        with self._files:
            self._rosette_refusals[key] = monotonic() + ROSETTES_AGAIN_SECONDS
            self._rosette_refusals.move_to_end(key)
            while len(self._rosette_refusals) > 4096:
                self._rosette_refusals.popitem(last=False)
        self.status(ROSETTE_REFUSAL)

    @staticmethod
    def _scope(inclusion):
        return (inclusion["block"],inclusion["seed"]["block"])

    def _ready(self, path, inclusion, report):
        try:
            cached = read_state(path.with_suffix(".receipt"))
        except FileNotFoundError:
            return None
        scope = cached["scope"]
        if type(scope) is not list or len(scope) != 2:
            raise ValueError("Invalid retained Gold receipt scope")
        for anchor in scope:
            hash_text(anchor)
        if inclusion is not None and scope != list(self._scope(inclusion)):
            return None
        raw = bytes.fromhex(cached["entry"])
        if raw[:32] != bytes.fromhex(report.request)[::-1]:
            raise ValueError("Retained Gold receipt contains a different report")
        return raw

    def prepare_until(self, cancelled):
        prepared = self.prepare_audits(cancelled, 1)
        return prepared[0] if prepared else None

    def try_one(self, cancelled, head):
        if cancelled():
            return None
        self._take_audits, self._lookup_withdrawn = 1, False  # computed at once
        jobs = self.open_audit_round(head)
        if jobs:
            return jobs[0]
        # Restore the first beta's remote-first acquisition for audit-only work.
        assignments = self.take_gold_batch(cancelled, 1, None, expected_head=head)
        if cancelled():
            return None
        if assignments:
            retained = self.cycle.outbox.root / "compact-audits"
            if next(retained.glob("*.json"), None) is not None:
                self.prepare_gold_candidates(cancelled, expected_head=head)
        else:
            prepared = self.prepare_gold_candidates(cancelled, expected_head=head)
            if prepared is None or cancelled():
                return None
            assignments = self.take_gold_batch(cancelled, 1, prepared, expected_head=head)
        return assignments[0] if assignments and not cancelled() else None

    def follow_own_reports(self, cancelled, head):
        """One look that never takes an audit, for a card that waits because its identity already mines on four: the
        reports it computed before still get their openings, their rosettes and their settlement. Without it the ten
        rosettes of a Gold stayed on its disk and no node ever received them (trial essai144-f, 24 Dec 2026, block 26)."""
        if cancelled():
            return
        with self._lookup_lock:
            if self._lookup_asked_at is None:
                self._lookup_asked_at = float("-inf")  # guarded from now on, and the next request is never too soon
            self._take_audits, self._lookup_withdrawn = 0, True
        self.open_audit_round(head)
        if self._round_reached:
            self._offer_rosettes_aside(cancelled)

    def _audit_candidates(self, head, cancelled):
        local = {}
        receipt_waiting = False
        offer_waiting = False
        attention = False
        unreachable = set()
        unstaged = []
        reports = self._inspect(head, rebind=True, cancelled=cancelled, deferred_unstaged=unstaged)
        for planned, deferred in chain(((row, False) for row in reports), ((row, True) for row in unstaged)):
            if deferred and cancelled():
                break
            issuer = planned[3].get("challenger")
            if issuer is not None and issuer in unreachable:
                offer_waiting = True
                continue
            # One report that has to wait must not hide the audits of the others.
            try:
                for slot in self._missing_local_slots(planned, head):
                    local[(planned[2].request, slot)] = LocalCompactAudit(planned, slot)
            except WorkReceiptRejected:
                receipt_waiting = True
            except WorkAuditPoolUnavailable:
                offer_waiting = True
            except WorkServiceUnavailable:
                if issuer is None:
                    raise
                unreachable.add(issuer)
                offer_waiting = True
            except (KeyError, OSError, TypeError, ValueError, WorkConnectionError, SubprocessError) as error:
                attention = error
        if receipt_waiting and not cancelled():
            self.status("Gold audit receipt waiting for retry")
        if offer_waiting and not cancelled():
            self.status("Audit offer waiting for the relay")
        if attention is not False and not cancelled():
            self._attention("Gold audit needs attention", attention)
        ranked = sorted(local, key=lambda key: audit_draw_key(head, self.cycle.script, *key))
        return {key: local[key] for key in ranked[:2 * MAX_PENDING_REPORTS]}

    def _missing_local_slots(self, planned, head):
        path, state, report, inclusion = planned
        if state.get("early_pledge") is not None:
            answers = state.get("early_answers", [None, None])
            if all(answers):
                if not self._early_receipt_staged(state, head):
                    self._share_early(planned, head)
                return ()
            self._flush_early_progress(path, state, report, head)
            offer = self._offer_early
        else:
            ready = self._ready(path, inclusion, report)
            if ready is not None:
                self._share(head, report.request, ready)
                return ()
            answers = self._local_answers(path, inclusion)
            offer = self._offer
        if self._offer_closed(state):
            return ()  # settled, or past its hour: decided once, kept on the disk, never offered again
        if rules_for(report.chain).open_audits:
            # An issuer-free chain audits through the open dialogue (open_audit_round): a receipt it built is
            # shared just above, and the seed offer below has nothing to offer. Its reports keep an early proof
            # and no salts, so the offer only raised KeyError('salts'), printed as "Gold audit needs attention"
            # a few times an hour on WIZZ with nothing actually wrong (9 Dec 2026).
            return ()
        key = self._offer_key(planned)
        backoff = self.__dict__.setdefault("_offer_backoff", {})
        due, delay = backoff.get(key, (0.0, 0.0))
        if monotonic() < due:
            return ()  # a failed offer waits its turn; it never holds the other audits nor the GPU
        try:
            if not any(answers) and self._open_audit_slots(planned, head):
                backoff.pop(key, None)
                return ()
            if self.auditors:
                offer(planned, head)
                backoff.pop(key, None)
                return ()
        except WorkAuditOfferRejected:
            # Refused at this head: not sent again before the next block (see _send_offer).
            return ()
        except (WorkConnectionError, OSError, SubprocessError, ValueError, TypeError, KeyError):
            # Retried later with a growing pause (5 s doubling up to 10 min), never every 5 s.
            delay = min(max(delay * 2, OFFER_RETRY_FIRST_SECONDS), OFFER_RETRY_CEILING_SECONDS)
            backoff[key] = monotonic() + delay, delay
            raise
        backoff.pop(key, None)
        return tuple(slot for slot, answer in enumerate(answers) if answer is None)

    @staticmethod
    def _offer_key(planned):
        _, state, report, _ = planned
        return report.request, state.get("report_root")

    def _send_offer(self, head, job, send, retained=None):
        """Send one signed audit offer, unless its issuer already refused this exact request.

        The request is the signed job at this head. "invalid scope" is final for it: one line in the
        journal, and it is never sent again. The next block makes a new request (the offer is
        rebuilt on that head), sent once. The report and its state are kept: a Gold is never lost.

        `retained` is (path, report) of the compact-audits state the offer comes from. The refusal is
        then judged once (see _judge_refusal) and its outcome kept in that state: a settled report or
        one past its hour is never offered again, and a refused anchor is never sent again.
        """
        refused = self.__dict__.setdefault("_refused_offer_requests", {})
        key = job_id(job), head
        if key in refused:
            raise WorkAuditOfferRejected("This exact audit offer was already refused at this head")
        if retained is not None and self._offer_blocked(retained[0], job):
            raise WorkAuditOfferRejected("The retained state already closed this audit offer")
        try:
            return send()
        except WorkAuditOfferRejected:
            if len(refused) >= 4096:
                refused.clear()
            refused[key] = True
            if retained is None:
                self.status(OFFER_REFUSED)
            else:
                self._judge_refusal(head, job, *retained)
            raise

    @staticmethod
    def _refusal(state):
        """The refusal outcome kept in this state, if it belongs to this very report."""
        refusal = state.get("offer_refusal") if type(state) is dict else None
        if type(refusal) is not dict or refusal.get("report_root") != state.get("report_root"):
            return None
        return refusal

    @classmethod
    def _offer_closed(cls, state):
        refusal = cls._refusal(state)
        return refusal is not None and refusal.get("outcome") in OFFER_FINAL_OUTCOMES

    @classmethod
    def _refused_scope(cls, state):
        refusal = cls._refusal(state)
        return refusal.get("scope") if refusal is not None and refusal.get("outcome") == "anchor" else None

    def _offer_blocked(self, path, job):
        with self._files:
            try:
                current = read_state(path)
            except (FileNotFoundError, ValueError):
                return False  # nothing decided on the disk: behave as before
        return self._offer_closed(current) or self._refused_scope(current) == [job["report_block"], job["seed_block"]]

    def _judge_refusal(self, head, job, path, report):
        """Decide, once per refused anchor, what a refused offer means for its retained report.

        Settled only when the chain, through the client's own checks, confirms this very report
        (same owner, report root and details root). Anything less, or any failure to ask, is not
        settled: the report is kept and offered again on another anchor. A Gold is never lost.
        """
        scope = [job["report_block"], job["seed_block"]]
        outcome, extra = "anchor", {}
        try:
            confirmed = self.client.settled_compact_report(head, report.request, report.owner)
        except (WorkConnectionError, KeyError, TypeError, ValueError):
            confirmed = None
        if (type(confirmed) is dict and confirmed.get("miner_script") == report.owner
                and confirmed.get("report_root") == report.identity[::-1].hex()
                and confirmed.get("details_root") == report.scientific_root):
            outcome, extra = "settled", dict(block=confirmed["block"], height=confirmed["height"])
        with self._files:
            try:
                current = read_state(path)
            except (FileNotFoundError, ValueError):
                self.status(OFFER_REFUSED)
                return
            hour = current.get("ticket_hour_ends")
            if outcome == "anchor" and job.get("early") is True and type(hour) is int and time() >= hour:
                # An early report is audited before any block holds it: past its hour E the
                # ticket belongs to its next holder. A report already in a block keeps its audits.
                outcome = "hour"
            refusal = dict(outcome=outcome, scope=scope, head=head, report_root=current.get("report_root"), **extra)
            if self._refusal(current) == refusal:
                return
            current["offer_refusal"] = refusal
            atomic_bytes(path, canonical_bytes(current) + b"\n")
        self.status({"settled": OFFER_SETTLED, "hour": OFFER_HOUR_OVER}.get(
            outcome, OFFER_CHALLENGE_FIXED if job.get("early") is True else OFFER_REANCHORED))

    def prepare_gold_candidates(self, cancelled, *, expected_head=None):
        try:
            head = expected_head if expected_head is not None else self.cycle._ready_head()
            local = self._audit_candidates(head, cancelled)
            return head, local, list(self._retained_slots(local))
        except WorkServiceUnavailable:
            return None
        except (KeyError, OSError, TypeError, ValueError, WorkConnectionError, SubprocessError) as error:
            if not cancelled():
                self._attention("Gold audit needs attention", error)
            return None

    def take_gold_batch(self, cancelled, limit, prepared, *, expected_head=None):
        if cancelled():
            return None
        # Each issuing relay keeps its own audit pool. Ask every configured relay
        # and alternate the first one, so that no pool waits behind another.
        client = self.client
        gateways = list(dict.fromkeys((client.preferred_gateway, *client._gateways)))
        turn = self.__dict__.get("_audit_gateway_turn", 0)
        self._audit_gateway_turn = turn + 1
        first = turn % len(gateways)
        local, slots = prepared[1:] if prepared is not None else ({}, [])
        grants, reserved, attention = [], set(), False
        for gateway in gateways[first:] + gateways[:first]:
            if cancelled() or len(grants) >= limit:
                break
            try:
                if gateway != client.preferred_gateway and not client.status(gateway=gateway)["ready"]:
                    continue
                head = expected_head if expected_head is not None else self.cycle._ready_head()
                # A prepared slot is an immutable proposal. The relay checks
                # ownership, canonical seed and settlement on the take's head
                # before granting a lease. Moving tips do not invalidate its seed.
                available, offered = {}, []
                for slot in slots:
                    key = slot["request_id"], slot["slot"]
                    scope = (*key, slot["report_block"], slot["seed_block"])
                    if scope in self._served_local_slots or key[0] in reserved:
                        continue
                    available[key] = replace(local[key], lease_scope=scope)
                    offered.append(slot)
                # A retry on the same relay returns the same worker's leases.
                batch = ()
                try:
                    batch = self._take_many(head, limit - len(grants), available, slots=offered, gateway=gateway)
                finally:
                    if not batch and not grants and self._lookup_asked_at is not None:
                        with self._lookup_lock:
                            self._taking = False
            except WorkServiceUnavailable:
                continue
            except (KeyError, OSError, TypeError, ValueError, WorkConnectionError, SubprocessError) as error:
                attention = error
                continue
            fresh = [(grant.audit.report if isinstance(grant, RemoteCompactAudit) else grant.report[2], grant)
                     for grant in batch]
            grants.extend(grant for report, grant in fresh if report.request not in reserved)
            reserved.update(report.request for report, _ in fresh)
        if attention is not False and not grants and not cancelled():
            self._attention("Gold audit needs attention", attention)
        return tuple(grants)

    def prepare_audits(self, cancelled, limit, take=None):
        """Prefetch distinct local audits while a native ticket is running. `take`: at most that many of them."""
        idle, reading_since, refused = 1.0, None, set()
        take = limit if take is None else min(limit, take)
        warned = False
        while not cancelled():
            prepared = []
            searched = False  # True only when this pass's open audit round got its node's answer (_round_reached)
            with self._lookup_lock:
                asked = tuple(self._lookup_waiting)
                self._take_audits = take if self._lookup_asked_at is None or asked or self.card_searching else 0
                self._left_audits = self._taking = False
            try:
                found = self.open_audit_round(self.cycle._ready_head())[:limit]
                reached = self._round_reached  # the round turns an unreachable node into "nothing": read it now
                prepared.extend(self.taken_ahead(found))
                passed = {(audit.job.draw.report.identity, audit.job.draw.beacon, audit.slot)
                          for audit in (() if prepared else found)}
                if passed - refused and self._lookup_waiting:
                    refused |= passed
                    sleep(0.25)
                    continue  # another miner had them: the next ones, while the ticket still computes
                refused = set()  # the same ones again: the node has nothing else, the ticket starts at once
                if prepared:
                    with self._lookup_lock:
                        # Open jobs already belong to this card when the gateway replies.
                        self._lookup_waiting, self._taking = [], True
                        self.rebind_wake.set()
                    if reached:
                        self._offer_rosettes_aside(cancelled)
                    return tuple(prepared)
                if self._left_audits and self._lookup_waiting:
                    continue  # asked during this pass, which left the audits there
                if self._node_reading and self._lookup_waiting:
                    # WIZZ, 21 Dec 2026: a block arrived near the end of the ticket, the node had not read it yet and
                    # its empty list started the next ticket without an audit, reports waiting.
                    now = monotonic()
                    reading_since = now if reading_since is None else reading_since
                    if now - reading_since < NODE_READING_WAIT_SECONDS:
                        self._sleep_until_requested(NODE_READING_RETRY_SECONDS, cancelled)
                        continue
                reading_since = None
                if limit == 1:
                    audit = self.try_one(cancelled, self.cycle._ready_head())
                    if audit is not None:
                        prepared.append(audit)
                else:
                    prepared_batch = self.prepare_gold_candidates(cancelled)
                    if cancelled():
                        return ()
                    head = prepared_batch[0] if prepared_batch is not None else self.cycle._ready_head()
                    if self._may_take():  # the same permission as the audits of open_audit_round
                        prepared.extend(self.take_gold_batch(lambda: cancelled() or self._lookup_withdrawn, take,
                                                             prepared_batch, expected_head=head) or ())
                warned = False
                searched = reached
            except WorkServiceUnavailable:
                pass
            except (KeyError,OSError,TypeError,ValueError,WorkConnectionError,SubprocessError) as error:
                if not warned and not cancelled():
                    self._attention("Gold audit needs attention", error)
                    warned = True
            if prepared:
                with self._lookup_lock:
                    self._lookup_waiting, self._taking = [], True
                    self.rebind_wake.set()
                return tuple(prepared)
            # The ticket loop waiting for this pass hears "nothing" first: it starts its ticket at once. Bench
            # zero-doublon56 (WIZZ, 21 Dec 2026): offering every due rosette here first held cards 19 to 23 s.
            self._lookup_found_nothing(asked)
            if searched:  # never after a failed search: an unreachable node must not use up the rosette attempts
                # One round over every due record, one attempt each (Astra, 20 Dec 2026: an empty pass offered one
                # record and slept, two reports audited in one block waited two passes). Here, not beside: an empty
                # pass has nothing else to do, and a restart finds the same records.
                for _ in range(max(1, len(self._rosettes_due))):
                    self._offer_due_rosettes(cancelled)
            if getattr(self, "_head_new", False):
                self._head_new, idle = False, 1.0
            remaining = idle * uniform(0.85,1.15)
            idle = min(60.0,idle*2)
            self._sleep_until_requested(remaining, cancelled)
        return ()

    def look_during_search(self, cancelled, first, limit):
        """The looks that go on once this card holds audits and until its ticket ends: up to `limit` audits in all, and
        its own reports opened, their rosettes offered. They stopped at the first audit, taken since 23 December as
        the ticket starts: a card then gave back one audit a ticket where two are due, and said nothing of its own
        reports for a whole ticket (trial essai144-g, 24 Dec 2026). Returns the audits taken here, each one held."""
        from autonomous_rounds import Slot
        kept, idle, warned = [], 1.0, False
        places = {audit_place(audit) for audit in first if isinstance(audit, Slot)}
        try:
            while not cancelled():
                self._sleep_until_requested(idle * uniform(0.85, 1.15), cancelled)
                if cancelled():
                    break
                idle = 1.0 if self._head_new else min(60.0, idle * 2)
                self._head_new = False
                held = self._held(first)
                self._in_hand = frozenset(audit_place(audit) for audit in held if isinstance(audit, Slot))
                still = self._held(kept)
                self._extra_in_hand.difference_update(audit_place(audit) for audit in kept if audit not in still)
                kept = still
                with self._lookup_lock:
                    # Only what this card really holds takes a place: an audit it was refused, or lost since, left one
                    # empty for the whole ticket (Astra, report 7, 24 Dec 2026). With those of an earlier look that
                    # ended late, still to compute.
                    self._take_audits = max(0, limit - len(held) - len(self._extra_in_hand))
                try:
                    for audit in self.open_audit_round(self.cycle._ready_head()):
                        if not isinstance(audit, Slot):
                            continue
                        place = audit_place(audit)
                        with self._lookup_lock:
                            if place in places and cancelled():
                                continue  # the ticket ended: its card may be computing this very one (still_wanted)
                            self._extra_in_hand.add(place)
                        taken = False
                        try:
                            taken = self.autonomous.take_ahead(self, audit)
                        finally:
                            if not taken:
                                self._extra_in_hand.discard(place)
                        if taken:
                            kept.append(audit)
                            idle = 1.0
                    if self._round_reached:
                        self._offer_rosettes_aside(cancelled)
                    warned = False
                except WorkServiceUnavailable:
                    pass
                except Exception as error:  # any: the audits taken above are held until the card computes them
                    if not warned and not cancelled():
                        self._attention("Gold audit needs attention", error)
                        warned = True
        finally:
            self._in_hand = frozenset()
        return self._not_given_back(kept)

    def search_over(self):
        """The ticket is computed: the look under way ends now, not at the end of its wait."""
        self.card_searching = False
        self._lookup_wake.set()

    def search_begins(self):
        self.card_searching, self.ticket_ending = True, False
        self._given_back.clear()

    def look_again(self):
        """The ticket ends within seconds: one more look, for a card that is free soon."""
        self._lookup_wake.set()

    def _for_now(self, audits):
        """In the middle of a ticket a card leaves the late audits to the cards free before it (LATE_SECONDS), and those it
        gave back. Before it signs for what it keeps: a take closes an audit to everybody for TAKE_HOLD_SECONDS."""
        from autonomous_rounds import _mid_ticket
        if not _mid_ticket(self):
            return audits
        return tuple(audit for audit in audits if not audit.late and audit_place(audit) not in self._given_back)

    def gave_back(self, audit):
        """Its door called this audit late (_keep_ahead): not asked for again as the ticket ends, a look may take it."""
        self._given_back.add(audit_place(audit))

    def _not_given_back(self, audits):
        from autonomous_rounds import Slot
        return tuple(audit for audit in audits if not isinstance(audit, Slot)
                     or audit_place(audit) not in self._given_back or self.autonomous.holds(self, audit))

    def _held(self, audits):
        """Those this card may count on: an autonomous audit only while its door's yes is kept (take_ahead)."""
        from autonomous_rounds import Slot
        return [audit for audit in audits if self.autonomous is None or not isinstance(audit, Slot)
                or self.autonomous.holds(self, audit)]

    def still_wanted(self, audits, limit):
        """The audits of the lookup before the ticket to compute after it: those held, then the others where the looks of
        the ticket left a place empty. Never one that a look has taken since: it is computed with the extra ones."""
        from autonomous_rounds import Slot
        audits = self._not_given_back(audits)
        held = self._held(audits)
        with self._lookup_lock:
            extra = set(self._extra_in_hand)
        kept, room = [], limit - len(held) - len(extra)
        for audit in audits:
            if isinstance(audit, Slot) and audit_place(audit) in extra:
                continue
            if not any(audit is one for one in held):
                if room <= 0:
                    continue
                room -= 1
            kept.append(audit)
        return tuple(kept)

    def extra_done(self, audits):
        self._extra_in_hand.difference_update(map(audit_place, audits))

    def taken_ahead(self, audits):
        """These audits, the ones this miner holds first: it computes them with nothing left to ask. The others are
        asked again when their turn comes, and replaced if another miner has them. () when it holds none."""
        from autonomous_rounds import Slot
        held, others = [], []
        for audit in audits:
            kept = self.autonomous is None or not isinstance(audit, Slot) or self.autonomous.take_ahead(self, audit)
            (held if kept else others).append(audit)
        return tuple(held + others) if held else ()

    def take_following(self, audit):
        """A refusal goes back to the ticket loop for replacement."""
        try:
            return bool(self.taken_ahead((audit,)))
        except (KeyError, OSError, TypeError, ValueError, WorkConnectionError, SubprocessError):
            return None  # no decision, ask again before computing

    def compute(self, planned, *, submit=None):
        try:
            self._require_live_lease(planned)
            if self.autonomous is not None:
                from autonomous_rounds import Slot
                if isinstance(planned, Slot):
                    return self.autonomous.perform(self, planned, submit)
            if isinstance(planned,OpenAuditJob):
                return self._compute_open(planned, submit=submit)
            elif isinstance(planned,RemoteCompactAudit):
                self._compute_remote(planned, submit=submit)
            else:
                return self._compute(planned, submit=submit)
        except (KeyError,OSError,TypeError,ValueError,WorkConnectionError,SubprocessError):
            self.status("Gold audit calculation could not be retained")
            return False
        return True

    def _retained_local_grant(self, plan):
        if plan.lease_scope is not None and plan.lease_scope not in self._served_local_slots:
            self._served_local_slots.append(plan.lease_scope)
        return True

    @staticmethod
    def _require_live_lease(plan):
        if plan.expires_at is not None and time() >= plan.expires_at:
            raise WorkConnectionError("The compact audit assignment expired")

    @staticmethod
    def _audit(report,inclusion):
        seed = inclusion["seed"]
        return GoldAudit(report,inclusion["parent"],inclusion["block"],inclusion["height"],
                         seed["block"],seed["material"],centiles=inclusion.get("audit_centiles",5))

    def _local_audit(self, planned):
        path,state,report,inclusion = planned
        _,body = self.cycle._retained_report(state["ticket"],state["report_root"])
        commitment = CountCommitment(report.chain,report.request,body["computed"]["counts"],salts=state["salts"])
        work = dict(ticket=state["ticket"],start=body["computed"]["start"],end=body["computed"]["end"],
                    target_numerator=body["target_numerator"],target_denominator=body["target_denominator"])
        return self._audit(report,inclusion),commitment,work

    def _calculate_slot(self,audit,work,slot,actor,salts,expires_at=None):
        _,answer = calculate_audit_slot(audit,work,slot,actor,salts,self.run_jobs,self.cycle.sign,
                                        observe=self.observe,expires_at=expires_at)
        self.cycle.note_completed_computation()
        return answer

    def _read_open_slot(self, path, draw, audit, actor, slot, attempt):
        try:
            if not path.is_file():
                return None
            with closing(sqlite3.connect(path, timeout=1)) as db, db:
                # Claim the cached answer before releasing the SQLite lock. An
                # older relay's acknowledgement cannot retire this assignment.
                self._delivery_table(db)
                db.execute("BEGIN IMMEDIATE")
                row = db.execute("SELECT payload FROM slots WHERE draw=? AND slot=? AND length(payload)<=16384",
                                 (draw, slot)).fetchone()
                if row is not None:
                    self._pending_slot(db, draw, slot, attempt)
            if row is None:
                return None
            # The signature verifies the answer, not the complete local work
            # description. Also reject an intact payload stored under a different key.
            saved_draw, saved_slot, counts, signature = json.loads(row[0])
            if saved_draw != draw.hex() or type(saved_slot) is not int or saved_slot != slot:
                return None
            if (type(counts) is not list or len(counts) != audit.centiles
                    or any(type(c) is not int or not 0 <= c < 1 << 64 for c in counts)
                    or type(signature) is not str or len(signature) > 2048
                    or not re.fullmatch(r"[a-zA-Z0-9+/]+={0,2}", signature)):
                return None
            challenge = audit.answer_challenge(slot, actor, tuple(map(str, counts)))
            if self.verify(actor, challenge, signature) is True:
                return counts, signature
        except (ValueError, TypeError, RecursionError, sqlite3.Error, OSError, SubprocessError):
            pass
        return None

    def _save_open_slot(self, path, draw, slot, counts, signature, attempt):
        # Commit each slot before running the next one or queueing the send.
        # No transaction spans a native calculation, signature or Work exchange.
        try:
            payload = canonical_bytes([draw.hex(), slot, [int(c) for c in counts], signature])
            # A drawn auditor may not have computed any ticket locally yet.
            path.parent.mkdir(parents=True, exist_ok=True)
            with closing(sqlite3.connect(path, timeout=1)) as db, db:
                db.execute("CREATE TABLE IF NOT EXISTS slots (draw BLOB, slot INTEGER, payload BLOB,"
                           " PRIMARY KEY(draw,slot))")
                self._delivery_table(db)
                db.execute("INSERT OR REPLACE INTO slots VALUES (?,?,?)", (draw, slot, payload))
                self._pending_slot(db, draw, slot, attempt)
        except (OSError, sqlite3.Error) as error:
            self._attention("Audit calculation could not be saved for reuse", error)

    @staticmethod
    def _delivery_table(db):
        # A legacy database contains no receipts. It cannot prove delivery.
        db.execute("CREATE TABLE IF NOT EXISTS delivered (draw BLOB, slot INTEGER,"
                   " PRIMARY KEY(draw,slot))")
        db.execute("CREATE TABLE IF NOT EXISTS pending (draw BLOB, slot INTEGER, attempt TEXT,"
                   " PRIMARY KEY(draw,slot))")
        # Older workers know only slots and may replace a signed answer. Never
        # inherit a receipt (even for identical bytes) through a downgrade.
        for event, ref in (("INSERT", "NEW"), ("DELETE", "OLD")):
            db.execute(f"CREATE TRIGGER IF NOT EXISTS forget_on_{event} AFTER {event} ON slots BEGIN "
                       f"DELETE FROM delivered WHERE draw={ref}.draw AND slot={ref}.slot; "
                       f"DELETE FROM pending WHERE draw={ref}.draw AND slot={ref}.slot; END")

    @staticmethod
    def _pending_slot(db, draw, slot, attempt):
        db.execute("DELETE FROM delivered WHERE draw=? AND slot=?", (draw, slot))
        db.execute("INSERT OR REPLACE INTO pending VALUES (?,?,?)", (draw, slot, attempt))

    def _record_open_delivery(self, path, draw, answers, attempt):
        if path is None:
            return
        try:
            if not path.is_file():
                return
            with closing(sqlite3.connect(path, timeout=1)) as db, db:
                self._delivery_table(db)
                # The sender can finish after a replacement was saved. Bind the
                # acknowledgement to the bytes actually sent in this request.
                for answer in answers:
                    slot = answer["slot"]
                    payload = canonical_bytes([draw.hex(), slot, answer["counts"], answer["signature"]])
                    written = db.execute("INSERT OR IGNORE INTO delivered SELECT draw,slot FROM slots"
                                         " JOIN pending USING(draw,slot)"
                                         " WHERE draw=? AND slot=? AND payload=? AND attempt=?",
                                         (draw, slot, payload, attempt))
                    if written.rowcount:
                        db.execute("DELETE FROM pending WHERE draw=? AND slot=?", (draw, slot))
                db.execute("DELETE FROM slots WHERE (draw,slot) IN"
                           " (SELECT draw,slot FROM delivered ORDER BY rowid DESC LIMIT -1 OFFSET ?)",
                           (OPEN_ANSWER_SLOTS,))
        except (OSError, sqlite3.Error) as error:
            self._attention("Audit delivery acknowledged but not recorded locally", error)

    def _open_slot_location(self, audit, work):
        root = getattr(getattr(self.cycle, "outbox", None), "root", None)
        if root is None:
            return None, None
        # Include the owned report, lease, subject and native task. The tip at
        # delivery and a replacement opening's nonce do not change the answer.
        draw = sha256(canonical_bytes([self.cycle.script, vars(audit.report), audit.seed_block,
                                       audit.seed_material, audit.partitions, work])).digest()
        return root / "open-audit-answers.sqlite3", draw

    def answer_open_audit(self, audit, work, attempt=None):
        """Only reuse this miner's signed slots on a fresh assignment for the exact same draw."""
        actor = self.cycle.script
        path, draw = self._open_slot_location(audit, work)
        computed = False

        def answer(slot):
            nonlocal computed
            if path is not None:
                saved = self._read_open_slot(path, draw, audit, actor, slot, attempt)
                if saved is not None:
                    return saved
            counts, signature = calculate_audit_slot(audit, work, slot, actor, None, self.run_jobs,
                                                     self.cycle.sign, observe=self.observe)
            computed = True
            if path is not None:
                self._save_open_slot(path, draw, slot, counts, signature, attempt)
            return counts, signature

        answers = _open_slots(audit, work, actor, answer)
        if computed:
            self.cycle.note_completed_computation()
        return answers

    # ------------------------------------------------------------------ issuer-free chains (plan 81, phase 7)
    def _open_audit_exchange(self, head, action, body):
        actor = self.cycle.script
        body = dict(body, actor=actor)
        signature = self.cycle.sign(dialogue_challenge(self.client.genesis, head, actor, "open-" + action, body))
        return self.client.exchange_open_audit(head, action, dict(body, signature=signature))

    def _retire_files(self, path, request):
        # Caller holds the report lock; remove the active marker last.
        for suffix in (".receipt", ".partial", ".inclusion"):
            path.with_suffix(suffix).unlink(missing_ok=True)
        path.unlink(missing_ok=True)
        self._announced.pop(request, None)
        self._settled_seen.pop(request, None)

    def _archive_candidate(self, head):
        """One cold record per round, including after a restart. No history
        materialisation and at most one pass a minute on an unchanged head.
        A record never goes back to staging: the node must first ask for its
        opening at the current beacon, and Core verifies the count proof."""
        with self._archive_lock:
            # One request may have several archived versions. Keep this
            # exact record until sent, even when the active copy goes first.
            if self._archive_pending is not None:
                return self._archive_pending
            root = self.cycle.outbox.root
            if self._archive_scan is None:
                last, retry = self._archive_retry
                if last == head and monotonic() < retry:
                    return None
                self._archive_scan = self._archives(root)
            try:
                self._archive_pending = next(self._archive_scan)
                return self._archive_pending
            except StopIteration:
                self._archive_scan = None
                self._archive_retry = (head, monotonic() + 60)
            except OSError as error:
                self._archive_scan = None
                self._attention("Open Gold audit needs attention", error)
        return None

    @staticmethod
    def _archive_pages(folder, origin, repeat=False, *, pattern=_ARCHIVE_NAME):
        # Directory enumeration has no stable order. Keep 64 names and one lookahead
        # per scan, never the history or its contents. A removed cursor still works.
        previous = None
        while True:
            with scandir(folder) as entries:
                names = ((entry.name < origin or (entry.name == origin and not repeat), entry.name)
                         for entry in entries
                         if pattern.fullmatch(entry.name))
                page = nsmallest(65, (key for key in names if previous is None or key > previous))
            if not page:
                return
            yield page[:64]
            if len(page) <= 64:
                return
            previous = page[63]

    def _archived_report(self, root, path, *, rosettes=False):
        """Check the miner, chain, request and exact version before reusing local work."""
        if path.is_symlink() or not path.is_file():
            return None
        state = read_state(path)
        if (state["genesis"] != self.client.genesis or state["owner"] != self.cycle.script
                or state.get("assigned_ticket") is None):
            return None
        # A deposit can have rosettes but must never reenter the legacy draw.
        if state.get("early_proof") is None and not (rosettes and state.get("deposit")):
            return None
        report = GoldReport(state["genesis"], state["request"], state["range"], state["round"],
                            state["owner"], state["count_root"], state["scientific_root"],
                            state["assigned_ticket"])
        hash_text(state["ticket"])
        hash_text(state["report_root"])
        filename = compact_report_path(root, report.request).name
        expected = filename + ".settled"
        prefix = filename + ".superseded-"
        if path.name.startswith(prefix):
            # A competing branch can disappear. Recheck only the exact archive
            # name written by _set_aside. The live draw and proof are still required.
            hash_text(path.name[len(prefix):])
        elif path.name.startswith(filename + ".expired-"):
            # Reissue closes staging only. A late block can still require
            # the exact lease and count proof saved by _keep_expired_commitment.
            previous = sha256(canonical_hex(report.assigned_ticket)).hexdigest()
            if path.name != filename + ".expired-" + previous:
                return None
        elif path.name != expected:
            digest = sha256(canonical_bytes(state) + b"\n").hexdigest()[:16]
            if path.name != expected + "-" + digest:
                return None
        return path, state, report

    def _archives(self, root):
        folder = root / "compact-audits"
        if not folder.is_dir():
            return
        attempts = 0
        # Include the last filename first only for a just-opened archive.
        # Always enumerate the directory. Never construct a path from the cursor.
        repeat = self._cold_after if self._restart_hint.startswith("cold:") else ""
        for page in self._archive_pages(folder, self._cold_after, bool(repeat)):
            for _, name in page:
                if attempts == 8:
                    self._cold_after = last  # eight unusable records, retry them on the next circuit
                    attempts = 0
                    yield None
                attempts += 1
                last = name
                try:
                    archived = self._archived_report(root, folder / name)
                    if archived is None:
                        continue
                    if name == repeat and "cold:" + self._opening_hint(archived[2]) != self._restart_hint:
                        continue
                    attempts = 0
                    yield archived
                except (KeyError, OSError, TypeError, ValueError, RecursionError) as error:
                    self._attention("Open Gold audit needs attention", error)

    def _open_cursor(self):
        root = getattr(getattr(self.cycle, "outbox", None), "root", None)
        return root / "compact-audits" / "open-scan.cursor" if root is not None else None

    def _resume_open_scan(self):
        # Only the queue order survives a restart. Every record still needs a fresh draw.
        self._restart_hint = ""
        self._open_resume = ("", None, "", "")
        path = self._open_cursor()
        if path is None:
            return
        try:
            row = read_state(path)
            if (isinstance(row, dict) and row.get("genesis") == self.client.genesis
                    and row.get("owner") == self.cycle.script):
                after = hash_text(row["after"]) if row["after"] != "" else ""
                archive = hash_text(row["archive"]) if row["archive"] is not None else None
                cold = row.get("cold", "")
                if cold != "" and not _ARCHIVE_NAME.fullmatch(cold):
                    raise ValueError("Invalid archive cursor")
                self._open_after[False], self._last_archive_request = after, archive
                self._cold_after = cold
                hint = row.get("hint", "")
                if isinstance(hint, str) and re.fullmatch("(?:cold:)?[0-9a-f]{64}", hint):
                    self._restart_hint = hint
                self._open_resume = (after, archive, cold, self._restart_hint)
        except FileNotFoundError:
            pass
        except (KeyError, OSError, TypeError, ValueError, RecursionError) as error:
            self._attention("Open audit scan will restart at the beginning", error)

    def _opening_hint(self, report):
        # Recheck the report even if the chain advanced. The new head decides its
        # eligibility. Never persist an opening, a draw, or permission to answer.
        return sha256(canonical_bytes([report.chain, report.owner, report.request, report.range_number,
                                       report.round_index, report.count_root, report.scientific_root,
                                       report.assigned_ticket])).hexdigest()

    def _save_open_scan(self, hint=""):
        after = self._open_after[False] if self._more_active else ""
        archive, cold = self._last_archive_request, self._cold_after
        if (after, archive, cold, hint) == self._open_resume:
            return
        path = self._open_cursor()
        if path is None:
            return
        try:
            item = dict(genesis=self.client.genesis, owner=self.cycle.script, after=after, archive=archive, cold=cold)
            if hint:
                item["hint"] = hint
            atomic_bytes(path, canonical_bytes(item) + b"\n")
            self._open_resume = (after, archive, cold, hint)
        except (OSError, TypeError, ValueError) as error:
            self._attention("Open audit scan continues in memory", error)

    def _open_audit_reports(self, archive=None, *, remaining=None):
        """Rotate the first page as before, so even interrupted scans stay fair. Collect the rest from the
        same snapshot, without advancing either first-page cursor. Reports already opened come last.
        Most retained reports never became a Gold (their range has no claim), so the node neither opens nor
        settles them: shown in a fixed order they held the same 8 places forever and no Gold was opened
        (WIZZ, 9 Dec 2026: 8 unclaimed reports in front of every Gold since block 74). One place is kept for
        an opened Gold, so it is shown again until its node says it is settled and its record is set aside."""
        held = {}
        for path, state, report in self._active():
            # A Gold deposited for the audits without its miner has no opening of its own, but its node must still
            # say when a block carries its audit: without that its rosettes never left (17 Dec 2026). So does a
            # ticket without a Gold once the chain takes its rosettes too.
            followed = state.get("deposit") and (self._tickets_taken or state.get("gold_membership_root") is not None)
            if ((state.get("early_proof") is not None or followed) and report.assigned_ticket is not None
                    and (self._open_marks.get(report.request) != "settled" or path.is_file())):
                held[report.request] = (path, state, report)
        self._more_active = len(held) > OPEN_REPORTS_PER_REQUEST - int(archive is not None)
        waiting, opened = [], []
        for request in held:
            # Older timestamps still win. For ties, including records evicted
            # from the 4096-entry cache, continue cyclically after the last ID.
            is_open = self._open_marks.get(request) == "opened"
            order = self._open_asked.get(request, 0.0), request <= self._open_after[is_open]
            (opened if is_open else waiting).append((order, request))
        waiting.sort()
        opened.sort()
        # The last opening can be lost at every joint restart. Reconsult
        # at most one exact record on the first successful work exchange.
        retry_active = None
        if self._restart_hint and not self._restart_hint.startswith("cold:"):
            for i, (_, request) in enumerate(waiting):
                if self._opening_hint(held[request][2]) == self._restart_hint:
                    retry_active = request
                    waiting.insert(0, waiting.pop(i))
                    break
        # Reserve one of eight places for an archive only when available.
        # A concurrent re-publication of the same request has its own blind.
        limit = OPEN_REPORTS_PER_REQUEST - int(archive is not None)
        chosen = waiting[:limit - min(1, len(opened))]
        chosen += opened[:limit - len(chosen)]
        reports = {request: held[request] for _, request in chosen}
        if archive:
            request = archive[2].request
            # A matching active request can carry a different blind: alternate
            # the archive and active copy, each checked against the node.
            # A different archive of the same request remains pending while
            # we retry the active copy. Even with a restart every call the
            # same retry cannot renew itself and defer the archive forever.
            retry_archive = (self._restart_hint and
                             self._restart_hint.removeprefix("cold:") == self._opening_hint(archive[2]))
            if retry_archive or (request != retry_active and
                                 (request not in reports or self._last_archive_request != request)):
                reports[request] = archive
                self._last_archive_request = request
            else:
                self._last_archive_request = None
        if remaining is not None:
            # An archive can displace an active report with the same request but a different blind.
            # Keep the two versions in separate exchanges so each reply names exactly one proof.
            remaining.extend((request, item) for request, item in held.items()
                             if request not in reports or reports[request][2] != item[2])
        return reports

    def _set_settled_aside(self, path, state, report, *, cancelled=None):
        """An issuer-free Gold whose audit a block settled (its node says so at the head): its active record
        changes name (".settled" after ".json") and leaves the active queue. The file is
        never deleted, like an answer set aside; the reports of the ticket folder stay as they are.
        A request already set aside can get a new active record (a later publication of the same ticket
        writes one, with a new blind): that record is set aside too, under a name of its own, so nothing is
        deleted and re-checking never stages it again (lab, 9 Dec 2026: after a restart such a record stopped
        every open audit round of its miner)."""
        archived = path.with_name(f"{path.name}.settled")
        with self._files:
            if cancelled is not None and cancelled():
                return False
            if not path.is_file():
                return True  # already retired by the other cleanup path
            if read_state(path) != state:
                return False
            archived_state = dict(state)
            archived_state.pop("retained_payment", None)
            archived_state.pop("pending_since_ms", None)
            content = canonical_bytes(archived_state) + b"\n"
            try:
                atomic_bytes(archived, content, replace=False)
            except FileExistsError:
                if read_state(archived) != archived_state:
                    archived = path.with_name(f"{archived.name}-{sha256(content).hexdigest()[:16]}")
                    try:
                        atomic_bytes(archived, content, replace=False)
                    except FileExistsError:
                        if read_state(archived) != archived_state:
                            raise OSError("Another settled report was already set aside under this name")
            if self.rosette_builder is not None:
                # Empty until built at idle. A restart can discover the job
                # before its first offer. Never overwrite an unacknowledged proof.
                try:
                    prepared = self._rosette_path(archived)
                    previous = self._rosette_path(path)
                    if not previous.is_symlink() and previous.is_file():
                        # The former synchronous poll used <request>.rosettes
                        # and may already have removed the sealed calculation.
                        # Link before dropping its old name, without replacing
                        # a proof already retained by the open audit round.
                        prepared.hardlink_to(previous)
                        previous.unlink(missing_ok=True)
                    else:
                        atomic_bytes(prepared, b"", replace=False)
                except FileExistsError:
                    pass
                except OSError as error:
                    self._attention("Rosette offer kept in memory", error)
                active_key = self._rosette_key(path, report)
                archived_key = self._rosette_key(archived, report)
                self._rosettes_due.pop(active_key, None)
                retry_at = self._rosette_refusals.pop(active_key, None)
                if retry_at is not None:
                    self._rosette_refusals[archived_key] = max(retry_at, self._rosette_refusals.get(archived_key, 0))
                self._rosettes_due.setdefault(archived_key, [archived, archived_state, report, 0])
            self._retire_files(path, state.get("request"))
        self.status("Gold audit settled in a block")
        return True

    def _mark_open(self, request, mark):
        self._open_marks[request] = mark
        self._open_marks.move_to_end(request)
        while len(self._open_marks) > 4096:
            self._open_marks.popitem(last=False)

    def _open_audit_work(self, head, held):
        reports = [dict(chain=report.chain, request=report.request, range=report.range_number,
                        round=report.round_index, owner=report.owner, count_root=report.count_root,
                        scientific_root=report.scientific_root, ticket=report.assigned_ticket)
                   for _, _, report in held.values()]
        body = dict(reports=reports)
        card = getattr(self.client, "worker", 0)
        if card:
            body["worker"] = card  # voie B: this card asks for its own audits; the number is signed with the request
        if (self.card_searching and not self._take_audits and card < AHEAD_WORKERS
                and workers_active(self.client.genesis, time())):
            # A full card only follows its own reports: under its second number, its node looks for no audit. A node of
            # Beta 146 reads the same number as another card's and answers as before.
            body["worker"] = card + AHEAD_WORKERS
        # The reply to an opened Gold can assign a job to this card before anything is signed: a withdrawn lookup must
        # not ask. An autonomous audit is only offered. The node is still told of this miner's reports while its card
        # computes: that hands their rosettes over (bench zero-doublon41) and retires the settled ones.
        guarded = self._lookup_asked_at is not None
        held_before = self._taking
        if guarded and not self._begin_take():
            return None if self.autonomous is None else self._open_audit_exchange(head, "work", body)
        work = None
        try:
            work = self._open_audit_exchange(head, "work", body)
            return work
        finally:
            if guarded and not held_before and not (work and work.get("answer")):
                with self._lookup_lock:
                    self._taking = False

    def _apply_open_audit_work(self, head, held, work, archive=None, *, retried="", hint=""):
        challenger = work.get("challenger")
        # One record that cannot be set aside or opened never stops the others, nor the audits to answer.
        failures = (KeyError, OSError, TypeError, ValueError, WorkConnectionError, SubprocessError)
        for request in work.get("audited", ()):
            if request in held and held[request] is not archive:
                self._early_rosettes(*held[request])
        # The rosettes of a report not audited yet are handed over at once: the node keeps them until a block carries
        # the audit. Waiting for "audited" lost them when the owner was computing its next ticket and no longer looked
        # (bench zero-doublon41-w25, 20 Dec 2026: plages 71 and 34, settled at blocks 9 and 11, never claimed).
        later = set(work.get("audited", ())) | set(work.get("settled", ()))
        for request in held:
            if request not in later and held[request] is not archive:
                self._handover_rosettes(*held[request], head)
        for request in work.get("settled", ()):
            if request in held:
                path, state, report = held[request]
                try:
                    if held[request] is archive:
                        self._late_rosettes(path, state, report)
                    elif self._set_settled_aside(path, state, report):
                        self._mark_open(request, "settled")
                except failures as error:
                    self._attention("Open Gold audit needs attention", error)
        for item in work.get("open", ()):
            if challenger is None or item.get("request") not in held:
                continue
            path, state, report = held[item["request"]]
            if state.get("early_proof") is None:
                continue  # a deposit is never opened by its miner
            try:
                self._open_own_gold(head, state, report, item["beacon"], challenger,
                                    **({"place": item["place"]} if "place" in item else {}))
            except WorkServiceUnavailable:
                continue  # keep the independent jobs already handed to us
            except failures as error:
                self._attention("Open Gold audit needs attention", error)
                continue
            self._mark_open(report.request, "opened")
            if not hint and (self._more_active or held[report.request] is archive):
                digest = self._opening_hint(report)
                if digest != retried:
                    hint = ("cold:" if held[report.request] is archive else "") + digest
        return hint

    def open_audit_round(self, head):
        """One look at the open audit dialogue of this miner's full node: open its own claimed Golds whose
        beacon exists (its count opening, its acknowledgement; the node adds its challenger's pledge), and
        return the drawn audits it should answer, computed later by compute() on the same engine."""
        self._round_reached = False  # A partial scan must not trigger idle rosette offers.
        self._node_reading = False
        if not rules_for(self.client.genesis).open_audits:
            return ()
        try:
            self._see_ticket_rosettes()  # before the choice below: a ticket without a Gold is followed from then on
            if self._open_resume is None:
                self._resume_open_scan()
            archive = self._archive_candidate(head)
            remaining = []
            held = self._open_audit_reports(archive, remaining=remaining)
            work = self._open_audit_work(head, held)
            if work is None:
                return ()
            self._round_reached = True
            self._node_reading = work.get("reading") is True
            retried = self._restart_hint.removeprefix("cold:")
            self._restart_hint = ""
            asked = monotonic()
            displaced = None
            for request, item in held.items():
                is_open = self._open_marks.get(request) == "opened"
                if item is archive:
                    with self._archive_lock:
                        if self._archive_pending is item:
                            self._cold_after = getattr(item[0], "name", "")
                            self._archive_pending = None
                    # A matching archive can replace an active copy in-place.
                    # Do not advance this queue past the unseen copy on a tie.
                    displaced = is_open
                    continue
                if is_open != displaced:
                    self._open_after[is_open] = request
                self._open_asked[request] = asked
                self._open_asked.move_to_end(request)
            while len(self._open_asked) > 4096:
                self._open_asked.popitem(last=False)
            hint = self._apply_open_audit_work(head, held, work, archive, retried=retried)
            # Later pages only open or retire our own reports. Keep the first jobs even if the head
            # changes mid-scan. Never retry a stale head or adopt jobs from a later reply.
            for start in range(0, len(remaining), OPEN_REPORTS_PER_REQUEST):
                page = dict(remaining[start:start + OPEN_REPORTS_PER_REQUEST])
                try:
                    more = self._open_audit_work(head, page)
                    if more is None:
                        self._round_reached = False
                        break
                    hint = self._apply_open_audit_work(head, page, more, retried=retried, hint=hint)
                except WorkServiceUnavailable:
                    self._round_reached = False
                    break
                except (KeyError, OSError, TypeError, ValueError, WorkConnectionError, SubprocessError) as error:
                    self._round_reached = False
                    self._attention("Open Gold audit needs attention", error)
                    break
            if self._more_active or self._cold_after or hint or retried:
                self._save_open_scan(hint)
            jobs = []
            for job in work.get("answer", ()):
                opening = OpenGoldAuditOpening.from_wire(job["opening"])
                if opening.report.chain != self.client.genesis:
                    continue
                if opening.report.owner == self.cycle.script and dict(job["work"]).get("solo") is not True:
                    continue  # its own Gold only under the solo bootstrap, as its node says
                jobs.append(OpenAuditJob(opening, dict(job["work"])))
            if self.autonomous is not None and work.get("autonomous") and not self._may_take():
                self._left_audits = True
            elif self.autonomous is not None and work.get("autonomous"):
                try:
                    # Signed for what this miner keeps, never for what it leaves.
                    taken = self.autonomous.assignments(self, head, work)
                    if self._in_hand or self._extra_in_hand:
                        taken = tuple(task for task in taken if audit_place(task) not in self._in_hand
                                      and audit_place(task) not in self._extra_in_hand)
                    taken = self._for_now(taken)[:max(0, self._take_audits - len(jobs))]
                    if taken and not self._begin_take():
                        taken, self._left_audits = (), True  # the ticket began while these were being checked
                    jobs.extend(taken)
                    if taken:
                        self.autonomous.tell_taken(self, head, taken)
                except (KeyError, TypeError, ValueError) as error:
                    self._attention("Autonomous audit needs attention", error)
            return tuple(jobs)
        except WorkServiceUnavailable:
            return ()
        except (KeyError, OSError, TypeError, ValueError, WorkConnectionError, SubprocessError) as error:
            self._attention("Open Gold audit needs attention", error)
            return ()

    def _attention(self, message, error):
        """A status that needs attention, with what went wrong when the status line can carry it."""
        if self._detailed_status:
            self.status(message, detail=error_detail(error))
        else:
            self.status(message)

    def _open_own_gold(self, head, state, report, beacon, challenger, place=None):
        """place: on a chain that audits every report, a ticket without a Gold names its place in its block's
        report batch (its node read it, Core checks it); None for this miner's claimed Gold."""
        nonce = token_hex(32)
        draft = OpenGoldAuditOpening(report, beacon, challenger, nonce, "-", "-", "4b" + "00" * 160,
                                     place_from_wire(place))
        acknowledgement = self.cycle.sign(draft.scope.acknowledgement(draft.seal, draft.report_id))
        _, body = self.cycle._retained_report(state["ticket"], state["report_root"])
        proof = EarlyGoldCountProof.create(self.cycle.count_proof_helper, body["computed"]["counts"],
                                          retained=state["early_proof"])
        if proof.count_root != report.count_root:
            raise ValueError("The retained count proof belongs to another report")
        opening = proof.open(index for group in draft.partitions for index in group).hex()
        wire = dict(report=dict(chain=report.chain, request=report.request, range=report.range_number,
                                round=report.round_index, owner=report.owner, count_root=report.count_root,
                                scientific_root=report.scientific_root, ticket=report.assigned_ticket),
                    beacon=beacon, nonce=nonce, acknowledgement=acknowledgement, opening=opening,
                    **({} if place is None else {"place": place}))
        reply = self._open_audit_exchange(head, "open", dict(opening=wire))
        if type(reply) is not dict or reply.get("request") != draft.subject or reply.get("opened") is not True:
            # A lost acknowledgement or a concurrent opening is not a new local opening.
            # Keep consulting this exact report until the node confirms its settlement.
            raise WorkServiceUnavailable("Open audit not acknowledged")
        self.status("Gold audit opened at its beacon" if place is None else "Ticket audit opened at its beacon")

    def _compute_open(self, job, *, submit=None):
        # A non-Gold ticket and a Gold claim can have the same request and different audit subjects.
        work = dict(job.work, display_audit_subject=job.opening.subject)
        path, draw = self._open_slot_location(job.opening.audit, work)
        attempt = token_hex(16)
        answers = self.answer_open_audit(job.opening.audit, work, attempt)
        body = dict(request=job.opening.subject,
                    answers=[dict(slot=a["slot"], counts=[int(c) for c in a["counts"]], signature=a["signature"])
                             for a in answers])

        def send():
            # Only a positive reply for this exact subject confirms delivery to
            # this relay. Neither that reply nor the calculation is a receipt.
            label = f"Ticket {rules_for(self.client.genesis).ticket_number(job.opening.audit.report.range_number)}"
            try:
                try:
                    reply = self._open_audit_exchange(self.cycle._ready_head(), "answer", body)
                except WorkServiceUnavailable:
                    reply = self._open_audit_exchange(self.cycle._ready_head(), "answer", body)
            except (OSError, ValueError, SubprocessError, WorkConnectionError):
                # Retain both signed answers, but never schedule a blind replay.
                # The next delivery still requires a current matching assignment.
                self.status(label + " audit answer delivery unconfirmed")
                return False
            if type(reply) is dict and reply.get("request") == body["request"]:
                if reply.get("accepted") is True:
                    self._record_open_delivery(path, draw, body["answers"], attempt)
                    return True
                if reply.get("accepted") is False:
                    self.status(label + " audit answers declined by relay")
                    return False
            self.status(label + " audit answer delivery unconfirmed")
            return False

        if submit is None:
            return send()
        submit(send)
        return True

    def _store_receipt(self,path,inclusion,audit,commitment,auditors,signatures,*,submit=None):
        receipt = audit.receipt(commitment.open_for(audit),auditors,signatures,inclusion["signature"],
                                self.verify,self.cycle.sign,position=inclusion["position"],path=inclusion["path"])
        with self._files:
            if not path.is_file():
                return False
            atomic_bytes(path.with_suffix(".receipt"),
                         canonical_bytes(dict(scope=self._scope(inclusion),entry=receipt.hex()))+b"\n")
            self._announced.pop(audit.report.request,None)
        def deliver():
            self._share(self.cycle._ready_head(),audit.report.request,receipt)
            self.status("Gold audit ready for the next block")

        if submit is None:
            deliver()
        else:
            submit(deliver)
        return True

    def _local_answers(self, path, inclusion):
        try:
            value = read_state(path.with_suffix(".partial"))
        except (FileNotFoundError, ValueError):
            return [None, None]
        answers = value.get("answers") if type(value) is dict and value.get("scope") == list(self._scope(inclusion)) else None
        if (type(answers) is list and len(answers) == 2 and answers.count(None) == 1
                and all(answer is None or (type(answer) is str and 0 < len(answer) <= 8192) for answer in answers)):
            return answers
        return [None, None]

    def _compute(self, plan, *, submit=None):
        planned, slot = plan.report, plan.slot
        path,state,report,inclusion = planned
        if state.get("early_pledge") is not None:
            return self._compute_early(plan, submit=submit)
        answers = self._local_answers(path, inclusion)
        if answers[slot] is not None or self._ready(path, inclusion, report) is not None:
            return self._retained_local_grant(plan)
        audit,commitment,work = self._local_audit(planned)
        salts = [commitment.salts[i] for i in audit.partitions[slot]]
        answers[slot] = self._calculate_slot(audit,work,slot,report.owner,salts,plan.expires_at)
        self._require_live_lease(plan)
        partial = path.with_suffix(".partial")
        if all(answers):
            try:
                if not self._store_receipt(path,inclusion,audit,commitment,(report.owner,report.owner),answers,submit=submit):
                    return False
            except ValueError:
                partial.unlink(missing_ok=True)
                raise
            partial.unlink(missing_ok=True)
        else:
            with self._files:
                if not path.is_file():
                    return False
                atomic_bytes(partial, canonical_bytes(dict(scope=self._scope(inclusion),answers=answers))+b"\n")
        return self._retained_local_grant(plan)

    def _compute_early(self, plan, *, submit=None):
        path, _, report, _ = plan.report
        with self._files:
            if not path.is_file():
                return False
            state = read_state(path)
        opening = state.get("early_opening") or {}
        if plan.lease_scope is not None and (report.request, plan.slot, opening.get("report"),
                                              opening.get("anchor")) != plan.lease_scope:
            return False
        answers = state.get("early_answers", [None, None])
        slot = plan.slot
        if answers[slot] is not None:
            return self._retained_local_grant(plan)
        audit = EarlyGoldAudit.from_opening(report, state["early_pledge"], state["early_opening"], self.verify)
        _, body = self.cycle._retained_report(state["ticket"], state["report_root"])
        work = dict(ticket=state["ticket"], start=body["computed"]["start"], end=body["computed"]["end"],
                    target_numerator=body["target_numerator"], target_denominator=body["target_denominator"])
        answer = self._calculate_slot(audit, work, slot, report.owner, None, plan.expires_at)
        self._require_live_lease(plan)
        with self._files:
            if not path.is_file():
                return False
            current = read_state(path)
            if (current["early_pledge"], current["early_opening"]) != (state["early_pledge"], state["early_opening"]):
                return False
            answers = current.get("early_answers", [None, None])
            if answers[slot] is None:
                answers[slot] = answer
                current["early_answers"] = answers
                if all(answers):
                    current.pop("early_progress", None)
                elif plan.expires_at is not None:
                    current["early_progress"] = dict(slot=slot, expires_at=plan.expires_at)
                atomic_bytes(path, canonical_bytes(current) + b"\n")
        self._retained_local_grant(plan)
        def deliver():
            if all(answers):
                self._share_early((path, current, report, current["early_opening"]), self.cycle._ready_head())
            elif plan.expires_at is not None:
                try:
                    self._flush_early_progress(path, current, report, self.cycle._ready_head())
                except WorkConnectionError:
                    self.status("Local audit answer retained · awaiting the complete audit")

        if submit is None:
            deliver()
        else:
            submit(deliver)
        return True

    def _flush_early_progress(self, path, state, report, head):
        pending = state.get("early_progress")
        if pending is None:
            return
        slot, expires_at = pending["slot"], pending["expires_at"]
        opening = state["early_opening"]
        answer = state["early_answers"][slot]
        if time() < expires_at:
            progress = dict(actor=self.cycle.script, request_id=report.request, report_block=opening["report"],
                            seed_block=opening["anchor"], worker=self._lease_worker(), slot=slot,
                            expires_at=expires_at, answer_hash=sha256(answer.encode("ascii")).hexdigest())
            signature = self.cycle.sign(dialogue_challenge(report.chain, opening["anchor"], self.cycle.script,
                                                          "local-reply", progress))
            try:
                echoed = self.client.exchange_compact_audit(head, "reply", dict(local=progress, signature=signature))
            except WorkConnectionError:
                return
            if echoed is None:
                return
            if echoed.get("staged") is not True or echoed.get("local") != progress:
                raise WorkConnectionError("Local audit progress acknowledgement differs")
        with self._files:
            if not path.is_file():
                return
            current = read_state(path)
            if (current.get("early_progress") == pending and current.get("early_opening") == opening
                    and current["early_answers"][slot] == answer):
                del current["early_progress"]
                atomic_bytes(path, canonical_bytes(current) + b"\n")

    def _early_receipt_staged(self, state, head):
        # The receipt of an issued ticket always goes to its issuing relay.
        return (state.get("early_receipt_head") == head
                and (state.get("early_receipt_gateway") == list(self.client.preferred_gateway)
                     or (bool(state.get("assigned_ticket")) and state.get("early_receipt_gateway") is not None)))

    def _clear_missing_early_receipt(self, path, state):
        with self._files:
            if path.is_file() and read_state(path) == state:
                state = dict(state)
                del state["early_receipt_head"]
                del state["early_receipt_gateway"]
                atomic_bytes(path, canonical_bytes(state) + b"\n")
        return state

    def _share_early(self, planned, head):
        path, state, report, opening = planned
        audit = EarlyGoldAudit.from_opening(report, state["early_pledge"], opening, self.verify)
        _, body = self.cycle._retained_report(state["ticket"], state["report_root"])
        proof = EarlyGoldCountProof.create(self.cycle.count_proof_helper, body["computed"]["counts"],
                                          retained=state["early_proof"])
        sampled = proof.open(index for group in audit.partitions for index in group)
        answers = state.get("early_remote_answers")
        if answers is None:
            answers = [dict(actor=report.owner, signature=signature) for signature in state["early_answers"]]
        _, gateway = self.client.stage_early_audit(
            head, report, state["early_ack"], sampled, answers, include_gateway=True)
        with self._files:
            if path.is_file():
                current = read_state(path)
                if (current["early_opening"] == opening and current.get("early_answers") == state.get("early_answers")
                        and current.get("early_remote_answers") == state.get("early_remote_answers")
                        and current.get("early_receipt_head") == state.get("early_receipt_head")
                        and current.get("early_receipt_gateway") == state.get("early_receipt_gateway")):
                    current["early_receipt_head"] = head
                    current["early_receipt_gateway"] = list(gateway)
                    atomic_bytes(path, canonical_bytes(current) + b"\n")
        self.status("Gold audit ready for the next block")

    def _open_audit_slots(self,planned,head):
        path,state,_,_ = planned
        offer = self._offer_early if state.get("early_pledge") is not None else self._offer
        try:
            offer(planned,head,open_pool=True)
        except WorkAuditPoolUnavailable:
            with self._files:
                current = read_state(path) if path.is_file() else {}
            if current.get("open_audit_offer") is not None:
                raise
            return False
        return True

    def offer_staged_early_report(self, head, path, state, report, opening):
        if self.auditors or any(state.get("early_answers", ())):
            return
        try:
            self._open_audit_slots((path, state, report, opening), head)
        except (WorkConnectionError, OSError, SubprocessError, ValueError, TypeError, KeyError):
            self.status("Audit offer waiting for the relay")

    def _record_open_offer(self,path,state,job):
        identity = [job["report_block"],job["seed_block"]]
        with self._files:
            if path.is_file():
                current = read_state(path)
                if (current.get("report_root") == state.get("report_root") and
                        current.get("open_audit_offer") != identity):
                    current["open_audit_offer"] = identity
                    atomic_bytes(path,canonical_bytes(current)+b"\n")

    def _offer_early(self, planned, head, *, open_pool=False, defer_offer_failure=False):
        path, state, report, opening = planned
        if self._early_receipt_staged(state, head):
            return
        if state.get("early_remote_answers") is not None:
            self._share_early(planned, head)
            return
        try:
            answers = self._send_early_offers(planned, head, open_pool)
        except (WorkConnectionError, OSError, SubprocessError, ValueError, TypeError, KeyError):
            if not defer_offer_failure:
                raise
            self.status("Audit offer waiting for the relay")
            return
        if any(answer["signature"] is None for answer in answers):
            return
        with self._files:
            if not path.is_file():
                return
            current = read_state(path)
            if current.get("early_opening") != opening:
                return
            current["early_remote_answers"] = answers
            atomic_bytes(path, canonical_bytes(current) + b"\n")
        self._share_early((path, current, report, opening), head)

    def _send_early_offers(self, planned, head, open_pool):
        path, state, report, opening = planned
        _, body = self.cycle._retained_report(state["ticket"], state["report_root"])
        # Only the relay that issued this ticket knows its report and answers.
        client, issuer = self.client, opening["challenger"]
        routes = self.__dict__.setdefault("_offer_routes", {})
        known_head, gateway, until = routes.get(issuer, (None, None, 0))
        if known_head != head or monotonic() >= until:
            try:
                gateway = client._assigned_work_gateway(head, report)
            except WorkServiceUnavailable:
                gateway = None  # A relay that mirrors the report can still accept the offer.
            routes[issuer] = head, gateway, monotonic() + 30.0
        answers = []
        actors = (self.cycle.script,)*2 if open_pool else self.auditors
        for slot, actor in enumerate(actors):
            job = dict(request_id=report.request, report_block=opening["report"], seed_block=opening["anchor"],
                       slot=slot, auditor=actor, salts=[], start=body["computed"]["start"],
                       end=body["computed"]["end"], reassign=True, early=True)
            if open_pool:
                job["open"] = True
            signature = self.cycle.sign(dialogue_challenge(report.chain, job["seed_block"], report.owner, "offer", job))
            if gateway is None:
                result = self._send_offer(head, job, lambda: client.exchange_compact_audit(
                    head, "offer", dict(job=job, signature=signature)), (path, report))
            else:
                try:
                    result = self._send_offer(head, job, lambda: client._exchange_at(
                        gateway, "POST", "/v1/compact-audit-offer", "PGN_LIGHT_COMPACT_AUDIT_V1",
                        dict(job=job, signature=signature, head_hash=head)), (path, report))
                except WorkServiceUnavailable:
                    routes.pop(issuer, None)
                    raise
                if not result["ready"] or result["head_hash"] != head:
                    raise WorkConnectionError("Compact audit reply differs from its requested head")
            if result.get("id") != job_id(job):
                raise WorkConnectionError("Early audit offer was replaced in transit")
            if open_pool:
                self._record_open_offer(path,state,job)
            answers.append(dict(actor=result["auditor"], signature=result["answer"]))
        return answers

    def _offer(self,planned,head,*,open_pool=False):
        path,state,report,inclusion = planned
        audit,commitment,work = self._local_audit(planned)
        answers, actors = [], []
        nominated = (self.cycle.script,)*2 if open_pool else self.auditors
        for slot,actor in enumerate(nominated):
            salts = [commitment.salts[i] for i in audit.partitions[slot]]
            job = dict(request_id=report.request,report_block=audit.report_block,seed_block=audit.seed_block,
                       slot=slot,auditor=actor,salts=salts,start=work["start"],end=work["end"],reassign=True)
            if open_pool:
                job["open"] = True
            signature = self.cycle.sign(dialogue_challenge(report.chain,audit.seed_block,report.owner,"offer",job))
            response = self._send_offer(head, job, lambda: self.client.exchange_compact_audit(
                head, "offer", dict(job=job, signature=signature)), (path, report))
            if response.get("id") != job_id(job):
                raise WorkConnectionError("Compact audit offer was replaced in transit")
            if open_pool:
                self._record_open_offer(path,state,job)
            answers.append(response.get("answer"))
            actors.append(response.get("auditor",actor))
        if all(answers):
            self._store_receipt(path,inclusion,audit,commitment,tuple(actors),answers)

    def _lease_worker(self):
        if self._worker_id is None:
            path = self.cycle.outbox.root / "compact-audit-worker-id"
            if not path.is_file():
                try:
                    atomic_bytes(path,token_hex(32).encode("ascii"),replace=False)
                except FileExistsError:
                    pass
            with path.open("rb") as stream:
                seed = hash_text(stream.read(65).decode("ascii"))
            self._worker_id = sha256(canonical_bytes([seed,self._worker_device.lower()])).hexdigest()
        return self._worker_id

    def _retained_slots(self,local):
        scopes = {}
        for (request,slot),planned in local.items():
            if request not in scopes:
                _,state,_,inclusion = planned.report
                early = state.get("early_pledge") is not None
                block,seed = (inclusion["report"],inclusion["anchor"]) if early else self._scope(inclusion)
                _,body = self.cycle._retained_report(state["ticket"],state["report_root"])
                computed = body["computed"]
                scopes[request] = dict(request_id=request, report_block=block, seed_block=seed,
                                       start=computed["start"], end=computed["end"], early=early)
            yield dict(scopes[request],slot=slot)

    def _take_many(self,head,limit,local,*,slots=None,gateway=None):
        """Take up to `limit` audits from one relay: `gateway`, or the preferred one when None."""
        actor,chain = self.cycle.script,self.client.genesis
        if slots is None:
            slots = list(self._retained_slots(local))
        lookup = {"actor":actor,"limit":limit,"local":slots,"worker":self._lease_worker()}
        gateway, paired = self.client.compact_audit_take_target(gateway)
        head = self.client.compact_audit_retry_head(head, gateway)
        if paired:
            lookup["paired"] = True
        # Direct audit-only calls have no competing ticket lookup to withdraw.
        if self._lookup_asked_at is not None and not self._begin_take():
            return ()
        signature = self.cycle.sign(dialogue_challenge(chain,head,actor,"take",lookup))
        response, gateway = self.client.exchange_compact_audit(
            head, "take", dict(lookup, signature=signature), gateway=gateway, include_gateway=True)
        if response.get("worker") != lookup["worker"]:
            raise WorkConnectionError("Compact audit batch did not acknowledge this worker")
        assignments = response.get("assignments")
        local_keys = response.get("local")
        if (type(assignments) is not list or type(local_keys) is not list or len(assignments)+len(local_keys) > limit
                or any(type(choice) is not list or len(choice)!=3 or type(choice[0]) is not str
                       or type(choice[1]) is not int or tuple(choice[:2]) not in local
                       or type(choice[2]) is not int or choice[2] <= 0 for choice in local_keys)):
            raise WorkConnectionError("Compact audit batch differs from the requested limit")
        decoded = tuple(self._decode_audit_assignment(assignment, gateway) for assignment in assignments)
        remote_slots = {(item.audit.report.request,item.slot) for item in decoded}
        selected = {tuple(choice[:2]) for choice in local_keys}
        if (len(remote_slots)!=len(decoded) or len(selected)!=len(local_keys) or
                {request for request,_ in remote_slots} & {request for request,_ in selected}):
            raise WorkConnectionError("Compact audit batch repeated a slot")
        grants = decoded + tuple(replace(local[(request,slot)],expires_at=deadline)
                                 for request,slot,deadline in local_keys)
        if paired and response.get("paired_batch") is not True:
            raise WorkConnectionError("The relay did not acknowledge a paired audit request")
        if paired and len(grants) >= 2:
            local_offers = {(item["request_id"],item["slot"]):item for item in slots}
            jobs = [assignment["job"] for assignment in assignments]
            jobs.extend(local_offers[(request,slot)] for request,slot,_ in local_keys)
            groups = {}
            for grant,job in zip(grants,jobs,strict=True):
                scope = job["request_id"],job["report_block"],job["seed_block"]
                groups.setdefault(scope,[]).append(grant)
            pairs = [(scope,pair) for scope,pair in groups.items() if {grant.slot for grant in pair} == {0,1}]
            if len(pairs) != 1 or len(groups) != len(grants)-1:
                raise WorkConnectionError("The two regular audits must cover the same report")
            scope,pair = pairs[0]
            catchup = tuple(grant for key,group in groups.items() if key != scope for grant in group)
            if any(key != scope and key[0] == scope[0] for key in groups):
                raise WorkConnectionError("The catch-up audit must cover another report")
            grants = tuple(sorted(pair,key=lambda grant:grant.slot)) + catchup
        return grants

    def _decode_audit_assignment(self, assignment, gateway):
        actor,chain = self.cycle.script,self.client.genesis
        job,included,work = (assignment[name] for name in ("job","inclusion","work"))
        if (assignment.get("auditor") != actor or (job["auditor"] != actor and job.get("reassign") is not True)
                or assignment["id"] != job_id(job)
                or hash_text(assignment["lease"]) != assignment["lease"]
                or type(assignment.get("expires_at")) is not int or assignment["expires_at"] <= 0
                or type(job["slot"]) is not int or not 0 <= job["slot"] < 2
                or work["request_id"] != job["request_id"] or work["range"] != included["range"]
                or any(work[key] != job[key] for key in ("start","end"))
                or work["genesis"] != chain):
            raise WorkConnectionError("Compact audit assignment has a different actor or branch")
        report = GoldReport(chain,job["request_id"],int(included["range"]),included["round"],included["owner"],
                            included["count_root"],included["scientific_root"],work.get("assigned_ticket"))
        if job.get("early") is True:
            audit = EarlyGoldAudit.from_opening(report, included["pledge"], included["opening"], self.verify)
            if (job["salts"] != [] or job["report_block"] != report.identity[::-1].hex()
                    or job["seed_block"] != audit.seed_block
                    or not self.verify(report.owner, dialogue_challenge(chain, audit.seed_block, report.owner, "offer", job),
                                       assignment["owner_signature"])):
                raise WorkConnectionError("Early audit assignment differs from the signed report")
            return RemoteCompactAudit(audit, assignment["id"], assignment["lease"], assignment["expires_at"],
                                      job["slot"], None, work, gateway)
        if (job["report_block"] != included["block"] or job["seed_block"] != included["seed"]["block"]
                or len(job["salts"]) != included.get("audit_centiles",5)):
            raise WorkConnectionError("Compact audit assignment has a different report or seed")
        if (not self.verify(report.owner,report.challenge(included["parent"]),included["signature"])
                or report.batch_root(included["position"],included["path"]) != included["commitment"]
                or not self.verify(report.owner,dialogue_challenge(chain,job["seed_block"],report.owner,"offer",job),
                                   assignment["owner_signature"])):
            raise WorkConnectionError("Compact audit assignment differs from its signed owner and inclusion")
        return RemoteCompactAudit(self._audit(report,included),assignment["id"],assignment["lease"],
                                  assignment["expires_at"],job["slot"],job["salts"],work,gateway)

    def _compute_remote(self, plan, *, submit=None):
        name = f"{hash_text(plan.identity)}-{hash_text(plan.lease)}.json"
        path = self.cycle.outbox.root / "compact-audit-answers" / name
        with self._files:
            retained = read_state(path) if path.is_file() else None
        scope = dict(genesis=self.client.genesis, actor=self.cycle.script, gateway=list(plan.gateway),
                     seed=plan.audit.seed_block, expires_at=plan.expires_at)
        if retained is None:
            answer = self._calculate_slot(plan.audit,plan.work,plan.slot,self.cycle.script,plan.salts,plan.expires_at)
            payload = dict(id=plan.identity, lease=plan.lease, answer=answer)
            retained = dict(scope, payload=payload)
            with self._files:
                path.parent.mkdir(parents=True, exist_ok=True)
                atomic_bytes(path, canonical_bytes(retained) + b"\n")
        elif any(retained.get(key) != value for key, value in scope.items()):
            raise ValueError("Retained answer belongs to a different audit assignment")
        if submit is None:
            self._deliver_remote(path, retained)
        else:
            submit(lambda: self._retry_remote(path, retained))

    def replay_pending_replies(self, stopping):
        """Try again each retained answer whose wait is over (called every 2 s by the ticket loop)."""
        for path in (self.cycle.outbox.root / "compact-audit-answers").glob("*-*.json"):
            if stopping():
                return
            with self._files:
                retry = self._answer_retries.get(path)
            if retry is not None and monotonic() < retry[1]:
                continue
            self._retry_remote(path)
        with self._files:
            for path in [path for path in self._answer_retries if not path.exists()]:
                del self._answer_retries[path]
        self._catch_up_tickets(stopping)
        self.rebind_held_reports(stopping)

    def rebind_held_reports(self, stopping):
        if not self._rebinding.acquire(blocking=False):
            return
        try:
            self._rebind_held_reports(stopping)
        finally:
            self._rebinding.release()

    def _rebind_held_reports(self, stopping):
        # A reserved audit ends the lookup until the card is free. Its owner's
        # previous report must still follow new blocks in the meantime.
        turn = self._held_rebind
        if turn is not None and self._taking and not stopping():
            interrupted = False

            def cancelled():
                nonlocal interrupted
                interrupted = interrupted or stopping() or self._held_rebind is not turn or not self._taking
                return interrupted

            try:
                for _ in self._inspect(turn[0], rebind=True, cancelled=cancelled):
                    pass
            except WorkServiceUnavailable:
                return  # retry on the next replay unless another block superseded it
            except (KeyError, OSError, TypeError, ValueError, WorkConnectionError, SubprocessError) as error:
                if not cancelled():
                    self._attention("Retained report needs attention", error)
                return
            with self._lookup_lock:
                # A card may be offered work again before an interrupted scan returns.
                if not interrupted and self._held_rebind is turn:
                    self._held_rebind = None

    def _retry_remote(self, path, retained=None):
        """Deliver one retained answer; after a failure, wait longer before the next try.

        The relay that leased the audit is the only one that can take its answer: each relay
        keeps its own lease database, and another relay refuses a lease it never gave.
        """
        try:
            self._deliver_remote(path, read_state(path) if retained is None else retained)
        except FileNotFoundError:
            return
        except (KeyError, OSError, TypeError, ValueError, SubprocessError, WorkConnectionError):
            with self._files:
                failures = self._answer_retries.get(path, (0, 0.0))[0] + 1
                delay = min(ANSWER_RETRY_LIMIT, ANSWER_RETRY_FIRST * 2 ** min(failures - 1, 16))
                self._answer_retries[path] = (failures, monotonic() + delay * uniform(0.75, 1.0))
            if failures == 1:
                self.status(ANSWER_WAITING)  # once per answer, not at every try

    def _set_answer_aside(self, path, retained, reason):
        """Move an answer that no relay will take out of the delivery folder, never deleting it.

        Like a report settled for another miner, the file only changes name: ".<reason>" after
        ".json", so the miner and its inventory (audits_to_deliver) no longer count it.
        """
        archived = path.with_name(f"{path.name}.{reason}")
        with self._files:
            if not path.is_file() or read_state(path) != retained:
                return
            try:
                atomic_bytes(archived, canonical_bytes(retained) + b"\n", replace=False)
            except FileExistsError:
                if read_state(archived) != retained:
                    raise OSError("Another answer was already set aside under this name")
            path.unlink()  # A busy file keeps its wait and is set aside at its next try.
            self._answer_retries.pop(path, None)
        self.status(ANSWER_EXPIRED if reason.startswith("expired") else ANSWER_REFUSED)

    def _deliver_remote(self, path, retained):
        payload = retained["payload"]
        identity, lease = hash_text(payload["id"]), hash_text(payload["lease"])
        if path.name != f"{identity}-{lease}.json":
            raise ValueError("Retained audit answer differs from its lease file")
        gateway = tuple(retained["gateway"])
        with self._files:
            if path in self._reply_in_flight or not path.is_file() or read_state(path) != retained:
                return
            self._reply_in_flight.add(path)
        aside = None
        try:
            if time() >= retained["expires_at"]:
                # Past its lease no relay takes it, whichever miner or testnet it was for.
                aside = f"expired-{retained['expires_at']}"
            elif (retained["genesis"], retained["actor"]) != (self.client.genesis, self.cycle.script):
                return
            else:
                if "signature" not in payload:
                    signature = self.cycle.sign(dialogue_challenge(self.client.genesis, retained["seed"],
                                                                  self.cycle.script, "reply", payload))
                    payload = dict(payload, signature=signature)
                    retained = dict(retained, payload=payload)
                    with self._files:
                        atomic_bytes(path, canonical_bytes(retained) + b"\n")
                status = self.client.status(gateway=gateway)
                if not status["ready"]:
                    raise WorkServiceUnavailable("The issuing audit gateway is not ready")
                if time() >= retained["expires_at"]:
                    aside = f"expired-{retained['expires_at']}"
                else:
                    try:
                        observed = self.client.exchange_compact_audit(status["head_hash"], "reply", payload,
                                                                      gateway=gateway)
                    except WorkAuditAnswerRefused:
                        # The height, not the hash: the file name is already 133 characters long.
                        aside = f"refused-{int(status['head_height'])}"
                    else:
                        if observed.get("id") != identity or observed.get("staged") is not True:
                            raise WorkConnectionError("Compact audit answer acknowledgement differs")
                        with self._files:
                            self._answer_retries.pop(path, None)
                            if path.is_file() and read_state(path) == retained:
                                path.unlink()
        finally:
            with self._files:
                self._reply_in_flight.remove(path)
        if aside is not None:
            self._set_answer_aside(path, retained, aside)
            return
        self.status("Gold audit answer delivered")

    def _share(self,head,request,entry):
        digest = sha256(entry).digest()
        with self._files:
            if self._announced.get(request) == (digest, self.client.preferred_gateway):
                return
        result, gateway = self.client.stage_compact_receipts(head,receipt_batch([entry]),include_gateway=True)
        if result != [request]:
            raise WorkConnectionError("Shared compact receipt acknowledgement differs")
        with self._files:
            # A concurrent status read may already have changed the preferred
            # gateway. Cache the receiver that actually acknowledged this proof.
            self._announced[request] = (digest, gateway)

    def prepare_batch(self,head,winner):
        receipt_waiting = False
        for path,state,report,inclusion in self._inspect(head,rebind=True):
            if report.request == winner:
                continue
            try:
                self._prepare_batch_receipt((path, state, report, inclusion), head)
            except WorkReceiptRejected:
                receipt_waiting = True
        if receipt_waiting:
            self.status("Gold audit receipt waiting for retry")

    def _defer_confirmation(self, request, head):
        # A conflicting receipt cannot retire the report or enter a Gold batch. Retry the
        # same head after a cooldown that doubles at each failure, and a new head at once.
        with self._files:
            previous = self._confirmation_retries.pop(request, None)
            attempts = 0 if previous is None else min(previous[1] + 1, 16)
            delay = min(CONFIRMATION_RETRY_LIMIT, 2.0 * 2 ** attempts)
            self._confirmation_retries[request] = (head, attempts, monotonic() + delay)
            while len(self._confirmation_retries) > 256:
                self._confirmation_retries.popitem(last=False)
        self.status("Gold audit confirmation differs. Retained report waiting for retry.")

    def _settlement_retention(self, state, observation, inclusion):
        """Only an explicit settlement block can carry observed depth across a restart."""
        guard = state.get("early_proof") is not None and rules_for(self.client.genesis).open_audits
        height = observation.get("head_height")
        if type(height) is not int or not 0 < height < (1 << 31):
            return None, guard
        settlement = inclusion.get("settlement") if inclusion is not None else None
        block = settlement.get("block") if type(settlement) is dict else None
        if type(block) is not str or not _BLOCK_HASH.fullmatch(block):
            block = None
        saved = state.get("retained_payment")
        stamped = saved.get("first_seen_height") if type(saved) is dict else None
        valid_stamp = type(stamped) is int and 0 < stamped < (1 << 31) and "settlement_block" in saved
        first = stamped if valid_stamp and saved["settlement_block"] == block else height
        since = first
        request = state["request"]
        if block is not None:
            paid_at = settlement.get("height")
            if type(paid_at) is int and 0 < paid_at <= height:
                since = paid_at
            if request in self._settled_seen:
                with self._files:
                    self._settled_seen.pop(request, None)
        elif guard:
            observed = observation.get("confirmed_report")
            observed = observed if type(observed) is dict else {}
            generation = (state.get("report_root"), state["early_proof"].get("blind"),
                          observed.get("block"), observed.get("height"))
            with self._files:
                previous = self._settled_seen.pop(request, None)
                since = previous[1] if previous is not None and previous[0] == generation else height
                self._settled_seen[request] = (generation, since)
                while len(self._settled_seen) > 4096:
                    self._settled_seen.popitem(last=False)
        payment = dict(settlement_block=block, first_seen_height=first)
        # A change in the detail of a confirmation alone needs no new status write.
        if valid_stamp and (block is None or saved["settlement_block"] is None):
            payment = saved
        return payment, guard and height - since < OPEN_SETTLED_KEEP_DEPTH

    def _record_payment(self, path, state, payment, cancelled, *, reopening=False):
        if payment is None and state.get("request") in self._settled_seen:
            with self._files:
                self._settled_seen.pop(state["request"], None)
        previous = state.get("retained_payment")
        if previous == payment and (payment is not None or "retained_payment" not in state):
            return state
        with self._files:
            if (cancelled is not None and cancelled()) or not path.is_file() or read_state(path) != state:
                return None
            updated = dict(state)
            if payment is None:
                updated.pop("retained_payment")
            else:
                if "pending_since_ms" not in updated:
                    info = path.stat()
                    created = getattr(info, "st_birthtime_ns", info.st_ctime_ns if os_name == "nt" else info.st_mtime_ns)
                    updated["pending_since_ms"] = min(created, info.st_mtime_ns) // 1_000_000
                updated["retained_payment"] = payment
            content = canonical_bytes(updated) + b"\n"
            if len(content) > 16384:  # Keep the original readable by compact_report_files.read_state.
                return state
            try:
                atomic_bytes(path, content)
            except OSError:
                return state  # A status write must not prevent reopening an audit.
        if reopening and type(previous) is dict:
            self.status("Gold payment left the active chain · report waiting again")
        elif payment is not None:
            self.status("Gold report paid in a block · kept in case the chain reorganizes")
        return updated

    def _set_aside(self, path, state, report, elsewhere, *, message=SETTLED_ELSEWHERE):
        """Stop working on a report whose request the chain settled for another miner.

        The report is never deleted: once the other confirmation is deep enough, the file
        only leaves the active folder under a ".superseded-<block>" name, like an expired lease.
        """
        confirmed, head_height = elsewhere.confirmed, elsewhere.head_height
        with self._files:
            self._confirmation_retries.pop(report.request, None)
            announce = report.request not in self._set_aside_announced
            self._set_aside_announced[report.request] = True
            while len(self._set_aside_announced) > 256:
                self._set_aside_announced.popitem(last=False)
        if announce:
            self.status(message)
        if (type(confirmed) is not dict or type(head_height) is not int or type(confirmed.get("height")) is not int
                or head_height - confirmed["height"] < SUPERSEDED_ARCHIVE_DEPTH):
            return
        archived = path.with_name(f"{path.name}.superseded-{hash_text(confirmed['block'])}")
        with self._files:
            if not path.is_file() or read_state(path) != state:
                return
            archived_state = dict(state)
            archived_state.pop("retained_payment", None)
            archived_state.pop("pending_since_ms", None)
            try:
                atomic_bytes(archived, canonical_bytes(archived_state) + b"\n", replace=False)
            except FileExistsError:
                if read_state(archived) != archived_state:
                    return  # Keep the active copy rather than lose either record.
            try:
                path.unlink()
            except OSError:
                return  # A busy file is set aside again at the next block.
            self._announced.pop(report.request, None)

    def _prepare_batch_receipt(self, planned, head):
        path, state, report, inclusion = planned
        if state.get("early_pledge") is not None:
            answers = state.get("early_answers", ())
            if state.get("open_audit_offer") is not None or (not self.auditors and not any(answers)):
                self._offer_early(planned, head, open_pool=True, defer_offer_failure=True)
            elif self.auditors:
                self._offer_early(planned, head)
            elif len(answers) == 2 and all(answers) and not self._early_receipt_staged(state, head):
                self._share_early(planned, head)
            return
        receipt = self._ready(path, inclusion, report)
        if receipt is not None:
            self._share(head, report.request, receipt)
        elif state.get("open_audit_offer") is not None:
            self._poll_open_audit(planned, head)

    def _poll_open_audit(self,planned,head):
        try:
            self._open_audit_slots(planned,head)
        except WorkAuditPoolUnavailable:
            # Keep the signed pool offer and its pending report on failover.
            # A legacy gateway cannot acknowledge a shared slot.
            return

    def collect_batch(self, head, winner, max_bytes=MAX_GOLD_SCRIPT_BYTES):
        prepared_on = self.client.preferred_gateway
        visited = set()
        while True:
            receipt, gateway = self.client.collect_compact_receipts(head, winner, max_bytes, include_gateway=True)
            if gateway == prepared_on and self._early_receipts_on(head, winner, gateway):
                return receipt
            if gateway in visited:
                if gateway == prepared_on:
                    self.status("Gold audit receipt waiting for retry on the serving relay")
                    return receipt
                raise WorkServiceUnavailable("Audit relays changed during receipt collection")
            visited.add(gateway)
            # A change between reports can split a batch even if collection
            # stays on the relay that received the last proof.
            self.prepare_batch(head,winner)
            prepared_on = self.client.preferred_gateway

    def _early_receipts_on(self, head, winner, gateway):
        with self._files:
            return all(state.get("early_receipt_gateway") == list(gateway)
                       for _, state, report in self._active()
                       if report.request != winner and state.get("early_receipt_head") == head)

    def ready_batch(self,head,winner,max_bytes=MAX_GOLD_SCRIPT_BYTES):
        self.prepare_batch(head,winner)
        return self.collect_batch(head,winner,max_bytes)

    def retire_confirmed_after_publication(self):
        try:
            head = self.cycle._ready_head()
            for _ in self._inspect(head,rebind=False):
                pass
        except (OSError,WorkConnectionError):
            # The per-report marker remains available for the next scan.
            # A failed cleanup must never change a durable publication receipt.
            self.status("Gold accepted · audit cleanup will retry")
