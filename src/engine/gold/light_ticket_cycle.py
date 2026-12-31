"""Compute and publish Light Miner tickets with an owned engine and signer."""

from collections import deque
from concurrent.futures import ThreadPoolExecutor, wait as wait_futures
from contextlib import ExitStack, contextmanager, nullcontext
from fractions import Fraction
from hashlib import sha256
import json
from math import inf, log
import re
from random import uniform
from subprocess import SubprocessError
from threading import Event, Lock, Thread, local
from time import monotonic, sleep, time
from types import SimpleNamespace

from compact_audit_dialogue import AUDIT_SLOTS_PER_TICKET, MAX_PENDING_REPORTS
from compact_audit_worker import compact_report_path, read_state
from early_gold_count_proof import EarlyGoldCountProof
from gold_audit_dialogue import sign_report_release
from gold_audit_proof import (CountCommitment, EarlyAuditScope, EarlyGoldAudit, GoldReport, MAX_GOLD_CLAIM_HEX, MAX_GOLD_SCRIPT_BYTES,
                              publication_receipt_budget, rosette_batch, rosette_claim)
from gold_publication import (MAX_PROOF_HEX, GoldJournal, catalogue_evidence_input, sign_publication,
                              validate_gold_candidate)
from horizon_gold_candidates import combined_scientific_root, iter_gold_candidates, prove_gold_candidate, qualified_gold_frontier
from horizon_gold_proof import build, canonical_hex, scientific_commitment
from horizon_report_outbox import ReportOutbox
from lease_epoch import audit_reissue_challenge, epoch_lease_reference, signed_lease_issuer
from light_work_client import (AHEAD_WORKERS, WorkConnectionError, WorkHeadChanged, WorkIdentityFull, WorkNotAssigned,
                               WorkPlanChanged, WorkPlanInactive, WorkRoundAlreadyAudited, WorkServiceUnavailable,
                               work_service_reason)
from merit_policy import minimum_gap_ratio
from ticket_start_target import ticket_target
from native_ticket_job import prepare_native_ticket
from pgn_session import atomic_bytes
from report_commitment import (MAX_REPORT_BYTES, canonical_bytes, hash_text, seal_report, validate_computed_report,
                               verify_report_reveal)
from gold_chain_rules import reserved_seconds, reserved_seconds_until, rules_for
from self_reservations import HOUR, SKEW, SelfReservation, four_cards, lane_request, self_reservation_identity
from ticket_intent import planned_report_intent

HANDOFF_HEAD_FRESH_SECONDS = 1.0
# Two miners can draw the same ticket while their reservations travel. The one whose reservation is the later
# stops at once (TicketTaken) and gives the ticket up: the safety net of Alex's rule that no ticket is ever computed
# twice. Asked when the calculation starts, every 2 s during its first 30 s, then every 10 s until it ends (bench
# 19 Dec 2026: a rival's reservation reached a node over 2 min late and both computed to the end). The order is the
# one every node uses (hour E, then digest), so a late stop is never a mistake.
TAKEN_CHECK_SECONDS = 2.0
TAKEN_WATCH_SECONDS = 30.0
TAKEN_LATE_CHECK_SECONDS = 10.0
# Every stop is believed: the door shows a verified, signed, earlier reservation, and keeps one live range per owner. An
# owner that finishes a ticket and takes the next one is an honest rival again (Astra, 20 Dec 2026: ignored for an hour
# after its first stop, its second ticket was computed twice).
TICKET_TAKEN = "Another miner reserved this ticket first. Moving to another ticket."
# How often a report that keeps failing checks that the network still gives its round the same ticket.
ASSIGNMENT_CHECK_SECONDS = 60.0
# A Gold follow-up with nothing to publish at the current head.
_FOLLOWUP_QUIET = object()
REPORT_SET_ASIDE = "A report could not be published yet. It is retried in the background and mining continues."
REPORT_PUBLISHED_LATE = "A report set aside has been published."
REPORT_FILED = "A report set aside reached its hour unpublished. It is filed on the disk."
REPORT_NOT_DELIVERED = "A report could not be delivered. Mining continues with the next ticket."
SET_ASIDE_RETRY_CEILING_SECONDS = 60.0
# Longest wait between two asks for a ticket. At 60 s a miner sat idle up to a minute after the
# network came back (7 December, 3 min 18 s from restart to the first ticket on WIZZ).
RETRY_CEILING_SECONDS = 15.0
# Local key, never sent: the monotonic moment the issuer gives this ticket back to the pool.
TICKET_HOUR_ENDS = "_ticket_hour_ends"
# Before a ticket starts, the relays are asked for audits (see run_prepared_audits). At most one
# such request every 5 s, and a ticket never waits more than 20 s after the request for the answer.
AUDIT_LOOKUP_INTERVAL_SECONDS = 5.0
AUDIT_LOOKUP_WAIT_SECONDS = 20.0
# Audits that another miner had begun are replaced before the ticket starts: this many lookups at most, 5 s each.
AUDIT_REPLACEMENT_ROUNDS = 3
AUDIT_REPLACEMENT_WAIT_SECONDS = 5.0
# Bound the card's wait for a lookup still in flight at the end of the search.
CARD_WAIT_SECONDS = 3.0
# A node keeps a miner's ticket until its report is staged: asked during the search, the next ticket is the one
# being searched. The loop waits this long at most for the report it has just handed over to be staged, then asks
# again (18 Dec 2026, bench lot131i: replaying that ticket behind a relay look stopped the GPU up to 14 s).
STAGED_WAIT_SECONDS = 5.0
RESERVE_AGAIN_SECONDS = 10.0  # refused as this ticket started: asked again meanwhile



def _proof_error(error):
    """One printable line, at most 240 characters, saying why a Gold proof was not built. A home folder in
    a path is masked: it carries the user name, and testers paste these lines in public channels."""
    text = " ".join(str(error).split()) or type(error).__name__
    text = re.sub(r"(?i)([a-z]:[\\/]+users[\\/]+|/home/|/Users/)[^\\/\s]+", r"\1~", text)
    return "".join(c if c.isprintable() else "?" for c in text)[:240]


class WorkerInterrupted(Exception):
    pass


class GoldProofPending(WorkServiceUnavailable):
    """Release the publication lock and retry the sealed candidate through the existing queue."""


class DrainComplete(Exception):
    """Stop after this ticket: every ticket asked for before the request is computed; none more is asked."""


class TicketHourOver(WorkServiceUnavailable):
    """The issuer gave this ticket back to the pool: the next request draws a new one."""


class TicketTaken(WorkServiceUnavailable):
    """Another miner reserved this ticket first: this one stops and draws another at once."""


def prepare_inclusion_report(rules, height, historical, *, curve, lease, scientific_root,
                             completed_centiles, sign, parent=None):
    """Offline report boundary shared by Gold and ordinary self-reservations.

    Only the active format consumes the private science stream. The returned
    report contains no traces, and no continuation owned by the sender.
    """
    if not rules.autonomous_audits_active(height):
        return historical()
    from autonomous_audits import prepare_report
    return prepare_report(curve, rules, height, lease, 0, scientific_root, completed_centiles, sign, parent=parent)


def signed_ticket_hour(genesis, proof):
    """Only self reservations encode E itself. Historical epoch leases can encode a 24 h lease."""
    if not rules_for(genesis).self_reservation:
        return None
    reference = epoch_lease_reference(proof)
    if reference is None or reference[1] != self_reservation_identity(genesis):
        raise WorkServiceUnavailable("Missing self reservation for this chain")
    deadline = int.from_bytes(canonical_hex(proof)[:8], "little")
    if not HOUR < deadline < 1 << 63:  # Same domain as SelfReservation.__post_init__.
        raise WorkServiceUnavailable("Invalid self reservation deadline")
    return deadline


def with_ticket_hour(planned, genesis=None):
    """Use the self reservation's absolute E even after transport delay, reconnect or restart."""
    if type(planned) is not dict:
        return planned
    deadline = signed_ticket_hour(genesis, planned.get("assigned_ticket"))
    if deadline is not None:
        # Keep a monotonic stop even if the wall clock steps back during computation.
        stop = monotonic() + min(reserved_seconds_until(genesis, deadline), max(0, deadline - time()))
        return {**planned, TICKET_HOUR_ENDS: stop}
    left = planned.get("ticket_hour_left")
    if type(left) is not int or not 0 <= left <= 24 * 60 * 60:
        return planned
    return {**planned, TICKET_HOUR_ENDS: monotonic() + left}


def ticket_hour_over(planned):
    ends = planned.get(TICKET_HOUR_ENDS)
    return ends is not None and monotonic() >= ends


class _OnDemand:
    """Ask for the next ticket only when it is needed, so that its hour starts as late as possible."""

    def __init__(self, function, *args):
        self._function, self._args = function, args
        self._lock = Lock()
        self._outcome = None

    def result(self):
        with self._lock:
            if self._outcome is None:
                try:
                    self._outcome = self._function(*self._args), None
                except Exception as error:
                    self._outcome = None, error
            value, error = self._outcome
        if error is not None:
            raise error
        return value


def _wait_to_retry(seconds, stopping, woken=None):
    """Wait before asking again. Without woken: True once waited, False when stopping. With woken (a callable
    waiting up to n seconds for a new head, True when one came): True only when a new head ended the wait."""
    deadline = monotonic() + seconds * uniform(0.85, 1.15)
    while not stopping():
        remaining = deadline - monotonic()
        if remaining <= 0:
            return woken is None
        if woken is None:
            sleep(min(0.25, remaining))
        elif woken(min(0.25, remaining)):
            return True
    return False


class LightTicketCycle:
    def __init__(self, client, *, actor, actor_script, sign, state, observe=None, on_unassigned=None,
                 count_proof_helper=None, verify=None, on_publication_wait=None,
                 autonomous_curve=None, completed_centiles=None):
        self.client = client
        self.actor = actor
        self.script = actor_script
        self.sign = sign
        self.outbox = ReportOutbox(state)
        self._work_route_root = self.outbox.root / "work-request-rounds"
        self.observe = observe
        self.on_unassigned = on_unassigned
        self.on_publication_wait = on_publication_wait
        self.count_proof_helper, self.verify = count_proof_helper, verify
        self.autonomous_curve, self.completed_centiles = autonomous_curve, completed_centiles
        self._report_state_lock = Lock()
        self._completed_computations = 0
        # One deadline per computing thread: concurrent computations never overwrite each other's.
        self._hour_ends = local()
        self._taken_in_a_row = 0
        # ticket -> Event set once the node has staged its report (see stream_planned, STAGED_WAIT_SECONDS)
        self._staging, self._staging_lock = {}, Lock()
        # "Stop after the current ticket" (Off menu, 19 Dec 2026): set by the worker's control pipe. No new ticket
        # and no new audit are taken; the ticket in hand is finished and published, the audits already taken are
        # computed, then the Gold loop returns. Nothing stays reserved, so no reservation waits for its hour.
        self.draining = lambda: False
        # A lease table, as in SQS (receipt handle + visibility timeout; Fable audits 6 and 7): the node keeps one live
        # ticket per miner whatever round is asked, so a round number never names a ticket.
        # _owed: (anchor, ticket) reserved for this miner and not computed yet -> its hour E (monotonic); an expired
        # one is owed no more. _done: the last ones computed or taken (an answer naming one is never owed again).
        # _unpublished: (anchor, round) computed whose report is not finished -> (head, assignment, hour E): under
        # drain its report is handed over from what this miner holds, the node is never asked again.
        # Stop after this ticket asks only while a ticket is owed, and leaves once nothing is owed or unpublished.
        self._owed = {}
        self._done = deque(maxlen=256)
        self._unpublished = {}
        self._cursor = None
        # Set once a drain must end with nothing more owed (a ticket taken, its hour over, the outage window spent):
        # a late answer to an ask already sent can no longer make a round owed again (Fable audit 4, S1).
        self._drain_stop = False
        # One gate for every ask and every decision under drain (the network thread records, the loop decides):
        # a check and the write it depends on never interleave (Fable audit 4, S1; single acquisition point,
        # as in work queues that finish what they already took).
        self._drain_gate = Lock()
        # The ticket being computed, as (anchor, ticket): a round is owed only when its answer names ANOTHER ticket.
        # The node answers an early ask with the ticket in hand (one live ticket per miner, c09762ef): keyed by
        # round number alone, that answer made the next round owed and a new ticket was drawn after the request
        # (Fable audit 5, A). Leases are tracked by identity, as in lease-based queues (SQS receipt handles).
        self._in_hand = None
        # Reports set aside before the drain: a drained loop waits for them (bounded by their hour E) before
        # returning, as a warm shutdown waits for in-flight acknowledgements (Fable audit 5, B).
        self._aside_threads = []

    @property
    def ticket_hour_ends(self):
        return getattr(self._hour_ends, "value", None)

    @property
    def ticket_taken(self):
        """The event set when another miner holds this thread's ticket, or None when nobody watches."""
        return getattr(self._hour_ends, "taken", None)

    @contextmanager
    def _watch_ticket(self, piece, saved):
        """Ask in the background whether this ticket is still ours. Any doubt leaves the calculation alone."""
        if piece is None:
            yield
            return
        taken, over, started = Event(), Event(), monotonic()

        def watch():
            while not over.is_set():
                try:
                    if self.client.ticket_taken(piece) and not over.is_set():
                        taken.set()
                        return
                except (AttributeError, KeyError, OSError, TypeError, ValueError, WorkConnectionError):
                    pass
                over.wait(TAKEN_CHECK_SECONDS if monotonic() - started < TAKEN_WATCH_SECONDS
                          else TAKEN_LATE_CHECK_SECONDS)

        Thread(target=watch, daemon=True, name="ticket-watch").start()
        self._hour_ends.taken = taken
        try:
            yield
        finally:
            self._hour_ends.taken = None
            over.set()

    def note_completed_computation(self):
        self._completed_computations += 1

    def _announce(self, phase, work, root=None):
        if self.observe is not None:
            self.observe(phase, work, root)

    def _expect_staging(self, ticket):
        with self._staging_lock:
            staged = self._staging.get(ticket)
            if staged is None:
                staged = self._staging[ticket] = Event()
            return staged

    def _report_staged(self, ticket, staged=None):
        """The node holds this report: the next ticket can be drawn. Also called once its publication ends."""
        with self._staging_lock:
            event = self._staging.get(ticket) if staged is None else staged
            if staged is not None and self._staging.get(ticket) is staged:
                del self._staging[ticket]
        if event is not None:
            event.set()

    def assigned_work(self, request_id):
        head = self._ready_head()
        assignment = self.client.ticket_work(actor=self.actor, actor_script=self.script,
                                             request_id=request_id, head_hash=head)
        job = prepare_native_ticket(assignment)
        work = {key: assignment[key] for key in ("request_id", "ticket", "start", "work_id",
                                                 "target_numerator", "target_denominator")}
        work.update(genesis=self.client.genesis, miner_script=self.script,
                    length=str(int(job["end"]) - int(job["start"])))
        return work, job

    def compute(self, request_id, run_job):
        """Run the owned worker and durably hand off the complete report."""
        work, job = self.assigned_work(request_id)
        self._announce("computing", work)
        computed = run_job(job)
        body = validate_computed_report(computed, work)
        if body["policy_sha256"] != job["threshold_policy"]["sha256"]:
            raise ValueError("Engine used a different threshold policy")
        entry = self.outbox.put(work, computed)
        self._announce("computed", work, entry["report_root"])
        return entry

    def stage_planned(self, anchor, round_index, run_job):
        """Compute once and stage the same signed commitment after a restart."""
        assignment = self.client.observe_planned_work(anchor, self.script, round_index, engine_contract=True)
        work, root = self.compute_planned(assignment, run_job)
        return self.publish_planned(anchor, round_index, work, root)

    def _start_target(self, assignment):
        targets = getattr(self.client, "ticket_targets", None)
        if not targets or "assigned_ticket" not in assignment:
            return None
        end = signed_ticket_hour(self.client.genesis, assignment["assigned_ticket"])
        return None if end is None else ticket_target(targets, end - reserved_seconds_until(self.client.genesis, end))

    def compute_planned(self, assignment, run_job, on_native_finished=None):
        """Seal and retain a verified planned ticket before any network publication."""
        begun = self._start_target(assignment)
        if begun is not None:
            # The engine counts the Golds on the screen while it computes: with the target that judges this ticket, the
            # one of its start, not the one of the present block (bench lot158c, 31 Dec 2026: 1 too many, 14 missing).
            begun = Fraction(begun, 65536)
            assignment = dict(assignment, target_numerator=str(begun.numerator), target_denominator=str(begun.denominator))
        job = prepare_native_ticket(dict(assignment, state="assigned"))
        request, ticket = assignment["request_id"], assignment["ticket"]
        work = dict(genesis=self.client.genesis, request_id=request, ticket=ticket,
                    start=job["start"], length=str(int(job["end"]) - int(job["start"])), work_id=request,
                    target_numerator=assignment["target_numerator"], target_denominator=assignment["target_denominator"])
        display_work = dict(work, range=assignment.get("range"))
        if "publication_quote" in assignment:
            display_work["publication_quote"] = assignment["publication_quote"]
        saved = self._planned_report_path(ticket)
        retained = saved.is_file()
        if retained:
            sealed, body = self._retained_report(ticket)
        else:
            self._announce("computing", display_work)
            # The owned engine runner reads this to stop when the issuer gives the ticket back.
            self._hour_ends.value = assignment.get(TICKET_HOUR_ENDS)
            try:
                computed = run_job(job)
            finally:
                self._hour_ends.value = None
            if on_native_finished is not None:
                on_native_finished()
            # The target of the start of this ticket judges all its gaps, until each is paid (ticket_start_target.py).
            # Core's own answer, read at the end: a block could arrive while the reservation was signed.
            told = self._start_target(assignment)
            if told is None:
                # Before that rule a block pays with its own target. When it fell since this ticket began, a gap just
                # under the ticket's is a Gold: judged with the older one it was paid neither as a Gold nor as a rosette
                # (bench zero-doublon78, 23 Dec 2026: 29.618 found at 29.7, its report taken at 29.5).
                told = getattr(self.client, "gold_target_q16", None)
                if type(told) is not int or Fraction(told, 65536) >= Fraction(int(work["target_numerator"]),
                                                                              int(work["target_denominator"])):
                    told = None
            if told is not None:
                now = Fraction(told, 65536)
                work.update(target_numerator=str(now.numerator), target_denominator=str(now.denominator))
            sealed = seal_report(computed, work)
            body = sealed["body"]
        if (any(body[key] != work[key] for key in ("genesis", "request_id", "ticket"))
                or body["issue_context"] != request
                or body["computed"]["start"] != job["start"] or body["computed"]["end"] != job["end"]
                or body["computed"]["policy_sha256"] != job["threshold_policy"]["sha256"]):
            raise ValueError("Retained planned report differs from its engine contract")
        if not retained:
            saved.parent.mkdir(parents=True, exist_ok=True)
            try:
                atomic_bytes(saved, canonical_bytes(sealed) + b"\n", replace=False)
            except FileExistsError:
                # Reuse the nonce of the report published by the first writer.
                committed, committed_body = self._retained_report(ticket)
                kept = ("commitment_nonce", "target_numerator", "target_denominator")  # the first writer's
                if committed_body != {**body, **{key: committed_body[key] for key in kept}}:
                    raise ValueError("Concurrent computation differs from the retained planned report")
                sealed, body = committed, committed_body
            self.note_completed_computation()
        root = sealed["report_root"]
        display_work.update({key: body[key] for key in ("target_numerator", "target_denominator")})
        self._announce("computed", display_work, root)
        if "early_audit" in assignment:
            display_work["early_audit"] = assignment["early_audit"]
        if "assigned_ticket" in assignment:
            display_work.update(assigned_ticket=assignment["assigned_ticket"], issued_round=assignment["issued_round"])
        if "audit_reissue" in assignment:
            display_work["audit_reissue"] = assignment["audit_reissue"]
        return display_work, root

    def publish_planned(self, anchor, round_index, work, root, *, announce=True):
        request, ticket = work["request_id"], work["ticket"]
        intent = planned_report_intent(self.client.genesis, anchor, int(work["range"]), root, self.script)
        signature = self.sign(intent.challenge)

        def stage():
            head = self._ready_head()
            return self.client.planned_work(anchor, self.script, round_index, head, report_root=root,
                                            signature=signature, stage_report=True)

        try:
            receipt = stage()
        except WorkServiceUnavailable:
            receipt = stage()
        if receipt["request_id"] != request or receipt["ticket"] != ticket:
            raise WorkConnectionError("Planned report receipt differs from the local computation")
        self._report_staged(ticket)
        if announce:
            self._announce("staged", work, root)
        return {"request_id": request, "report_root": root, "report_id": receipt["report_id"]}

    @contextmanager
    def _audit_sender(self, stopping, audit_handoff):
        replay_cancelled = Event()

        def replay_stopping():
            return replay_cancelled.is_set() or stopping()

        def replay():
            while not replay_stopping():
                audit_handoff.replay_pending_replies(replay_stopping)
                replay_cancelled.wait(2.0)

        def deliver(send):
            if stopping():
                return
            try:
                send()
            except (OSError, ValueError, SubprocessError, WorkConnectionError):
                if self.on_publication_wait is not None:
                    self.on_publication_wait("Gold audit answer retained. Waiting to retry delivery.")

        pending = deque()
        # A refused answer is sent again for a minute. It waits on its own: it never holds the ticket loop
        # (17 Dec 2026: the GPU stopped up to two minutes between two tickets) nor the answers after it.
        # A slow retained answer must not hold reports behind it across several blocks.
        wake = getattr(audit_handoff, "rebind_wake", None)
        follow = isinstance(wake, Event) and getattr(audit_handoff, "autonomous", None) is not None

        def follow_reports():
            while not replay_stopping():
                wake.wait(2.0)
                wake.clear()
                if not replay_stopping():
                    audit_handoff.rebind_held_reports(replay_stopping)

        with ThreadPoolExecutor(max_workers=1 + int(follow) + 2 * AUDIT_SLOTS_PER_TICKET) as sender:
            recovery = sender.submit(replay)
            if follow:
                reports = sender.submit(follow_reports)

            def submit(send):
                while pending and pending[0].done():
                    pending.popleft().result()
                pending.append(sender.submit(deliver, send))

            try:
                yield submit
                for reply in pending:
                    reply.result()
                if self.draining() and not stopping():
                    # Stop after this ticket: a refused answer is sent again for a minute before the worker leaves,
                    # as the replay thread would have done (Fable audit, S5). Kept on disk if it still fails.
                    answers = self.outbox.root / "compact-audit-answers"
                    until = monotonic() + 60.0
                    while not stopping() and monotonic() < until and any(answers.glob("*-*.json")):
                        audit_handoff.replay_pending_replies(stopping)
                        replay_cancelled.wait(2.0)
            finally:
                replay_cancelled.set()
                if follow:
                    wake.set()
                    reports.result()
                recovery.result()

    def stream_gold_plans(self, initial_anchor, first_round, run_job, stopping, *, audit_handoff, publish_report,
                          observe_plan=None, prepare_during_search=None):
        with self._audit_sender(stopping, audit_handoff) as submit_audit:
            self._stream_gold_plans(initial_anchor, first_round, run_job, stopping,
                                    audit_handoff=audit_handoff, publish_report=publish_report,
                                    observe_plan=observe_plan, submit_audit=submit_audit,
                                    prepare_during_search=prepare_during_search)

    def _stop_draining_now(self):
        with self._drain_gate:
            self._drain_stop = True

    def _full_hour(self):
        """The end of a ticket whose own end is not known: one reserved now."""
        return monotonic() + reserved_seconds(self.client.genesis, time())

    def _holds_two_tickets(self, round_index):
        """Whether this card may reserve its next ticket while it computes this one (LightWorkClient.ticket_worker)."""
        number = getattr(self.client, "ticket_worker", None)
        return callable(number) and number(round_index) != number(round_index + 1)

    def _ahead_of_the_card(self, anchor, number):
        """The next ticket, reserved while this one is computed. It is owed once its own calculation begins: stop after
        this ticket leaves it, and its hour runs out or the card resumes it after a restart."""
        return (self._cursor is not None and self._cursor[0] == anchor and number > self._cursor[1]
                and self._holds_two_tickets(self._cursor[1]))

    def _reservation(self, planned):
        return SelfReservation.from_lease(self.client.genesis, planned["request_id"], int(planned["range"]), self.script,
                                          planned["assigned_ticket"])

    def _lost_ahead(self, planned, local_rounds):
        """Did another miner reserve this ticket held ahead first? Asked while the present one is still computed."""
        try:
            piece = self._reservation(planned)
            if not self.client.ticket_taken(piece):
                return False
        except (AttributeError, KeyError, OSError, TypeError, ValueError, WorkConnectionError):
            return False  # any doubt: _watch_ticket asks again once that ticket has begun
        if not local_rounds:
            self.client.leave_ticket(piece)
        return True

    def _already_computed(self, planned, in_hand):
        return planned["ticket"] == in_hand["ticket"] or self._planned_report_path(planned["ticket"]).is_file()

    def _drain_refuses(self, anchor, *, replay=False, next_ticket=False, draining=None):
        """Under drain, whether the gate refuses an ask: allowed only to replay a retained local report, or while a
        ticket reserved before the request is still to compute (for the next ticket: another one than the one in
        hand). draining: the flag as the caller read it once (Fable audit 7, S1)."""
        if not (self.draining() if draining is None else draining):
            return False
        with self._drain_gate:
            return self._drain_stop or not (replay or self._owed_on(anchor, self._in_hand if next_ticket else None))

    def _owed_on(self, anchor, besides=None):
        now = monotonic()
        return any(key[0] == anchor and key != besides and until > now for key, until in self._owed.items())

    def _drain_closed(self):
        """Stop after this ticket: nothing reserved before the request is left to compute, take no new ticket or
        audit. The reports already computed are still published (_drain_finished)."""
        if not self.draining():
            return False
        with self._drain_gate:
            return self._drain_stop or self._cursor is None or not self._owed_on(self._cursor[0])

    def _drain_finished(self):
        """Closed, and no computed report of the current plan waits for its publication (Fable audit 6, B2)."""
        if not self._drain_closed():
            return False
        with self._drain_gate:
            now = monotonic()
            return (self._drain_stop or self._cursor is None
                    or not any(key[0] == self._cursor[0] and held[2] > now for key, held in self._unpublished.items()))

    def _join_set_aside(self, stopping):
        """A drained loop waits for the reports set aside (each bounded by its hour E) before leaving."""
        for aside in list(self._aside_threads):
            while aside.is_alive() and not stopping():
                aside.join(0.25)

    def _stream_gold_plans(self, initial_anchor, first_round, run_job, stopping, *, audit_handoff, publish_report,
                           observe_plan, submit_audit, prepare_during_search=None):
        idle = 1.0
        observed_computations = self._completed_computations
        waiting_on = None
        owed_until = None
        head_moves = getattr(self.client, "head_moves", None)
        while not stopping() and not self._drain_finished():
            seen = head_moves() if callable(head_moves) else None
            seen = seen if type(seen) is int else None  # a client without pushed heads waits as before
            if self.draining():
                # A ticket reserved before the drain is computed even through an outage: retried like any ticket,
                # within its hour. Stop now still ends everything at once.
                owed_until = owed_until or self._full_hour() + 300
                if monotonic() > owed_until:
                    self._stop_draining_now()
                    break
            head = None
            try:
                status = self.client.status()
                observed_at = monotonic()
                if not status["ready"]:
                    raise WorkServiceUnavailable("The Gold network is synchronizing")
                head = status["head_hash"]
                if "ticket_plan" not in status:
                    raise WorkServiceUnavailable("The active Gold ticket plan is unavailable")
                if observe_plan is not None:
                    observe_plan(status)
                anchor = status["ticket_plan"]["anchor"]
                self.stream_planned(anchor, first_round if anchor == initial_anchor else 0, run_job, stopping,
                                    audit_handoff=audit_handoff, publish_report=publish_report, follow_gold_plan=True,
                                    round_limit=status.get("ticket_work_rounds", status.get("ticket_plan_rounds")),
                                    observe_plan=observe_plan, submit_audit=submit_audit,
                                     prepare_during_search=prepare_during_search, initial_status=(status, observed_at))
                waiting_on = None
                continue
            except WorkPlanChanged:
                waiting_on = None
                continue
            except DrainComplete:
                break
            except (WorkNotAssigned, WorkServiceUnavailable) as error:
                if self.draining() and isinstance(error, TicketHourOver):
                    self._stop_draining_now()  # the hour of the owed ticket is over: nothing is owed any more
                    break
                # Absence from the current roster affects tickets only. A
                # registered signer can still serve the live audit backlog.
                audit = None
                if head is not None and audit_handoff is not None and not self.draining():
                    if isinstance(error, WorkIdentityFull):
                        # A fifth GPU of the identity does not mine at all: no audit either while it waits for a place.
                        # The reports it computed before are still followed.
                        audit_handoff.follow_own_reports(stopping, head)
                    else:
                        audit = audit_handoff.try_one(stopping, head)
                if audit is not None and not stopping():
                    audit_handoff.compute(audit, submit=submit_audit)
                    waiting_on = None
                    continue
                if self._completed_computations != observed_computations:
                    # A completed computation ends the previous wait, even if the next refusal is identical.
                    observed_computations = self._completed_computations
                    idle = 1.0
                    waiting_on = None
                if (isinstance(error, WorkNotAssigned) and self.on_unassigned is not None
                        and waiting_on != anchor and not stopping()):
                    self.on_unassigned(str(error))
                    waiting_on = anchor
                elif isinstance(error, WorkServiceUnavailable) and self.on_unassigned is not None and not stopping():
                    reason = work_service_reason(error)
                    if idle >= 4.0 and reason != waiting_on:
                        self.on_unassigned(reason)
                        waiting_on = reason
            if seen is None:
                _wait_to_retry(idle, stopping)
            elif _wait_to_retry(idle, stopping, lambda wait: self.client.wait_head_move(seen, wait)):
                idle = 1.0  # a new block ends the wait at once: its tickets and audits are asked for now
                continue
            idle = min(RETRY_CEILING_SECONDS, idle * 2)
        if self.draining():
            # Every drained exit, not only the end of one plan's stream (Fable audit 6, S1).
            self._join_set_aside(stopping)

    def stream_planned(self, anchor, first_round, run_job, stopping, *, audit_handoff=None, publish_report=None,
                       follow_gold_plan=False, round_limit=None, observe_plan=None, submit_audit=None,
                       prepare_during_search=None, initial_status=None):
        """Prepare the next ticket and publish retained work while the GPU is busy."""
        name = (f"planned-work-cursor-{anchor}.json" if follow_gold_plan and anchor != self.client.genesis
                else "planned-work-cursor.json")
        cursor = self.outbox.root / name
        identity = {"genesis": self.client.genesis, "anchor": anchor, "actor": self.script}
        round_index = first_round
        if cursor.is_file():
            with cursor.open("rb") as stream:
                saved = json.loads(stream.read(4097))
            if any(saved.get(key) != value for key, value in identity.items()):
                raise ValueError("Planned work cursor belongs to a different lane")
            round_index = saved["round"]
        if type(round_index) is not int or not first_round <= round_index < 2**32:
            raise ValueError("Invalid planned work cursor")
        self._cursor = (anchor, round_index)  # before any refusal: a drain on another plan closes (Fable audit 4, S2)
        if round_limit is not None and round_index >= round_limit:
            raise WorkNotAssigned(f"All {round_limit} rounds are finished. Waiting for the next Gold plan")
        if publish_report is None:
            publish_report = self.publish_planned

        plan_requirement = {"require_active_gold_plan": True} if follow_gold_plan else {}
        if follow_gold_plan:
            plan_requirement["ticket_signer"] = self.sign
            plan_requirement["route_root"] = self._work_route_root

        # A Full Node normally asks its own store for the next unclaimed range. A restart
        # between sealing and publication is a replay, not a new draw. Keep the exact
        # signed proof alongside the local round until its publication cursor advances.
        local_rounds = (follow_gold_plan and getattr(self.client, "door_dialogue", None) is False
                        and rules_for(self.client.genesis).report_audits_from)

        own_tickets = (follow_gold_plan and rules_for(self.client.genesis).self_reservation
                       and rules_for(self.client.genesis).report_audits_from)

        def proof_path(number):
            return self._work_route_root / f"self-{number}.json"

        def retained_piece(number):
            if not local_rounds:
                return None
            try:
                with proof_path(number).open("rb") as stream:
                    saved = json.loads(stream.read(4097))
                if (type(saved) is not dict or saved.get("lane") != identity
                        or saved.get("round") != number):
                    return None
                piece = SelfReservation.from_wire(saved.get("reservation"))
                lease = piece.lease_wire()
            except FileNotFoundError:
                return None
            except (ValueError, RecursionError):
                # Only a replay hint. Ask the node again and keep the sealed work.
                if self.on_publication_wait is not None:
                    self.on_publication_wait("Saved ticket unreadable. Checking with the node.")
                return None
            if (piece.genesis != self.client.genesis or piece.owner != self.script
                    # Under the rule of the four GPUs the number is a place, no longer this card's own.
                    or (piece.worker % AHEAD_WORKERS != getattr(self.client, "worker", 0) % AHEAD_WORKERS
                        and not four_cards(piece.genesis, piece.issued))
                    or piece.request != lane_request(piece.genesis, anchor, piece.range)
                    or time() >= piece.deadline
                    or not self._planned_report_path(piece.ticket_hex()).is_file()):
                return None
            if piece.issued > time() + SKEW:
                raise WorkServiceUnavailable("Local clock precedes the retained ticket's signed hour")
            return lease, piece.ticket_hex()

        def same_or_newer(issued, block, height):
            original, minimum = issued
            if block == original:
                return minimum is None or height == minimum
            return type(minimum) is int and type(height) is int and height > minimum

        def observe(number, *, issued=None, **observation):
            retained = retained_piece(number)
            asked_under_drain = self.draining()  # read once (Fable audit 7, S1)
            ahead = self._ahead_of_the_card(anchor, number)
            if ahead and asked_under_drain:
                raise DrainComplete("Stopping after the current ticket: no new ticket is asked")
            if asked_under_drain and retained is None:
                with self._drain_gate:
                    held = self._unpublished.get((anchor, number))
                if held is not None and held[2] > monotonic():
                    # A computed report waiting for its publication: handed over from what this miner holds, as a
                    # receipt handle; asking the node again could draw a new ticket (Fable audit 7, B1).
                    return held[0], held[1]
            if self._drain_refuses(anchor, replay=retained is not None, draining=asked_under_drain):
                raise DrainComplete("Stopping after the current ticket: no new ticket is asked")
            if retained is not None:
                observation["assigned_ticket"] = retained[0]
            height = None

            def check_head(status):
                # Bind the successful observation to this ticket, even after a retry.
                nonlocal height
                height = status.get("head_height")
                if issued is not None and not same_or_newer(issued, status["head_hash"], height):
                    raise WorkHeadChanged("The peer has not confirmed the ticket's issuing head")

            head, planned = self.client.observe_planned_work(
                anchor, self.script, number, include_head=True, check_head=check_head,
                engine_contract=True, **plan_requirement, **observation)
            if retained is not None and (planned.get("assigned_ticket"), planned.get("ticket")) != retained:
                raise WorkServiceUnavailable("Expected the retained ticket for publication")
            planned = with_ticket_hour(planned, self.client.genesis)
            ticket = planned.get("ticket")
            with self._drain_gate:
                key = (anchor, ticket)
                if (ticket is not None and not ahead and key not in self._done and key not in self._owed
                        and key != self._in_hand):
                    if asked_under_drain and retained is None:
                        # Drawn by an ask sent after the request: never computed (Fable audit 6, B1). The network
                        # cannot take a reservation back yet (lot 143); its hour simply runs out.
                        self._drain_stop = True
                        raise DrainComplete("Stopping after the current ticket: a ticket drawn after it is left")
                    until = planned.get(TICKET_HOUR_ENDS)
                    self._owed[key] = until if isinstance(until, (int, float)) else self._full_hour()
                    while len(self._owed) > 8:  # an answer never computed (replaced, plan closed) is not kept forever
                        self._owed.pop(next(iter(self._owed)))
            return (head, height), planned

        def finish_round(number):
            atomic_bytes(cursor, canonical_bytes({**identity, "round": number + 1}) + b"\n")
            with self._drain_gate:
                self._unpublished.pop((anchor, number), None)
            if local_rounds:
                # Only a replay pointer. The signed report and its generations remain intact.
                try:
                    proof_path(number).unlink(missing_ok=True)
                except OSError:
                    pass  # The committed cursor already skips this round.

        def still_assigned(number, work, issued):
            # A different ticket on a lagging peer does not invalidate this report.
            if self.draining():
                return True  # under drain nothing is asked: an ask may draw a new ticket (Fable audit 6, S2)
            try:
                (block, height), current = observe(number, issued=issued)
                if current["ticket"] == work["ticket"] or not same_or_newer(issued, block, height):
                    return True
                # Confirm only a disputed quote, at its own block on the same plan.
                status = self.client.status()
                return (not status["ready"] or status["head_hash"] != block
                        or status["ticket_plan"]["anchor"] != anchor
                        or (height is not None and status["head_height"] != height))
            except (KeyError, OSError, TypeError, ValueError, SubprocessError, WorkConnectionError, DrainComplete):
                return True

        def tell(message):
            if self.on_publication_wait is not None:
                self.on_publication_wait(message)

        def attempt_report(number, work, root, hour_ends, next_delay):
            # Local only, never add a deadline to a signed report or to the native input.
            self._hour_ends.value = hour_ends
            self._hour_ends.next_wait = next_delay * 1.15 + 0.25
            try:
                publish_report(anchor, number, work, root, announce=False)
            finally:
                self._hour_ends.value = None
                self._hour_ends.next_wait = 0

        def signed_hour_over(work, hour_ends):
            # A sealed report may outlive its lease while another node previews the work.
            # Neither a reconnect nor a background retry extends a self reservation.
            if not follow_gold_plan or "assigned_ticket" not in work:
                return False
            deadline = signed_ticket_hour(self.client.genesis, work["assigned_ticket"])
            return deadline is not None and (monotonic() >= hour_ends or time() >= deadline)

        def retry_aside(number, work, root, hour_ends):
            """Keep offering a report set aside, without holding the queue, until its hour E.

            Its own daemon thread: it outlives this plan's stream (a new plan does not end it), only the
            miner's stop or the hour E does. The report stays on the disk in every case.
            """
            delay = 1.0
            while not stopping():
                pause = delay * uniform(0.85, 1.15)
                for _ in range(max(1, round(pause / 0.25))):
                    if stopping():
                        return
                    sleep(min(pause, 0.25))
                try:
                    if monotonic() >= hour_ends or signed_hour_over(work, hour_ends):
                        tell(REPORT_FILED)
                        return
                    attempt_report(number, work, root, hour_ends, min(delay * 2, SET_ASIDE_RETRY_CEILING_SECONDS))
                except (WorkPlanInactive, WorkPlanChanged):
                    tell("The work plan changed or closed. The unpublished report remains on disk.")
                    return
                except WorkRoundAlreadyAudited:
                    return  # its range is settled or closed in a block: nothing is left to offer
                except (KeyError, OSError, TypeError, ValueError, SubprocessError, WorkConnectionError):
                    if monotonic() >= hour_ends:
                        tell(REPORT_FILED)
                        return
                    delay = min(delay * 2, SET_ASIDE_RETRY_CEILING_SECONDS)
                else:
                    tell(REPORT_PUBLISHED_LATE)
                    return

        def publish(previous, number, work, root, set_aside, hour_ends, issued, staged):
            try:
                return hand_over(previous, number, work, root, set_aside, hour_ends, issued)
            finally:
                # Published, set aside, filed or stopped: the loop no longer waits for this report to be staged.
                self._report_staged(work["ticket"], staged)

        def hand_over(previous, number, work, root, set_aside, hour_ends, issued):
            if previous is not None and not previous.result():
                return False
            delay = 0.5
            first_attempt = last_check = monotonic()
            # Only an hour the issuer fixed is kept in the retained report (for its audit offers).
            hour_kept = hour_ends is None

            def keep_hour():
                nonlocal hour_kept
                if not hour_kept:
                    try:
                        hour_kept = self._remember_ticket_hour(work["request_id"], hour_ends)
                    except (AttributeError, KeyError, OSError, TypeError, ValueError):
                        pass  # the publication never waits for it; tried again at the next attempt

            # Hour E as the issuer fixed it; an older issuer sends none: a whole one from now.
            if hour_ends is None:
                hour_ends = first_attempt + reserved_seconds(self.client.genesis, time())
            while True:
                # A head check or the retry wait can cross the issuer's original hour.
                if monotonic() >= hour_ends:
                    tell(REPORT_NOT_DELIVERED)
                    finish_round(number)
                    return True
                if set_aside.is_set():
                    # The GPU needs this place in the queue. A report can hold a Gold: it is never
                    # dropped before its hour E. It is retried in the background, and the queue goes on.
                    tell(REPORT_SET_ASIDE)
                    aside = Thread(target=retry_aside, args=(number, work, root, hour_ends), daemon=True,
                                   name=f"report-set-aside-{number}")
                    aside.start()
                    self._aside_threads = [t for t in self._aside_threads if t.is_alive()] + [aside]
                    finish_round(number)
                    return True
                try:
                    if signed_hour_over(work, hour_ends):
                        tell(REPORT_NOT_DELIVERED)
                        finish_round(number)
                        return True
                    attempt_report(number, work, root, hour_ends, delay)
                except WorkPlanInactive as error:
                    if not follow_gold_plan:
                        raise
                    raise WorkPlanChanged("The ticket finished after its plan closed") from error
                except WorkPlanChanged:
                    raise
                except WorkRoundAlreadyAudited:
                    finish_round(number)  # its range is settled or closed in a block: nothing is left to send
                    return True
                except (KeyError, OSError, TypeError, ValueError, SubprocessError, WorkConnectionError) as error:
                    if not follow_gold_plan:
                        raise
                    keep_hour()
                    if monotonic() >= hour_ends:
                        # Past its hour E, the network has given this ticket to another miner by now.
                        # The report stays on the disk and mining goes on.
                        tell(REPORT_NOT_DELIVERED)
                        finish_round(number)
                        return True
                    if monotonic() - last_check >= ASSIGNMENT_CHECK_SECONDS:
                        # The ticket can be given out again while its report waits, as when its issuer
                        # stopped at an old block. Retrying a report that can no longer count would
                        # hold every later report and stop the GPU. Start again from this round.
                        last_check = monotonic()
                        if not still_assigned(number, work, issued):
                            raise WorkPlanChanged("The ticket of this round was given out again")
                        if monotonic() >= hour_ends:
                            continue
                    if delay == 0.5 and self.on_publication_wait is not None:
                        self.on_publication_wait(str(error) if isinstance(error, GoldProofPending)
                                                 else "Gold report retained. Waiting to retry publication.")
                    pause = delay * uniform(0.85, 1.15)
                    for _ in range(max(1, round(pause / 0.05))):
                        if set_aside.wait(min(pause, 0.05)) or audit_cancelled.is_set():
                            break
                    if stopping() or audit_cancelled.is_set():
                        return False
                    delay = min(delay * 2, 8.0)
                else:
                    keep_hour()
                    finish_round(number)
                    return True

        with (
            ThreadPoolExecutor(max_workers=2 if audit_handoff else 1) as network,
            ThreadPoolExecutor(max_workers=1) as publisher,
            ExitStack() as lifetime,
        ):
            if submit_audit is None and follow_gold_plan and audit_handoff is not None:
                submit_audit = lifetime.enter_context(self._audit_sender(stopping, audit_handoff))
            # An audit answer leaves as soon as it is computed, never at the end of the ticket: no audit is
            # reserved, so a held answer loses to a faster miner and its report is settled without it
            # (17 Dec 2026, blocks 58 to 63).
            audit_network = (lifetime.enter_context(ThreadPoolExecutor(max_workers=1))
                             if follow_gold_plan and audit_handoff is not None else network)
            audit_cancelled = Event()
            lifetime.callback(audit_cancelled.set)
            # Stops only the background audit search (drain): publication keeps audit_cancelled (Fable audit, B1).
            audit_take_stopped = Event()
            lifetime.callback(audit_take_stopped.set)
            pending = deque()
            asides = {}
            prepared_audit = None
            extra_looks = []  # one per ticket: the looks that go on once the card holds audits (look_during_search)
            # Autonomous audits are requested as the search starts.
            early_lookup = None
            if stopping() or self._drain_finished():
                return
            observation = {}
            if initial_status is not None:
                status, observed_at = initial_status
                if monotonic() - observed_at <= HANDOFF_HEAD_FRESH_SECONDS:
                    observation["initial_status"] = status
            try:
                assignment_head, assignment = observe(round_index, **observation)
            except WorkRoundAlreadyAudited:
                if not follow_gold_plan:
                    raise
                if not stopping():
                    finish_round(round_index)
                return

            def audit_stopping():
                # Stop after this ticket: no audit is taken from the moment it is asked; those already taken come back.
                return audit_take_stopped.is_set() or audit_cancelled.is_set() or stopping() or self.draining()

            def prefetch_audits(*, asked=False, take=None):
                if follow_gold_plan and not asked:
                    # The card asks for its own next batch when the ticket starts.
                    audit_handoff.withdraw_lookup()
                return audit_network.submit(audit_handoff.prepare_audits, audit_stopping, AUDIT_SLOTS_PER_TICKET,
                                            *(() if take is None else (take,)))

            def refresh_assignment(head, planned, number):
                status = None
                if follow_gold_plan:
                    status = self.client.status()
                    if not status["ready"] or "ticket_plan" not in status:
                        raise WorkServiceUnavailable("The active Gold ticket plan is unavailable")
                    if status["ticket_plan"]["anchor"] != anchor:
                        raise WorkPlanChanged("The active Gold ticket plan changed")
                    current_head = status["head_hash"]
                else:
                    current_head = self._ready_head()
                if head[0] != current_head:
                    observation = {"initial_status": status} if status is not None else {}
                    head, planned = observe(number, **observation)
                return head, planned, status

            def after_staging(staged, head, planned, status):
                """The next ticket once the report just handed over is staged, or the same one after the wait.

                A report the node does not stage within STAGED_WAIT_SECONDS changes nothing: the loop goes on
                as before (it replays the ticket and serves audits meanwhile), so a refused report never holds it.
                """
                deadline = monotonic() + STAGED_WAIT_SECONDS
                while not staged.wait(0.02):
                    if stopping() or audit_cancelled.is_set() or monotonic() >= deadline:
                        return head, planned, status
                return refresh_assignment(*observe(round_index), round_index)

            def expired_lease(planned):
                proof = planned.get("assigned_ticket")
                if proof is None:
                    return False
                encoded = canonical_hex(proof)
                accepted_time = planned.get("work_lease_time")
                if accepted_time is not None and (type(accepted_time) is not int or accepted_time < 0
                        or epoch_lease_reference(proof) is None):
                    raise WorkServiceUnavailable("Invalid native Work clock for the signed ticket")
                now = time() if accepted_time is None else accepted_time
                return (len(encoded) <= 8 or int.from_bytes(encoded[:8], "little") <= now
                        or ticket_hour_over(planned))

            def run_audits(prepared):
                """How many were refused: another miner had begun them, or their search could not be kept."""
                refused = 0
                take = None
                for index, audit in enumerate(prepared):
                    if stopping():
                        break
                    options = {} if submit_audit is None else {"submit": submit_audit}
                    # Read the second audit's decision before starting the third.
                    declined = take is not None and take.result() is False
                    take = None  # not behind a look still in an exchange: the card would wait for it on that thread
                    if (index + 1 < len(prepared) and hasattr(audit_handoff, "take_following")
                            and all(look.done() for look in extra_looks)):
                        take = audit_network.submit(audit_handoff.take_following, prepared[index + 1])
                    if declined or audit_handoff.compute(audit, **options) is False:
                        refused += 1
                return refused

            def lookup_for_this_ticket():
                """The relay lookup this ticket must hear back from before it starts, or None."""
                nonlocal early_lookup
                request, early_lookup = early_lookup, None
                if request is not None and monotonic() - request.asked_at <= AUDIT_LOOKUP_WAIT_SECONDS:
                    # Reuse a recent lookup while it is still fresh.
                    return request
                return audit_handoff.request_lookup(min_interval=AUDIT_LOOKUP_INTERVAL_SECONDS)

            def run_prepared_audits():
                """The audits owed before this ticket. One that another miner had begun is replaced at once by another
                one (WIZZ, 21 Dec 2026: the ticket started without it, reports waiting), a few times at most.
                True when there were some."""
                missing = run_audit_round()
                found = missing is not None
                for _ in range(AUDIT_REPLACEMENT_ROUNDS):
                    if not missing or not follow_gold_plan or stopping() or self.draining():
                        break
                    missing = run_audit_round(missing)
                found = run_extra_audits() or found
                if (follow_gold_plan and prepared_audit is None and missing is not None
                        and not stopping() and not self.draining()):
                    start_next_lookup()
                return found

            def run_extra_audits():
                """The audits taken during the search beyond the first ones. True when there were some. A look still
                in an exchange as the ticket ends is not waited for: its audits run after the next ticket. One audit at a
                time: they are all held already, and take_following would wait behind the next background lookup."""
                ran = False
                for look in list(extra_looks):
                    while not look.cancel() and self.draining() and not look.done() and not stopping():
                        sleep(0.05)  # nothing taken is left behind when the worker leaves
                    if not look.done() and not wait_futures((look,), timeout=0.05).done:
                        continue
                    extra_looks.remove(look)
                    audits = () if look.cancelled() else look.result()
                    try:
                        for audit in audits:
                            ran = True
                            run_audits((audit,))
                    finally:  # all of them: one left out by an error is offered again to this card
                        audit_handoff.extra_done(audits)
                return ran

            def start_next_lookup():
                nonlocal prepared_audit
                prepared_audit = prefetch_audits()

            def run_audit_round(replace=None):
                """One lookup and its audits: how many were refused, None when nothing was found."""
                nonlocal prepared_audit
                # Audits and the next ticket were asked for during the search already: the card goes on now, and computes
                # after its next ticket the audits that come meanwhile.
                next_in_hand = round_index > first_round and self._holds_two_tickets(round_index)
                if follow_gold_plan and not stopping() and not self.draining():
                    # A ticket never starts on a guess: the background lookup backs off up to a
                    # minute, so the relays are asked again before each ticket, even just after a
                    # restart. An audit they hold then runs before this ticket, not after it.
                    request = lookup_for_this_ticket() if replace is None else audit_handoff.request_lookup()
                    if request is not None:
                        if prepared_audit is None:
                            prepared_audit = prefetch_audits(asked=True, take=replace)
                        # A lookup that finds audits completes the future instead of `finished`.
                        prepared_audit.add_done_callback(lambda _: request.finished.set())
                        deadline = min(monotonic() + (0 if next_in_hand else CARD_WAIT_SECONDS),
                                       request.asked_at + (AUDIT_LOOKUP_WAIT_SECONDS if replace is None
                                                           else AUDIT_REPLACEMENT_WAIT_SECONDS))
                        while not request.finished.wait(0.05) and not stopping() and monotonic() < deadline:
                            pass
                if prepared_audit is None:
                    return None
                if self.draining():
                    # No new audit from the request on, even while an owed ticket computes (Fable audit 7, S3).
                    # The background search takes nothing more: it returns at once, with the audits it had
                    # already taken, if any. Those are computed before the worker leaves, never left to expire.
                    audit_take_stopped.set()
                    while not prepared_audit.done() and not stopping():
                        sleep(0.05)
                while not prepared_audit.done():
                    # This request ends here: the next audits are asked for as the coming ticket starts. A take already
                    # being signed must run first (keeping its completed future through the ticket also stops the scan
                    # that rebinds reports on new heads), except when the next ticket is in hand: the card never
                    # waits, that one yes is kept (_keep_ahead).
                    if not follow_gold_plan or audit_handoff.withdraw_lookup() or stopping() or (
                            next_in_hand and getattr(audit_handoff, "autonomous", None) is not None):
                        return None
                    wait_futures((prepared_audit,), timeout=0.05)
                prepared = prepared_audit.result()
                prepared_audit = None
                if follow_gold_plan:
                    prepared = tuple(audit for audit in prepared
                                     if audit.expires_at is None or audit.expires_at > time())
                    if extra_looks and hasattr(audit_handoff, "still_wanted"):
                        prepared = audit_handoff.still_wanted(prepared, AUDIT_SLOTS_PER_TICKET)
                refused = run_audits(prepared)
                if not follow_gold_plan and prepared and not stopping() and not self.draining():
                    start_next_lookup()
                return refused if prepared else None

            def leaving(kind, error, trace):
                """Whatever ends this plan (a ticket past its hour, a new plan, an outage), the audits already taken are
                computed first: nobody else can take them meanwhile (Astra, 20 Dec 2026). Nothing new is taken."""
                nonlocal prepared_audit
                if stopping() or (error is not None and not isinstance(error, Exception)):
                    return
                audit_take_stopped.set()
                while prepared_audit is not None and not prepared_audit.done():
                    if audit_handoff.withdraw_lookup() or stopping():
                        prepared_audit = None
                        break
                    sleep(0.05)
                try:
                    if prepared_audit is not None:
                        taken, prepared_audit = prepared_audit.result(), None
                        taken = tuple(audit for audit in taken if audit.expires_at is None or audit.expires_at > time())
                        if extra_looks and hasattr(audit_handoff, "still_wanted"):
                            taken = audit_handoff.still_wanted(taken, AUDIT_SLOTS_PER_TICKET)
                        run_audits(taken)
                    while extra_looks and not stopping():
                        run_extra_audits()
                        if extra_looks:
                            sleep(0.05)  # audit_take_stopped ends the look under way
                except Exception:
                    if error is None:
                        raise  # else the first error stays the one the caller sees

            if follow_gold_plan and audit_handoff is not None:
                lifetime.push(leaving)

            def drain_publications(*, flush=False):
                while pending and (flush or pending[0].done() or len(pending) >= MAX_PENDING_REPORTS):
                    oldest = pending[0]
                    if oldest.done() or not follow_gold_plan:
                        asides.pop(oldest, None)
                        pending.popleft().result()
                        continue
                    if stopping():
                        return
                    if not flush:
                        # 7 December: one report that could not be published held four in the queue
                        # and stopped the GPU for 24 minutes. A report never stops the GPU: the oldest
                        # one is set aside on the disk (logged once) and the next ones go on.
                        asides[oldest].set()
                    if audit_handoff is not None:
                        run_prepared_audits()
                    audit_cancelled.wait(0.05)

            audited = False  # the audits owed before this ticket ran as soon as the last one ended
            first_round = round_index
            staged = None    # set once the node has the report of the ticket before this one
            while not stopping():
                next_round = round_index + 1
                if audit_handoff:
                    if follow_gold_plan and not audited:
                        run_prepared_audits()
                    elif follow_gold_plan:
                        run_extra_audits()
                    audited = False
                    if prepared_audit is None and not self.draining():
                        prepared_audit = prefetch_audits()
                if stopping():
                    break
                if (self._drain_closed() and self._holds_two_tickets(round_index)
                        and not self._planned_report_path(assignment["ticket"]).is_file()):
                    # Asked while the audits ran: the ticket reserved ahead has not begun, it is left.
                    if audit_handoff is not None:
                        run_prepared_audits()
                    break
                # A card that can hold two tickets asks for the next one as this one starts: every wait of the network
                # is then hidden behind this calculation (Alex, 23 Dec 2026). Otherwise near the end of it
                # (prepare_during_search), or after it: the node would answer with the ticket in hand.
                following = (_OnDemand(observe, next_round)
                             if round_limit is None or next_round < round_limit else None)
                if (follow_gold_plan and not self._planned_report_path(assignment["ticket"]).is_file()
                        and expired_lease(assignment)):
                    try:
                        assignment_head, assignment = observe(round_index)
                    except DrainComplete:
                        # Reports still waiting are published below, never abandoned (Fable audit 7, S2).
                        if audit_handoff is not None:
                            run_prepared_audits()
                        break
                    if expired_lease(assignment):
                        raise WorkServiceUnavailable("The signed Gold ticket lease expired before calculation")
                next_preparation = []
                final_validation = []
                searched = Event()

                def reserve_next(after=None, *, at_start=False):
                    """Ask for the next ticket in the background, once the report before this one is staged."""
                    if stopping() or self._drain_refuses(anchor, next_ticket=True):
                        return  # under drain, only a ticket reserved before the request is asked again

                    def prepare_next(future, number, searched=searched):
                        def over():
                            return searched.is_set() or stopping() or audit_cancelled.is_set() or self.draining()

                        while after is not None and not after.wait(0.1) and not over():
                            pass  # a report that cannot leave never holds the card at the end of its search
                        while True:
                            try:
                                head, planned = future.result()
                                if not at_start or not self._already_computed(planned, assignment):
                                    break
                            except WorkPlanChanged:
                                raise
                            except WorkServiceUnavailable:
                                if not at_start:
                                    raise
                            again = monotonic() + RESERVE_AGAIN_SECONDS
                            while monotonic() < again:
                                if over():
                                    raise WorkServiceUnavailable("No next ticket was reserved during this one")
                                searched.wait(0.2)
                            future = _OnDemand(observe, number)
                        return refresh_assignment(head, planned, number)

                    next_preparation.append(network.submit(prepare_next, following, next_round))

                def ask_again_if_useless():
                    """The ask made as this ticket started failed, or named a ticket already done."""
                    nonlocal following
                    if next_preparation and next_preparation[0].done():
                        early = next_preparation[0]
                        if early.exception() is not None or self._already_computed(early.result()[1], assignment):
                            next_preparation.clear()
                            final_validation.clear()
                            following = _OnDemand(observe, next_round)

                def replace_if_lost(held, searched=searched):
                    nonlocal following
                    if self._lost_ahead(held.result()[1], local_rounds) and not searched.is_set():
                        following = _OnDemand(observe, next_round)
                        reserve_next()
                        next_preparation[:-1] = []
                        final_validation.clear()

                def schedule_next():
                    nonlocal early_lookup
                    if stopping() or self._drain_refuses(anchor, next_ticket=True):
                        return
                    ask_again_if_useless()
                    if not next_preparation:
                        reserve_next()
                    elif next_preparation[0].done():
                        network.submit(replace_if_lost, next_preparation[0])
                    # Ask the relays for the next ticket's audits now too, while the GPU still
                    # searches, so that the answer is in when the next ticket is ready.
                    audit_handoff.ticket_ending = True  # an audit taken from now on is computed at once
                    if prepared_audit is None or not prepared_audit.done():
                        early_lookup = audit_handoff.request_lookup()
                    elif extra_looks and hasattr(audit_handoff, "look_again"):
                        audit_handoff.look_again()

                def start_closing_check(*, early=False):
                    if not next_preparation or final_validation or stopping():
                        return
                    preparation = next_preparation[0]
                    if early and (not preparation.done() or preparation.exception() is not None):
                        return

                    def validate():
                        head, planned, status = preparation.result()
                        checking_at = monotonic()
                        if status.get("gold_work_head_view") is not True or not self.client.confirm_work_head(head[0]):
                            head, planned, status = refresh_assignment(head, planned, next_round)
                        return head, planned, status, checking_at

                    final_validation.append(network.submit(validate))

                prefetch = (prepare_during_search(schedule_next, lambda: start_closing_check(early=True))
                            if (prepare_during_search is not None and follow_gold_plan and audit_handoff
                                and following and len(pending) + 1 < MAX_PENDING_REPORTS)
                            else nullcontext())
                piece = None
                if own_tickets:
                    try:
                        piece = self._reservation(assignment)
                    except (KeyError, TypeError, ValueError):
                        if local_rounds:
                            raise
                saved = self._planned_report_path(assignment["ticket"])
                # The next ticket and its audits are reserved as this one starts, for every miner and however long a
                # ticket takes (Alex, 23 Dec 2026): any wait stays behind the search.
                if follow_gold_plan and following is not None and self._holds_two_tickets(round_index):
                    reserve_next(staged, at_start=True)
                if (follow_gold_plan and prepared_audit is not None and not self.draining()
                        and getattr(audit_handoff, "autonomous", None) is not None):
                    if hasattr(audit_handoff, "search_begins"):
                        audit_handoff.search_begins()
                    early_lookup = audit_handoff.request_lookup()

                    def look_on(first=prepared_audit, searched=searched):
                        if not first.done() or first.exception() is not None or not first.result():
                            return ()
                        return audit_handoff.look_during_search(lambda: searched.is_set() or audit_stopping(),
                                                                first.result(), AUDIT_SLOTS_PER_TICKET)

                    # Behind the lookup above, on the same thread: it begins once that one holds audits.
                    extra_looks.append(audit_network.submit(look_on))
                with prefetch, self._watch_ticket(None if saved.is_file() else piece, saved):
                    if local_rounds:
                        self._work_route_root.mkdir(parents=True, exist_ok=True)
                        atomic_bytes(proof_path(round_index), canonical_bytes(dict(
                            lane=identity, round=round_index, reservation=piece.wire())) + b"\n")
                    key = (anchor, assignment.get("ticket"))
                    hour = assignment.get(TICKET_HOUR_ENDS)
                    with self._drain_gate:
                        self._in_hand = key
                        if key not in self._done:
                            self._owed.setdefault(key, hour if isinstance(hour, (int, float)) else self._full_hour())
                    try:
                        try:
                            work, root = self.compute_planned(assignment, run_job, start_closing_check)
                        finally:
                            searched.set()
                            if extra_looks:
                                audit_handoff.search_over()
                    except (TicketTaken, TicketHourOver) as error:
                        with self._drain_gate:
                            self._owed.pop(key, None)  # taken by another miner or its hour over: owed no more
                            self._done.append(key)
                        if isinstance(error, TicketHourOver):
                            raise
                        work = None
                    else:
                        with self._drain_gate:
                            self._owed.pop(key, None)  # computed: owed no more
                            self._done.append(key)
                    # Any other exit (an outage) keeps it owed until its hour E (Fable audit 7, B2).
                if work is None and self.draining():
                    # Taken by another miner: nothing is reserved any more and nothing new is taken (Fable audit, S4).
                    # The audits already taken still run before leaving (Fable audit 2, finding 1).
                    self._stop_draining_now()
                    if audit_handoff is not None:
                        run_prepared_audits()
                    break
                if work is None:
                    # Same round, another ticket: the reports still being published are left alone.
                    self._taken_in_a_row += 1
                    tell(TICKET_TAKEN)
                    if not local_rounds:
                        self.client.leave_ticket(piece)
                    try:
                        assignment_head, assignment = observe(round_index)
                    except DrainComplete:
                        if audit_handoff is not None:
                            run_prepared_audits()
                        break
                    continue
                self._taken_in_a_row = 0
                previous = pending[-1] if pending else None
                set_aside = Event()
                staged = self._expect_staging(work["ticket"])
                with self._drain_gate:
                    until = assignment.get(TICKET_HOUR_ENDS)
                    self._unpublished[anchor, round_index] = (
                        assignment_head, assignment, until if isinstance(until, (int, float)) else self._full_hour())
                    while len(self._unpublished) > 16:
                        self._unpublished.pop(next(iter(self._unpublished)))
                future = publisher.submit(publish, previous, round_index, work, root, set_aside,
                                          assignment.get(TICKET_HOUR_ENDS), assignment_head, staged)
                asides[future] = set_aside
                pending.append(future)
                round_index += 1
                self._cursor = (anchor, round_index)
                if stopping():
                    break
                if next_preparation and self._drain_refuses(anchor, next_ticket=True):
                    # An ask for the next ticket sent before the request may still reserve it: wait for its answer
                    # before deciding, so that a ticket reserved for this miner is never left behind.
                    while not stopping() and not wait_futures(next_preparation, timeout=0.2).done:
                        pass
                if self._drain_closed():
                    # Stop after this ticket: its report is published below and the audits already taken run.
                    # A next ticket asked before the request (round_index <= the highest round asked) is computed
                    # first, even when this pass had to ask it again after an outage (Fable audit 3, finding 1).
                    if audit_handoff is not None:
                        run_prepared_audits()
                    break
                # The card goes on with the audits it already took while its report is proved, sent and staged: it
                # waited for that first, 3 to 5 s with nothing to do (bench zero-doublon65, 21 Dec 2026).
                if not follow_gold_plan or (prepared_audit is not None and prepared_audit.done()):
                    audited = run_prepared_audits()
                # Signed receipts advance the cursor in order. Computed reports
                # stay on disk if publication fails or the worker stops.
                drain_publications()
                if following is None:
                    break
                try:
                    if self._holds_two_tickets(round_index):
                        while next_preparation and not stopping() and not wait_futures(next_preparation, timeout=0.2).done:
                            pass
                        ask_again_if_useless()
                    held = next((ready for ready in (*final_validation, *next_preparation)
                                 if ready.done() and ready.exception() is None), None)
                    if (held is not None and self._holds_two_tickets(round_index)
                            and not self._already_computed(held.result()[1], work)):
                        # Reserved ahead, with its own signed hour: it starts at once. A block that came meanwhile is
                        # the same as one that comes a second later, and the report is bound to the new head.
                        assignment_head, assignment, status = held.result()[:3]
                    elif next_preparation:
                        start_closing_check()
                        if final_validation:
                            assignment_head, assignment, status, checked_at = final_validation[0].result()
                            if monotonic() - checked_at > HANDOFF_HEAD_FRESH_SECONDS:
                                assignment_head, assignment, status = refresh_assignment(
                                    assignment_head, assignment, round_index)
                        else:
                            assignment_head, assignment, _ = next_preparation[0].result()
                            assignment_head, assignment, status = refresh_assignment(
                                assignment_head, assignment, round_index)
                    else:
                        assignment_head, assignment = following.result()
                        assignment_head, assignment, status = refresh_assignment(
                            assignment_head, assignment, round_index)
                    with self._staging_lock:
                        named = self._staging.get(assignment.get("ticket"))  # a ticket whose report has not left yet
                    if follow_gold_plan and (assignment.get("ticket") == work["ticket"] or named is not None):
                        # Asked before the report left, the node named the ticket just searched again: it keeps
                        # it until the report is staged (one live ticket per miner). Ask again once it is staged,
                        # instead of replaying that ticket behind a fresh relay look (18 Dec 2026, up to 14 s).
                        assignment_head, assignment, status = after_staging(
                            staged if named is None else named, assignment_head, assignment, status)
                    if status is not None and observe_plan is not None:
                        observe_plan(status)
                except WorkPlanChanged:
                    break
                except DrainComplete:
                    # The drain was asked between the decision and the next ask: nothing new is asked, the audits
                    # already taken run and every report still waiting is published below (Fable audit 4, B1).
                    if audit_handoff is not None:
                        run_prepared_audits()
                    break
                except WorkRoundAlreadyAudited:
                    if not follow_gold_plan:
                        raise
                    drain_publications(flush=True)
                    if not pending and not stopping():
                        finish_round(round_index)
                    return
                except WorkServiceUnavailable:
                    if follow_gold_plan:
                        raise
                    try:
                        assignment_head, assignment = observe(round_index)
                    except DrainComplete:
                        # Legacy path: the drain arrived while the next ask failed; leave cleanly (Fable audit 5, C).
                        if audit_handoff is not None:
                            run_prepared_audits()
                        break
            drain_publications(flush=True)
            if self.draining():
                # A report set aside keeps being offered until its hour E: wait for it before leaving.
                self._join_set_aside(stopping)

    def release_genesis(self, parent, work, root, assigned_auditors, verify):
        """Open a retained report after both verified slot commitments."""
        request = work["request_id"]
        view = self.client.planned_audit_state(parent, request)
        batch_anchor = view.get("batch_anchor")
        if (batch_anchor is not None) != ("round" in work):
            raise WorkConnectionError("Gold report opening and audit dialogue disagree on batch recheck")
        options = {}
        if batch_anchor is not None:
            quote = self.client.planned_work(self.client.genesis, self.script, work["round"], parent,
                                             batch_anchor=batch_anchor, engine_contract=True)
            if (quote.get("batch_anchor_verified") is not True or quote.get("self_recheck_permitted") is not True
                    or quote.get("audit_seed") in (None, "0" * 64) or quote.get("audit_slots") is None
                    or quote.get("request_id") != request or quote.get("ticket") != work["ticket"]
                    or quote.get("committed_report_root") != root):
                raise WorkConnectionError("Report opening requires the verified owner batch and audit seed")
            assigned_auditors = (self.script, self.script)
            options["batch_anchor"] = batch_anchor
        if view["released"]:
            return True
        if view["release_id"] is None:
            return False
        _, body = self._retained_report(work["ticket"], root)
        if body["genesis"] != self.client.genesis or body["request_id"] != request:
            raise ValueError("Retained report differs from the signed Gold audit scope")
        release_path = self.outbox.root / "tickets" / work["ticket"] / "gold-report-release.json"
        scope = dict(parent=parent, request=request, root=root, release_id=view["release_id"], **options)
        saved = None
        if release_path.is_file():
            with release_path.open("rb") as stream:
                saved = json.loads(stream.read(140001))
            if saved.get("scope") != scope:
                saved = None
        if saved is None:
            message = sign_report_release(self.client.genesis, parent, request, root, self.script, canonical_bytes(body),
                                          assigned_auditors, view, self.sign, verify, **options)
            saved = {"scope": scope, "message": message}
            atomic_bytes(release_path, canonical_bytes(saved) + b"\n")
        message = saved["message"]
        if message["body"] != canonical_bytes(body).hex():
            raise ValueError("Retained release differs from the disclosed Gold report")
        self.client.submit_planned_audit_message(parent, request, "release", 0, message, **options)
        return True

    def publish_genesis(self, parent, work, builder):
        """Sign one eligible reported gap and durably retain its exact submission."""
        pending = self.outbox.root / "gold-pending-publication.json"
        if pending.is_file():
            return self._recover_genesis_publication(pending)
        request, ticket, root = (hash_text(work[key]) for key in ("request_id", "ticket", "report_root"))
        sealed, report = self._retained_report(ticket, root)
        if (report["genesis"] != self.client.genesis or report["request_id"] != request
                or report["ticket"] != ticket):
            raise ValueError("Gold queue is outside the retained report scope")
        records = report["computed"]["best"]
        if not records:
            return None
        offer = self.client.planned_gold_work(parent, request)
        contract = offer["work"]
        target = int(contract["target_numerator"]) / int(contract["target_denominator"])
        best = max(records, key=lambda row: int(row["gap"]) / log(int(row["lower_prime"])))
        lower = best["lower_prime"]
        if int(best["gap"]) / log(int(lower)) < target * (1 - 1e-12):
            return None
        proof = sign_publication(contract, self.client.genesis, parent, self.script, report, lower, builder, self.sign)
        if len(proof) > MAX_PROOF_HEX:
            raise ValueError("Signed Gold proof exceeds the transport budget")
        intent = dict(genesis=self.client.genesis, actor=self.script, parent=parent, request_id=request,
                      ticket=ticket, report_root=root, commitment=offer["commitment"], proof=proof,
                      height=contract["height"], sealed_report=sealed)
        atomic_bytes(pending, canonical_bytes(intent) + b"\n")
        return self._recover_genesis_publication(pending)

    def _self_reissue(self, state, scope):
        """A new signed generation on the same lane after E needs no issuer's reissue pledge."""
        if (not rules_for(scope["genesis"]).report_audits_from
                or state.get("early_pledge") or scope.get("early_pledge")
                or any(state.get(k) != scope[k] for k in ("genesis", "request", "owner", "anchor", "range", "round"))
                or scope["request"] != lane_request(scope["genesis"], scope["anchor"], scope["range"])):
            return False
        try:
            old, new = (SelfReservation.from_lease(scope["genesis"], scope["request"], scope["range"],
                                                   self.script, item.get("assigned_ticket"))
                        for item in (state, scope))
        except (ValueError, TypeError):
            return False
        return (old.generation != new.generation and old.deadline <= new.issued and new.deadline > int(time())
                and self.verify is not None
                and all(self.verify(self.script, piece.challenge(), piece.signature) for piece in (old, new)))

    def _archive_expired_commitment(self, path, state, scope, reissue):
        if self._self_reissue(state, scope):
            return self._keep_expired_commitment(path, state, sha256(canonical_hex(state["assigned_ticket"])).hexdigest())
        if type(reissue) is not dict:
            return False
        fields = {"previous_lease", "signature"}
        scoped = reissue.keys() == fields | {"format"} and reissue["format"] == "scoped"
        if not scoped and reissue.keys() != fields:
            return False
        old_proof = state.get("assigned_ticket")
        new_proof = scope.get("assigned_ticket")
        pledge = scope.get("early_pledge")
        if not old_proof or not new_proof or old_proof == new_proof or pledge is None:
            return False
        issuer = signed_lease_issuer(old_proof)
        if (issuer != signed_lease_issuer(new_proof) or issuer != pledge["challenger"]
                or issuer != (state.get("early_pledge") or {}).get("challenger")):
            return False
        unchanged = ("genesis", "request", "ticket", "owner", "anchor", "range", "round")
        if any(state.get(field) != scope[field] for field in unchanged):
            return False
        previous = sha256(canonical_hex(old_proof)).hexdigest()
        if reissue["previous_lease"] != previous:
            return False
        signed = audit_reissue_challenge(scope["genesis"], scope["request"], scope["anchor"],
                                       scope["round"], new_proof, previous, scoped=scoped)
        if not self.verify(issuer, signed, reissue["signature"]):
            return False
        return self._keep_expired_commitment(path, state, previous)

    @staticmethod
    def _keep_expired_commitment(path, state, previous):
        archived = path.with_name(f"{path.name}.expired-{previous}")
        try:
            atomic_bytes(archived, canonical_bytes(state) + b"\n", replace=False)
        except FileExistsError:
            if read_state(archived) != state:
                raise ValueError("An archived commitment differs from the expired lease")
        return True

    def _owned_compact_report(self, anchor, work, root, round_index, builder, body, evidence,
                              membership=None, *, refresh_reissue=False, placement_height=None):
        request, ticket = work["request_id"], work["ticket"]
        client_round = round_index
        round_index = work.get("issued_round", round_index)
        path = compact_report_path(self.outbox.root,request)
        scope = dict(genesis=self.client.genesis, request=request, ticket=ticket, owner=self.script,
                     report_root=root,anchor=anchor,range=int(work["range"]),round=round_index)
        if "assigned_ticket" in work:
            scope["assigned_ticket"] = work["assigned_ticket"]
        if membership is not None:
            scope["gold_membership_root"] = membership["root"]
            scope["rosette_root"] = membership["legacy_root"]
        pledge = work.get("early_audit")
        reference = epoch_lease_reference(scope.get("assigned_ticket"))
        self_issued = reference is not None and reference[0] == self.script
        rules = rules_for(self.client.genesis)
        autonomous = rules.autonomous_audits_active(placement_height)
        if autonomous and (not self_issued or round_index != 0 or pledge is not None or
                           self.autonomous_curve is None or self.verify is None):
            raise ValueError("Expected a signed self reservation and native autonomous verification")
        early = not autonomous and (pledge is not None or self_issued)
        if early and (self.count_proof_helper is None or self.verify is None):
            raise ValueError("The early Gold audit requires a local proof helper and signature verifier")
        if pledge is not None:
            if type(pledge) is not dict or pledge.keys() != {"anchor", "challenger", "seal", "pledge"}:
                raise ValueError("The early Gold audit has no bounded pledge")
            quoted = EarlyAuditScope(self.client.genesis, pledge["anchor"], request, self.script, pledge["challenger"])
            if not self.verify(quoted.challenger, quoted.pledge(pledge["seal"]), pledge["pledge"]):
                raise ValueError("The early Gold audit pledge is not signed by its challenger")
            scope["early_pledge"] = pledge
        counts = body["computed"]["counts"]

        def matches(saved):
            if saved is None or any(saved.get(name) != value for name, value in scope.items()
                                    if name != "early_pledge"):
                return False
            if autonomous != ("deposit" in saved):
                return False
            previous = saved.get("early_pledge")
            return (previous == pledge or (self_issued and (previous is None or pledge is None))) and (
                not early or "early_proof" in saved)

        state = read_state(path) if path.is_file() else None
        retained = matches(state)
        if not retained:
            reissue = work.get("audit_reissue")
            if state is not None and not self._self_reissue(state, scope):
                old_proof = state.get("assigned_ticket")
                new_proof = scope.get("assigned_ticket")
                if not old_proof or not new_proof or old_proof == new_proof or pledge is None:
                    raise ValueError("Retained compact report belongs to a different ticket")
                previous = sha256(canonical_hex(old_proof)).hexdigest()
                if refresh_reissue:
                    renewed = self.client.observe_planned_work(
                        anchor, self.script, client_round, require_active_gold_plan=True,
                        ticket_signer=self.sign, engine_contract=True, previous_audit_lease=previous,
                        route_root=self._work_route_root,
                    )
                    if (renewed["request_id"] != request or renewed.get("assigned_ticket") != new_proof
                            or renewed.get("early_audit") != pledge):
                        raise WorkPlanChanged("Gold lease changed during report recovery")
                    reissue = renewed.get("audit_reissue")
                if not isinstance(reissue, dict) or reissue.get("previous_lease") != previous:
                    raise WorkServiceUnavailable("Waiting for the issuer to confirm replacement of the retained commitment")
            if membership is not None:
                scientific_root = combined_scientific_root(membership["legacy_root"], membership["root"])
            else:
                try:
                    scientific_root = (evidence["details_root"] if evidence is not None
                                       else scientific_commitment(builder, work, body["computed"]))
                except RuntimeError as error:
                    raise GoldProofPending("Gold report retained. " + _proof_error(error)) from error
            if autonomous:
                if self.completed_centiles is None:
                    raise ValueError("Missing native centile stream for autonomous report")
                lease = SelfReservation.from_lease(self.client.genesis, request, scope["range"],
                                                   self.script, scope["assigned_ticket"])

                def samples():
                    # The native stream belongs to this sealed report. Never send or persist its traces.
                    stream = self.completed_centiles(work, body["computed"])
                    for expected, (count, trace) in zip(counts, stream, strict=True):
                        if str(count) != str(expected):
                            raise ValueError("Centile count differs from the sealed report")
                        yield count, trace

                submission = prepare_inclusion_report(
                    rules, placement_height, None, curve=self.autonomous_curve, lease=lease,
                    scientific_root=scientific_root, completed_centiles=samples(),
                    sign=lambda owner, message: self.sign(message))
                from autonomous_deposit import Deposit
                deposit = Deposit.read(self.client.genesis, submission.script, self.autonomous_curve,
                                       lambda owner, sig, msg: self.verify(owner, msg, sig))
                state = dict(scope, count_root=deposit.report.count_root, deposit=submission.script.hex())
            elif early:
                proof = EarlyGoldCountProof.create(self.count_proof_helper, counts)
                state = dict(scope, count_root=proof.count_root, early_proof=proof.pending_state())
            else:
                commitment = CountCommitment(self.client.genesis, request, counts)
                state = dict(scope, count_root=commitment.root, salts=commitment.salts)
            state["scientific_root"] = scientific_root
            if self_issued and rules.report_audits_from:
                self._retain_generation(ticket, root, body)
            path.parent.mkdir(parents=True,exist_ok=True)
            with self._report_state_lock:
                latest = read_state(path) if path.is_file() else None
                if matches(latest):
                    state, retained = latest, True
                else:
                    if latest is not None and not self._archive_expired_commitment(
                        path, latest, scope, reissue
                    ):
                        raise ValueError("Retained compact report belongs to a different ticket")
                    atomic_bytes(path, canonical_bytes(state) + b"\n")
        if retained and not autonomous:
            if early:
                count_root = EarlyGoldCountProof.create(self.count_proof_helper, counts,
                                                       retained=state["early_proof"]).count_root
            else:
                count_root = CountCommitment(self.client.genesis, request, counts, salts=state["salts"]).root
            if count_root != state["count_root"]:
                raise ValueError("Local counts differ from the staged compact Gold commitment")
            if self_issued and pledge is not None and state.get("early_pledge") is None:
                state = self._merge_compact_report(path, state, early_pledge=pledge)
        if evidence is not None and evidence["details_root"] != state["scientific_root"]:
            raise ValueError("Gold evidence differs from the staged scientific commitment")
        if membership is not None and state["scientific_root"] != combined_scientific_root(
            membership["legacy_root"], membership["root"]
        ):
            raise ValueError("Gold catalogue differs from the staged scientific commitment")
        report = GoldReport(self.client.genesis, request, int(work["range"]), round_index, self.script,
                            state["count_root"], state["scientific_root"], scope.get("assigned_ticket"))
        if autonomous and retained:
            self._verify_deposit(report, state)
        return report, path, state

    def _verify_deposit(self, report, state):
        from autonomous_deposit import Deposit
        saved = Deposit.read(report.chain, canonical_hex(state["deposit"]), self.autonomous_curve,
                             lambda owner, sig, msg: self.verify(owner, msg, sig))
        if saved.report != report:
            raise ValueError("Retained deposit differs from the sealed ticket")

    def _remember_ticket_hour(self, request, hour_ends):
        """Keep the ticket's hour E, as its issuer fixed it, in its retained compact report.

        Read E from the retained self reservation itself. Only legacy issuers require a
        conversion from the monotonic clock. Never derive an hour from a different generation.
        Returns True once the state holds an hour (written now or before).
        """
        path = compact_report_path(self.outbox.root, hash_text(request))
        with self._report_state_lock:
            try:
                current = read_state(path)
            except FileNotFoundError:
                return False
            deadline = signed_ticket_hour(current.get("genesis"), current.get("assigned_ticket"))
            if deadline is None:
                if "ticket_hour_ends" in current:
                    return True
                deadline = int(time() + (hour_ends - monotonic())) + 1
            if current.get("ticket_hour_ends") != deadline:
                current["ticket_hour_ends"] = deadline
                atomic_bytes(path, canonical_bytes(current) + b"\n")
        return True

    def _merge_compact_report(self, path, expected, **publication):
        identity = ("genesis", "owner", "request", "ticket", "report_root", "count_root", "scientific_root",
                    "assigned_ticket", "early_pledge", "deposit")
        with self._report_state_lock:
            try:
                current = read_state(path)
            except FileNotFoundError as error:
                raise WorkServiceUnavailable("The retained compact report changed during publication") from error
            if any(current.get(key) != expected.get(key) for key in identity):
                raise WorkServiceUnavailable("The retained compact report changed during publication")
            opening = publication.get("early_opening", current.get("early_opening"))
            has_answers = (any(current.get("early_answers", ())) or current.get("early_remote_answers")
                           or current.get("early_receipt"))
            if has_answers and current.get("early_opening") != opening:
                raise WorkServiceUnavailable("The relay opening changed while audit evidence was retained")
            if any(current.get(key) != value for key, value in publication.items()):
                current.update(publication)
                atomic_bytes(path, canonical_bytes(current) + b"\n")
            return current

    def _catalogue_publication(self, work, body, sealed, builder, replaces=None, *, retained=None):
        ticket = hash_text(work["ticket"])
        folder = self.outbox.root / "tickets" / ticket
        manifest = folder / "report.json"
        if not manifest.is_file():
            return ()
        with manifest.open("rb") as stream:
            raw = stream.read(MAX_REPORT_BYTES + 1)
        if len(raw) > MAX_REPORT_BYTES:
            raise ValueError("Retained catalogue manifest exceeds the report budget")
        computed = json.loads(raw)
        if computed["body"] != body["computed"]:
            raise ValueError("The Gold catalogue differs from the sealed range report")
        if "complete_gap_source" not in computed:
            return ()
        issued_terms = dict(numerator=str(body["target_numerator"]), denominator=str(body["target_denominator"]))
        frontier = tuple(qualified_gold_frontier(folder, computed, issued_terms))
        if not frontier:
            return ()
        try:
            legacy = scientific_commitment(builder, work, body["computed"])
        except RuntimeError as error:
            raise GoldProofPending("Gold catalogue retained. " + _proof_error(error)) from error
        tree = frontier[0][1]["root"]
        for _, membership in frontier:
            if membership["root"] != tree:
                raise ValueError("The eligible Golds belong to different catalogues")
            membership["legacy_root"] = legacy
        root = combined_scientific_root(legacy, tree)
        manifest_hash = sha256(raw).hexdigest()
        if retained is None:
            self._retain_gold_followups(work, sealed, issued_terms, root, legacy, tree, manifest_hash, replaces)
        elif (retained["retained_manifest"] != manifest_hash or retained["commitment"] != root
              or retained["target"] != issued_terms):
            raise ValueError("The retained Gold catalogue has changed since placement")
        return frontier

    def _retain_gold_followups(self, work, sealed, target, root, legacy_root, membership_root, manifest,
                               replaces=None):
        path = self.outbox.root / "gold-followups" / f'{hash_text(work["request_id"])}.json'
        path.parent.mkdir(parents=True, exist_ok=True)
        intent = dict(schema="PGN_GOLD_FOLLOWUP_INTENT_V1", genesis=self.client.genesis, owner=self.script,
                      request=work["request_id"], ticket=hash_text(work["ticket"]), target=target,
                      retained_manifest=manifest, commitment=root, membership_root=membership_root,
                      rosette_root=legacy_root, sealed=sealed)
        exact = canonical_bytes(intent) + b"\n"
        try:
            atomic_bytes(path, exact, replace=False)
        except FileExistsError:
            with self._report_state_lock:
                with path.open("rb") as stream:
                    old = stream.read(MAX_REPORT_BYTES + 4097)
                if old == exact:
                    return
                if replaces is None or len(old) > MAX_REPORT_BYTES + 4096:
                    raise ValueError("The immutable Gold follow-up intent differs from the retained catalogue")
                previous = json.loads(old)
                if (any(previous[k] != intent[k] for k in ("schema", "genesis", "request", "ticket", "owner"))
                        or previous["commitment"] != replaces["scientific_root"]):
                    raise ValueError("The previous catalogue belongs to a different generation")
                verify_report_reveal(previous["sealed"], replaces["report_root"])
                archived = path.with_name(path.name + ".expired-" + replaces["report_root"])
                try:
                    atomic_bytes(archived, old, replace=False)
                except FileExistsError:
                    with archived.open("rb") as stream:
                        if stream.read(len(old) + 1) != old:
                            raise ValueError("An archived Gold follow-up intent differs from the previous lease")
                atomic_bytes(path, exact)

    @staticmethod
    def _legacy_gold_candidates(body):
        numerator = int(body["target_numerator"])
        denominator = int(body["target_denominator"])
        retained = {}
        for row in body["computed"]["best"]:
            lower = int(row["lower_prime"])
            gap = int(row["gap"])
            if gap >= minimum_gap_ratio(lower, numerator, denominator):
                retained[lower, gap] = dict(lower_prime=str(lower), gap=gap)
        return [retained[key] for key in sorted(retained)]

    def _note_gold(self, event, body, row, **facts):
        """One line of the Gold journal of this PC. `row` is the gap, its size and merit are written, not its place; or a
        reading that gives several. Whatever fails here, the reading included, the publication never sees it."""
        try:
            if callable(row):
                for found in row():
                    self._note_gold(event, body, found, **facts)
                return
            journal = self.__dict__.get("_gold_journal")
            if journal is None:
                journal = self.__dict__["_gold_journal"] = GoldJournal(self.outbox.root, "miner")
            gap = int(row["gap"])
            journal.note(event, body["request_id"], ticket=body["ticket"], gap=gap,
                         merit=round(gap / log(int(row["lower_prime"])), 3), **facts)
        except Exception:
            return  # the journal never stops a Gold

    def _offer_raised_gold(self, parent, intent, root, body, lower, builder):
        """The target rose above this gap while its ticket ran: it is no longer a Gold, and a rosette if its audit opened
        under the new target (bench zero-doublon68, 22 Dec 2026: 27.767 found at 27.5, audited at 27.9, never paid).
        Core judges it, and pays a gap once only (OnePaymentPerGap)."""
        offered = self.__dict__.setdefault("_raised_golds", set())
        if (intent["request"], lower) in offered:
            return
        roots = None if intent["membership_root"] is None else (intent["rosette_root"], intent["membership_root"])
        computed = body["computed"]
        start, end = int(computed["start"]), int(computed["end"])
        said = "the target rose above this gap: offered as a rosette"
        try:
            evidence = build(builder, dict(ticket=body["ticket"], start=str(start), length=str(end - start)), computed, lower)
            claim = rosette_claim(SimpleNamespace(request=intent["request"], scientific_root=root),
                                  dict(evidence, rosette_opened_roots=roots))
            self.client.stage_rosette_claims(parent, rosette_batch([claim]))
        except WorkConnectionError as error:
            if (error.observation or {}).get("http_status") != 400:
                return  # an outage: offered again at the next block
            said = "the target rose above this gap: the node refused it as a rosette"
        except (OSError, RuntimeError, SubprocessError, WorkServiceUnavailable):
            return
        offered.add((intent["request"], lower))
        for row in computed["best"]:
            if str(row["lower_prime"]) == str(lower):
                self._note_gold("not_sent", body, row, reason=said)

    def _retry_placed_gold(self, parent, intent, builder, audit_handoff, publication_lock, stopping):
        """Recover an interrupted first claim from a live signed report.

        A catalogue alone never authorizes a claim. The gateway must accept
        the exact deposit again or authorize a placed member's first claim.
        Never re-create a retired audit record.
        """
        chain = self.client.genesis
        rules = rules_for(chain)
        if (not rules.report_audits_from or self.verify is None
                or intent["membership_root"] is None):
            return _FOLLOWUP_QUIET
        request, ticket = intent["request"], intent["ticket"]
        path = compact_report_path(self.outbox.root, request)
        try:
            state = read_state(path)
        except FileNotFoundError:
            return _FOLLOWUP_QUIET
        sealed = intent["sealed"]
        root = hash_text(sealed["report_root"])
        if (state.get("early_pledge")
                or state.get("assigned_ticket") is None or state.get("round") != 0
                or any(state.get(k) != v for k, v in dict(genesis=chain, request=request, ticket=ticket,
                       owner=self.script, report_root=root, scientific_root=intent["commitment"],
                       gold_membership_root=intent["membership_root"], rosette_root=intent["rosette_root"]).items())):
            return _FOLLOWUP_QUIET
        anchor, number = state["anchor"], state["range"]
        lease = SelfReservation.from_lease(chain, request, number, self.script, state["assigned_ticket"])
        planned = with_ticket_hour(dict(assigned_ticket=state["assigned_ticket"]), chain)
        now = time()
        # Both audits done, the report waits for its block past its hour: so does its Gold.
        late = now >= lease.deadline
        if now < lease.issued or (late and "deposit" not in state):
            return _FOLLOWUP_QUIET
        if (request != lane_request(chain, anchor, number)
                or not self.verify(self.script, lease.challenge(), lease.signature)):
            raise ValueError("The retained Gold reservation is invalid")
        report = GoldReport(chain, request, number, 0, self.script, state["count_root"],
                            state["scientific_root"], state["assigned_ticket"])
        from light_work_client import WorkConfirmedReportMismatch, WorkOtherReportIncluded
        try:
            view = self.client.observe_compact_report(parent, report)
        except (WorkConfirmedReportMismatch, WorkOtherReportIncluded):
            return _FOLLOWUP_QUIET
        if late and view.get("audited") is not True:
            return _FOLLOWUP_QUIET
        placed = view.get("inclusion")
        if view.get("confirmed_report") is not None or view.get("unbound_ticket") is not None:
            return _FOLLOWUP_QUIET
        if placed and (placed["anchor"] != anchor or "settlement" in placed
                       or not self.verify(self.script, report.challenge(placed["parent"]), placed["signature"])):
            return _FOLLOWUP_QUIET
        # Both signed inclusion and placement can arrive at the same head.
        # Reuse the assignment check cadence and the original signed deadline.
        def wait_for_evidence():
            now = monotonic()
            remaining = HOUR if late else min(planned[TICKET_HOUR_ENDS] - now, lease.deadline - time())
            self._member_rechecks[request] = now + min(ASSIGNMENT_CHECK_SECONDS, max(0, remaining) / 2)
            return None

        # A reply can be lost after the peer accepted our exact report.
        # A signed inclusion also recovers older journals with no attempt marker.
        # A catalogue by itself still cannot initiate a report.
        if not (state.get("staged_parent") or state.get("gold_stage_attempt") is True or placed):
            return wait_for_evidence()
        body = verify_report_reveal(sealed, root)
        computed = body["computed"]
        work = dict(genesis=chain, request_id=request, ticket=ticket, range=number,
                    start=computed["start"], length=computed["positions"], work_id=body["issue_context"],
                    target_numerator=body["target_numerator"], target_denominator=body["target_denominator"],
                    assigned_ticket=state["assigned_ticket"])
        autonomous = rules.autonomous_audits_active(view["head_height"] + 1)
        if (body["genesis"] != chain or body["ticket"] != ticket or body["request_id"] != request
                or autonomous != ("deposit" in state)):
            return _FOLLOWUP_QUIET
        options = {}
        if autonomous:
            self._verify_deposit(report, state)
            options["deposit"] = state["deposit"]
        # Re-present the same leaf. Older placements need an explicit member
        # retry. A live autonomous deposit must be admitted again on this parent.
        pending = self.outbox.root / "gold-pending-publication.json"
        def stop():
            return stopping() or (not late and (ticket_hour_over(planned) or time() >= lease.deadline))

        def changed():
            return (self._ready_head() != parent or stop() or not path.is_file()
                    or read_state(path) != state)

        with publication_lock if publication_lock is not None else nullcontext():
            if stopping() or pending.is_file():
                return None
            if changed():
                return _FOLLOWUP_QUIET
            signature = self.sign(report.challenge(parent))
            if stop():
                return _FOLLOWUP_QUIET
            try:
                staged = self.client.stage_compact_report(anchor, parent, report, signature, **options)
            except WorkRoundAlreadyAudited:
                return _FOLLOWUP_QUIET
            if not state.get("staged_parent"):
                # Only a validated reply restores the worker's audit marker.
                if staged.get("report_staged") is not True or changed():
                    return _FOLLOWUP_QUIET
                state = self._merge_compact_report(path, state, staged_parent=parent)
        if autonomous:
            if (staged.get("report_staged") is not True or staged.get("report_included") is not False
                    or staged.get("deposit_report") != report.identity[::-1].hex()):
                return _FOLLOWUP_QUIET
        elif staged.get("report_included") is not True:
            # A placement may arrive without a change of head. Revisit at
            # the existing assignment check interval, not every second.
            return wait_for_evidence()
        elif staged.get("initial_gold_retry") is not True:
            return _FOLLOWUP_QUIET
        if stop():
            return _FOLLOWUP_QUIET
        # The slow part runs outside the publisher lock. Another ticket can
        # win or be staged during certification. Recheck all mutable inputs.
        frontier = self._catalogue_publication(work, body, sealed, builder, retained=intent)
        if not frontier:
            return _FOLLOWUP_QUIET
        prepared, error = self._prepare_gold_certificates(
            builder, work, body, frontier, stopping=stop, retry_until=inf if late else planned[TICKET_HOUR_ENDS])
        if not prepared:
            return _FOLLOWUP_QUIET
        with publication_lock if publication_lock is not None else nullcontext():
            if stopping() or pending.is_file():
                return None
            if changed():
                return _FOLLOWUP_QUIET
            result = self._submit_first_gold(parent, report, signature, sealed, prepared, staged, builder,
                                             audit_handoff, error, stopping=stopping, quote_closed=stop)
            return result if result.get("accepted") is True else _FOLLOWUP_QUIET

    def publish_audited_gold_followup(self, builder, *, audit_handoff=None, publication_lock=None,
                                      stopping=lambda: False, wait_on_busy=None):
        """Sign the earliest unpaid Gold from an already audited catalogue."""
        outbox = self.outbox.root
        pending = outbox / "gold-pending-publication.json"
        if pending.is_file():
            with publication_lock if publication_lock is not None else nullcontext():
                if not stopping() and pending.is_file():
                    return self._recover_genesis_publication(pending, audit_handoff=audit_handoff)
            return None
        journals = sorted((outbox / "gold-followups").glob("*.json"))
        if not journals:
            return None
        # A long catalogue must not monopolize every new head. Resume after
        # the last accepted or interrupted follow-up, wrapping even if its file vanished.
        # This is only a scheduling hint. Claims are still checked on chain.
        cursor = self.__dict__.get("_last_gold_followup")
        if cursor is not None and len(journals) > 1:
            from bisect import bisect_right
            pivot = bisect_right(journals, outbox / "gold-followups" / cursor)
            journals = journals[pivot:] + journals[:pivot]
        parent = self._ready_head()
        if getattr(self.client, "gold_followup_head", None) != parent:
            return None
        from light_work_client import WorkConfirmedReportMismatch
        # Everything a follow-up depends on (its settled report, which Golds are already
        # claimed, the current target) is read at this head. A follow-up with nothing to do,
        # or with data in error, is looked at again only on the next block, not every second.
        quiet = self.__dict__.get("_gold_followups_quiet")
        if quiet is None or quiet[0] != parent:
            quiet = self.__dict__["_gold_followups_quiet"] = (parent, set())
            self._member_rechecks = {}

        end_scan = object()
        previous = None

        def publish(journal):
            if stopping():
                return None
            with journal.open("rb") as stream:
                raw = stream.read(MAX_REPORT_BYTES + 4097)
            if len(raw) > MAX_REPORT_BYTES + 4096:
                raise ValueError("Retained Gold follow-up intent exceeds its report budget")
            intent = json.loads(raw)
            request, ticket = (hash_text(intent[key]) for key in ("request", "ticket"))
            legacy = intent["membership_root"] is None
            root = (hash_text(intent["rosette_root"]) if legacy else
                    combined_scientific_root(intent["rosette_root"], intent["membership_root"]))
            if (intent["schema"] != "PGN_GOLD_FOLLOWUP_INTENT_V1" or intent["genesis"] != self.client.genesis
                    or intent["owner"] != self.script or journal.stem != request or root != intent["commitment"]):
                raise ValueError("Retained Gold follow-up intent differs from the owned ticket")
            try:
                confirmed = self.client.settled_compact_report(parent, request, self.script)
            except WorkHeadChanged:
                if previous is None:
                    raise
                # A stale lookup never gave this ticket its turn. Start with it next time.
                self._last_gold_followup = previous
                return end_scan
            except WorkConfirmedReportMismatch:
                # The hour of this ticket ran out here and another miner finished it.
                return _FOLLOWUP_QUIET
            raised = False
            if confirmed is None:
                # The target rose above its Gold before its report left: a block took it as a ticket without a Gold.
                # Core gives no Gold work for it any more, and judges each of its gaps as a rosette.
                head, confirmed = getattr(self.client, "settled_tickets", {}).pop(request, (None, {}))
                raised = head == parent and confirmed.get("owner") == self.script
                if not raised:
                    return self._retry_placed_gold(parent, intent, builder, audit_handoff, publication_lock, stopping)
            if confirmed["details_root"] != root:
                raise ValueError("The audited report has a different Gold catalogue")

            sealed = intent["sealed"]
            sealed_root = hash_text(sealed["report_root"])
            body = verify_report_reveal(sealed, sealed_root)
            target = dict(numerator=str(body["target_numerator"]), denominator=str(body["target_denominator"]))
            if (body["genesis"] != self.client.genesis or body["request_id"] != request or body["ticket"] != ticket
                    or target != intent["target"]):
                raise ValueError("Retained Gold follow-up report differs from its original intent")
            folder = outbox / "tickets" / ticket
            if legacy:
                if intent["retained_manifest"] is not None:
                    raise ValueError("The legacy Gold report carries a different catalogue")
                candidates = self._legacy_gold_candidates(body)
            else:
                with (folder / "report.json").open("rb") as stream:
                    original = stream.read(MAX_REPORT_BYTES + 1)
                if len(original) > MAX_REPORT_BYTES or sha256(original).hexdigest() != intent["retained_manifest"]:
                    raise ValueError("The retained Gold manifest has changed since publication")
                computed = json.loads(original)
                if computed["body"] != body["computed"]:
                    raise ValueError("The Gold catalogue differs from the sealed range report")
                candidates = iter_gold_candidates(folder, computed, target)

            for row in candidates:
                if stopping():
                    return None
                lower = row["lower_prime"]
                if raised:
                    self._offer_raised_gold(parent, intent, root, body, lower, builder)
                    continue
                candidate = dict(lower_prime=lower, gap=str(row["gap"]))
                try:
                    offer = self.client.planned_gold_work(parent, request, scientific_root=root,
                                                          commitment=root, gold_candidate=candidate)
                except WorkServiceUnavailable as error:
                    check = getattr(self.client, "ordinary_ticket_only", None)
                    if (error.http_status == 503 and callable(check) and not stopping()
                            and check(parent, request, self.script, confirmed, error) is True):
                        # Keep the catalogue. A later Gold or a reorg changes the parent.
                        return _FOLLOWUP_QUIET
                    raise
                contract = offer["work"]
                if "claimed_gold_block" in contract:
                    continue
                target_gap = minimum_gap_ratio(int(lower), int(contract["target_numerator"]),
                                                int(contract["target_denominator"]))
                if row["gap"] < target_gap:
                    # Keep it in the original audited catalogue and allow
                    # later candidates that meet the current native target.
                    if contract.get("one_payment_per_gap") is True:
                        self._offer_raised_gold(parent, intent, root, body, lower, builder)
                    continue
                membership = None
                if not legacy:
                    membership = prove_gold_candidate(folder, computed, lower)
                    if membership is None or membership["root"] != intent["membership_root"]:
                        raise ValueError("The unpaid Gold is missing from the audited catalogue")
                    membership["legacy_root"] = intent["rosette_root"]
                proof = sign_publication(contract, self.client.genesis, parent, self.script, body, lower, builder,
                                         self.sign, membership=membership, gold_candidate=candidate)
                submission = dict(genesis=self.client.genesis, actor=self.script, parent=parent, request_id=request,
                                  ticket=ticket, report_root=sealed_root, commitment=root, proof=proof,
                                  height=contract["height"], sealed_report=sealed, gold_candidate=candidate)
                if legacy:
                    submission["legacy_gold_followup"] = True
                if "header_time" in contract:
                    submission["header_time"] = contract["header_time"]
                if "publication_gateway" in offer:
                    submission["gateway"] = list(offer["publication_gateway"])
                with publication_lock if publication_lock is not None else nullcontext():
                    if stopping() or pending.is_file():
                        return end_scan
                    if self._ready_head() != parent:
                        self._last_gold_followup = journal.name
                        return end_scan
                    atomic_bytes(pending, canonical_bytes(submission) + b"\n", replace=False)
                    receipt = self._recover_genesis_publication(pending)
                    # Recovery discarded an obsolete submission, not the catalogue.
                    return end_scan if receipt is None else receipt
            return None if stopping() else _FOLLOWUP_QUIET

        failure = None
        busy = False
        for journal in journals:
            if journal.name in quiet[1]:
                continue
            if monotonic() < self._member_rechecks.get(journal.stem, 0):
                continue
            # Never sleep with the publication lock held. In the background loop,
            # space consecutive attempts on a busy endpoint, leaving every journal
            # eligible. The last attempt is followed by the normal outer wait.
            if busy and wait_on_busy is not None and (wait_on_busy(1) or stopping()):
                return None
            busy = False
            try:
                try:
                    receipt = publish(journal)
                except WorkServiceUnavailable:
                    busy = True
                    raise
            except WorkHeadChanged:
                # A long prefix of already claimed candidates may outlive
                # every head. Give the next catalogue a turn on the new one.
                self._last_gold_followup = journal.name
                raise
            except RuntimeError as error:
                # A network or native proof failure may pass on this head. Continue other journals.
                failure, receipt = failure or error, None
            except (KeyError, OSError, TypeError, ValueError, SubprocessError) as error:
                failure, receipt = failure or error, None
                quiet[1].add(journal.name)
            if receipt is end_scan:
                return None
            previous = journal.name
            if receipt is _FOLLOWUP_QUIET:
                quiet[1].add(journal.name)
                continue
            if receipt is not None or pending.is_file():
                return receipt
        if failure is not None:
            raise failure
        return None

    def run_audited_gold_followups(self, stopping, builder, publication_lock, *,
                                  audit_handoff, on_accept, on_failure):
        warned = False
        while not stopping.is_set():
            try:
                receipt = self.publish_audited_gold_followup(builder, audit_handoff=audit_handoff,
                                                             publication_lock=publication_lock,
                                                             stopping=stopping.is_set,
                                                             wait_on_busy=stopping.wait)
                warned = False
                if receipt is not None and receipt.get("accepted") is True:
                    on_accept(receipt)
            except WorkerInterrupted:
                return
            except WorkServiceUnavailable:
                pass
            except (KeyError, OSError, TypeError, ValueError, RuntimeError, SubprocessError):
                if not warned:
                    on_failure()
                    warned = True
            stopping.wait(1)

    def stage_recovery_report(self, anchor, assignment, expected_ticket, expected_root, builder, audit_handoff):
        """Offer the already sealed recovery report to auditors without initiating settlement."""
        if (assignment.get("ticket") != expected_ticket or "early_audit" not in assignment
                or "assigned_ticket" not in assignment or audit_handoff is None):
            raise ValueError("An exact retained recovery ticket with its signed audit pledge is required")
        if not self._planned_report_path(expected_ticket).is_file():
            raise ValueError("The recovery report is not retained")

        def retained_only(_job):
            raise ValueError("The recovery report cannot be recalculated")

        _, body = self._retained_report(expected_ticket, expected_root)
        work, root = self.compute_planned(assignment, retained_only)
        if root != expected_root:
            raise ValueError("The retained recovery report changed before staging")
        parent = self._ready_head()
        owned, path, state = self._owned_compact_report(anchor, work, root, work["issued_round"], builder, body, None)
        staged, _ = self._stage_owned_compact_report(anchor, parent, owned, path, state, audit_handoff)
        return staged

    def _stage_owned_compact_report(self, anchor, parent, owned, path, state, audit_handoff):
        signature = self.sign(owned.challenge(parent))
        pledge = state.get("early_pledge")
        options = {"deposit": state["deposit"]} if "deposit" in state else {}
        if pledge is not None:
            quoted = EarlyAuditScope(owned.chain, pledge["anchor"], owned.request, owned.owner, pledge["challenger"])
            acknowledgement = state.get("early_ack")
            if acknowledgement is None:
                acknowledgement = self.sign(quoted.acknowledgement(pledge["seal"], owned.identity[::-1].hex()))
                state = self._merge_compact_report(path, state, early_ack=acknowledgement)
            options["early_ack"] = acknowledgement
        # Record intent before the first send. This is not a staging acknowledgement.
        if (state.get("gold_membership_root") and state.get("assigned_ticket") and pledge is None
                and not state.get("staged_parent") and not state.get("gold_stage_attempt")
                and rules_for(owned.chain).report_audits_from):
            state = self._merge_compact_report(path, state, gold_stage_attempt=True)
        rosettes = audit_handoff.report_rosettes(path, state, owned) if audit_handoff is not None else ""
        if rosettes:
            options["rosettes"] = rosettes
        try:
            staged = self.client.stage_compact_report(anchor, parent, owned, signature, **options)
        except WorkServiceUnavailable:
            raise
        except WorkConnectionError:
            # A restarted worker can have a different local report for the
            # exact ticket already settled on this branch by the same owner.
            confirmed = self.client.settled_compact_report(parent, owned.request, owned.owner)
            if confirmed is None:
                raise
            if audit_handoff is not None:  # its answer was lost: its near misses may still be here
                audit_handoff.report_left(path, state, owned, kept=False)
            return {"report_included": True, "confirmed_report": confirmed}, signature
        if audit_handoff is not None:
            audit_handoff.report_left(path, state, owned, kept=bool(rosettes and staged.get("rosettes_kept")))
        late_pledge = staged.get("early_pledge")
        if pledge is None and late_pledge is not None:
            reference = epoch_lease_reference(owned.assigned_ticket)
            if reference is None or reference[0] != owned.owner or "early_proof" not in state:
                raise ValueError("The publication returned an unexpected late audit pledge")
            opening = staged["early_audit"]
            validated = EarlyGoldAudit.from_opening(owned, late_pledge, opening, self.verify)
            acknowledgement = self.sign(validated.scope.acknowledgement(late_pledge["seal"], opening["report"]))
            state = self._merge_compact_report(path, state, staged_parent=parent, early_pledge=late_pledge,
                                               early_ack=acknowledgement, early_opening=opening)
            pledge = late_pledge
        elif pledge is not None:
            opening = staged["early_audit"]
            EarlyGoldAudit.from_opening(owned, pledge, opening, self.verify)
            state = self._merge_compact_report(path, state, staged_parent=parent, early_opening=opening)
        elif state.get("staged_parent") != parent:
            state = self._merge_compact_report(path, state, staged_parent=parent)
        if pledge is not None and audit_handoff is not None and not staged.get("report_included"):
            audit_handoff.offer_staged_early_report(parent, path, state, owned, opening)
        return staged, signature

    def _prepare_gold_certificates(self, builder, work, body, frontier, *, stopping=lambda: False,
                                   retry_until=None):
        def merit(record):
            return int(record["gap"]) / log(int(record["lower_prime"]))
        best = max(body["computed"]["best"], key=merit, default=None)
        target = int(work["target_numerator"]) / int(work["target_denominator"])
        prepared = []
        certification_failed = None
        if frontier or (best is not None and merit(best) >= target * (1 - 1e-12)):
            # An ordinary batch member cannot open a Gold follow-up here. The exact
            # admission target arrives AFTER staging, so prepare all possible first
            # candidates now. The complete catalogue still governs every follow-up.
            started = monotonic()
            for selected, path in frontier or ((best, None),):
                if stopping():
                    return [], None
                computed = (catalogue_evidence_input(body["computed"], selected)
                            if path is not None else body["computed"])
                try:
                    certificate = build(builder, work, computed, selected["lower_prime"])
                except (RuntimeError, SubprocessError, OSError) as error:
                    certification_failed = _proof_error(error)
                    now = monotonic()
                    # Budget the entire prefix on a retry. Near E, retain the
                    # audit and use any already prepared eligible certificate.
                    stop_at = self.ticket_hour_ends if retry_until is None else retry_until
                    wait = getattr(self._hour_ends, "next_wait", 0) if retry_until is None else 1
                    if stop_at is None or now + wait + (now - started) < stop_at:
                        self._note_gold("waiting", body, selected, reason="proof not built: " + certification_failed)
                        raise GoldProofPending("Gold candidate retained for retry. " + certification_failed) from error
                    break
                if certificate["lower_prime"] != selected["lower_prime"]:
                    raise ValueError("Built certificate differs from the selected Gold")
                prepared.append((selected, path, certificate))
        return prepared, certification_failed

    def publish_compact(self, anchor, round_index, work, root, *, builder, audit_handoff=None, announce=True):
        """Stage every report and submit an eligible Gold through the same owned signer."""
        pending = self.outbox.root / "gold-pending-publication.json"
        if pending.is_file():
            recovered = self._recover_genesis_publication(pending,audit_handoff=audit_handoff)
            if recovered is not None and recovered["request_id"] == work["request_id"]:
                return recovered
        request, ticket = (hash_text(work[key]) for key in ("request_id", "ticket"))
        sealed, body = self._retained_report(ticket, root)
        if body["genesis"] != self.client.genesis or body["request_id"] != request or body["ticket"] != ticket:
            raise ValueError("Compact Gold report differs from the local ticket")
        self._note_gold("found", body, lambda: self._legacy_gold_candidates(body))
        placement_height = None
        if rules_for(self.client.genesis).autonomous_audits_from:
            status = self.client.status()
            if not status["ready"] or type(status.get("head_height")) is not int:
                raise WorkServiceUnavailable("Missing the exact Gold parent height")
            parent, placement_height = status["head_hash"], status["head_height"] + 1
        else:
            parent = self._ready_head()
        followups = getattr(self.client, "gold_followup_head", None) == parent
        retained = compact_report_path(self.outbox.root, request)
        prior = read_state(retained) if retained.is_file() else None
        replaces = None
        if prior is not None and prior["ticket"] == ticket and "assigned_ticket" in work:
            scope = dict(genesis=self.client.genesis, request=request, owner=self.script, anchor=anchor,
                         range=int(work["range"]), round=work.get("issued_round", round_index),
                         assigned_ticket=work["assigned_ticket"], early_pledge=work.get("early_audit"))
            if self._self_reissue(prior, scope):
                replaces, prior = prior, None
        frontier = ()
        if prior is not None and "gold_membership_root" in prior and not followups:
            raise WorkPlanInactive("The retained Gold catalogue is inactive at the current head")
        if followups and (prior is None or "gold_membership_root" in prior):
            frontier = self._catalogue_publication(work, body, sealed, builder, replaces)
            if prior is not None and not frontier:
                raise ValueError("The original audited Gold catalogue is unavailable")
        membership = frontier[0][1] if frontier else None
        prepared, certification_failed = self._prepare_gold_certificates(builder, work, body, frontier)
        evidence = prepared[0][2] if prepared else None
        owned,path,state = self._owned_compact_report(
            # For a catalogue the certificate proves just one pair. Its private details root
            # must never replace the commitment to the entire archive and rosette.
            anchor, work, root, round_index, builder, body, evidence if membership is None else None,
            membership, refresh_reissue=True, placement_height=placement_height)
        if followups and membership is None and (certification_failed or len(self._legacy_gold_candidates(body)) > 1):
            target_terms = dict(numerator=str(body["target_numerator"]), denominator=str(body["target_denominator"]))
            self._retain_gold_followups(work, sealed, target_terms, owned.scientific_root,
                                       owned.scientific_root, None, None, replaces)
        staged, signature = self._stage_owned_compact_report(anchor, parent, owned, path, state, audit_handoff)
        # The next ticket need not wait for this Gold's quote and proof: the node draws it once the report is staged.
        self._report_staged(work["ticket"])
        if announce:
            self._announce("staged", work, root)
        return self._submit_first_gold(parent, owned, signature, sealed, prepared, staged, builder,
                                       audit_handoff, certification_failed)

    def _submit_first_gold(self, parent, owned, signature, sealed, prepared, staged, builder,
                           audit_handoff, certification_failed, *, stopping=lambda: False, quote_closed=lambda: False):
        pending = self.outbox.root / "gold-pending-publication.json"
        body, root = sealed["body"], sealed["report_root"]
        def staged_result(reason=None):
            if reason is not None:
                for row, _, _ in prepared:
                    self._note_gold("not_sent", body, row, parent=parent, reason=reason)
            return ({**staged, "gold_proof_needs_attention": True, "gold_proof_error": certification_failed}
                    if certification_failed is not None else staged)

        # A peer may have placed the report as a member without claiming
        # its Gold. Ask Core for the exact gap on this parent, just as on
        # the initial attempt. A claimed_gold_block still ends the attempt.
        if not prepared or (staged.get("report_included") is True and
                            staged.get("initial_gold_retry") is not True):
            return staged_result("the report is already in a block, its Gold is followed up from there")
        deadline = (signed_ticket_hour(owned.chain, owned.assigned_ticket)
                    if staged.get("initial_gold_retry") is True else None)
        selected, membership, evidence = prepared[0]
        candidate = selected if membership is not None else None
        if audit_handoff is not None:
            audit_handoff.prepare_batch(parent,owned.request)
        batch_info = self.client.planned_gold_batch(parent,owned)
        batch = batch_info["commitment"]
        claim = owned.claim(signature,batch_info["position"],batch_info["path"])
        def quote(discovery):
            options = {"gold_candidate": discovery} if discovery is not None else {}
            return self.client.planned_gold_work(parent, owned.request, claim=claim,
                                                 scientific_root=owned.scientific_root, commitment=batch, report=owned,
                                                 **options)

        def admission_target(contract):
            return Fraction(int(contract["target_numerator"]), int(contract["target_denominator"]))

        def meets_target(discovery, target):
            return int(discovery["gap"]) >= minimum_gap_ratio(int(discovery["lower_prime"]),
                                                               target.numerator, target.denominator)

        def closed():
            # A prepared batch is not an admission. Do not start a fresh
            # quote at E. An already admitted quote can still finish.
            return (stopping() or quote_closed() or
                    (deadline is not None and (time() >= deadline or
                     (self.ticket_hour_ends is not None and monotonic() >= self.ticket_hour_ends))))

        if candidate is None:
            if closed():
                return staged_result("the hour of the ticket is over, or the miner is stopping")
            offer = quote(None)
            contract = offer["work"]
        else:
            # Reuse the same archive, proof and exact pair. If admission rises
            # again between quotes, continue in order without another build.
            raised = None
            for candidate, membership, evidence in prepared:
                if closed():
                    return staged_result("the hour of the ticket is over, or the miner is stopping")
                if raised is not None and not meets_target(candidate, raised):
                    continue
                offer = quote(candidate)
                contract = offer["work"]
                if "claimed_gold_block" in contract:
                    self._note_gold("accepted", body, candidate, block=contract["claimed_gold_block"],
                                    reason="already in this block")
                    return {**staged, "claimed_gold_block": contract["claimed_gold_block"]}
                raised = admission_target(contract)
                if meets_target(candidate, raised):
                    break
            else:
                return staged_result("the target is now above this gap")
        if candidate is not None:
            selected = candidate
        try:
            proof = sign_publication(contract, self.client.genesis, parent, self.script, body, selected["lower_prime"],
                                     builder, self.sign, evidence=evidence, membership=membership, gold_candidate=candidate)
        except WorkConnectionError:
            raise
        except RuntimeError as error:
            raise GoldProofPending("Gold claim retained for retry. " + _proof_error(error)) from error
        if len(proof) > MAX_PROOF_HEX:
            raise ValueError("Signed Gold proof exceeds the transport budget")
        audit_receipts = None
        if audit_handoff is not None:
            # One script carries the receipts: never ask for more than the relay may answer.
            available = min(publication_receipt_budget(proof, claim), MAX_GOLD_SCRIPT_BYTES)
            if available:
                audit_receipts = audit_handoff.collect_batch(parent,owned.request,available)
        intent = dict(genesis=self.client.genesis, actor=self.script, parent=parent, request_id=owned.request,
                      ticket=body["ticket"], report_root=root, commitment=batch, proof=proof, height=contract["height"],
                      claim=claim, audit_receipts=audit_receipts, sealed_report=sealed)
        if candidate is not None:
            intent["gold_candidate"] = candidate
        if "publication_gateway" in offer:
            intent["gateway"] = list(offer["publication_gateway"])
        if "header_time" in contract:
            intent["header_time"] = contract["header_time"]
        if stopping():
            return staged_result()
        atomic_bytes(pending, canonical_bytes(intent) + b"\n")
        accepted = self._recover_genesis_publication(pending,audit_handoff=audit_handoff)
        if accepted is None:
            raise WorkHeadChanged("The worker needs to re-sign against the new Gold parent")
        return accepted

    def _retire_refused_batch(self, intent):
        """Use the signed generation in the original claim, never a later lease or the file date."""
        if not (intent.get("claim") and rules_for(self.client.genesis).report_audits_from
                and self.verify is not None):
            return False
        from autonomous_deposit import read_claim
        try:
            report, signature, _, _ = read_claim(self.client.genesis, canonical_hex(intent["claim"]))
            lease = SelfReservation.from_lease(report.chain, report.request, report.range_number,
                                               report.owner, report.assigned_ticket)
            if (report.request != intent["request_id"] or report.owner != self.script
                    or not self.verify(self.script, lease.challenge(), lease.signature)
                    or not self.verify(self.script, report.challenge(intent["parent"]), signature)):
                return False
            if lease.deadline <= time():
                return True
            if not rules_for(report.chain).autonomous_audits_active(intent["height"]):
                return False
            # At autonomous heights an expired deposit cannot be submitted.
            # Only a verified new path for the same winner and parent can
            # release the journal for a fresh signature before its own E.
            batch = self.client.planned_gold_batch(intent["parent"], report)
            return (batch["head_hash"] == intent["parent"] and batch["request_id"] == report.request
                    and batch["commitment"] != intent["commitment"]
                    and report.batch_root(batch["position"], batch["path"], owned=True) == batch["commitment"])
        except (ValueError, KeyError, TypeError, WorkHeadChanged):
            return False  # a parent that is gone has no new batch: the caller then lets the submission go

    def _recover_genesis_publication(self, pending, *, audit_handoff=None):
        maximum = MAX_PROOF_HEX + MAX_GOLD_CLAIM_HEX + 2 * MAX_GOLD_SCRIPT_BYTES + MAX_REPORT_BYTES + 4096
        with pending.open("rb") as stream:
            raw = stream.read(maximum + 1)
        if len(raw) > maximum:
            raise ValueError("Retained Gold publication exceeds its budget")
        intent = json.loads(raw)
        ticket = hash_text(intent["ticket"])
        if intent["genesis"] != self.client.genesis or intent["actor"] != self.script:
            raise ValueError("Retained Gold publication belongs to a different signer")
        root = hash_text(intent["report_root"])
        if "sealed_report" in intent:
            # Resume the exact report signed with this submission. The latest
            # report in the ticket folder may have been replaced independently.
            report = verify_report_reveal(intent["sealed_report"], root)
        else:
            _, report = self._retained_report(ticket, root)
        if (report["genesis"] != self.client.genesis or report["request_id"] != intent["request_id"]
                or report["ticket"] != ticket):
            raise ValueError("Retained Gold publication differs from its ticket")
        def gold():
            return [intent.get("gold_candidate") or max(
                report["computed"]["best"], key=lambda row: int(row["gap"]) / log(int(row["lower_prime"])))]
        def note(event, **facts):
            self._note_gold(event, report, gold, parent=intent.get("parent"), height=intent.get("height"), **facts)
        note("sent")
        try:
            options = (dict(claim=intent["claim"], audit_receipts=intent["audit_receipts"])
                       if "claim" in intent else {})
            if "header_time" in intent:
                options["header_time"] = intent["header_time"]
            if intent.get("legacy_gold_followup") is True:
                options["legacy_followup"] = True
            if "gateway" in intent:
                options["gateway"] = tuple(intent["gateway"])
            receipt = self.client.submit_planned_gold(intent["parent"], intent["request_id"], intent["commitment"],
                                                      intent["proof"], intent["height"], **options)
        except WorkConnectionError as error:
            # First retry the exact submission: even after E a lost reply can
            # still yield the original receipt. Only an explicit refusal of
            # an expired generation or a replaced autonomous batch releases the slot.
            observed = error.observation or {}
            # The node says why in its own journal, beside its Gold database.
            note("refused" if observed.get("http_status") else "no_answer", reason=error)
            if (observed.get("route") == "/v1/planned-gold-submit"
                    and observed.get("http_status") == 400 and self._retire_refused_batch(intent)):
                archive = pending.parent / "gold-declined" / (sha256(raw).hexdigest() + ".json")
                archive.parent.mkdir(parents=True, exist_ok=True)
                pending.replace(archive)
                return None
            # A block whose parent is gone can enter no chain, and its issuer forgets an expired ticket. Kept
            # for ever, it would stop every later report. A silent issuer keeps its hour to return the receipt.
            if not isinstance(error, WorkHeadChanged) and (
                    self._ready_head() == intent["parent"]
                    or isinstance(error, WorkServiceUnavailable)
                    and time() - pending.stat().st_mtime < reserved_seconds(self.client.genesis, time())):
                raise
            if "gold_candidate" in intent:
                journal = self.outbox.root / "gold-followups" / f'{hash_text(intent["request_id"])}.json'
                with journal.open("rb") as stream:
                    saved = json.loads(stream.read(MAX_REPORT_BYTES + 4097))
                if saved.get("sealed") != intent.get("sealed_report"):
                    raise ValueError("The Gold parent changed and the original audited catalogue is unavailable")
            elif "sealed_report" in intent:
                try:
                    self._retained_report(ticket, root)
                except (ValueError, FileNotFoundError) as error:
                    raise ValueError("The Gold parent changed and the signed report remains in its pending journal") from error
            pending.unlink()
            note("not_sent", reason="the chain moved on: this Gold is signed again for the next block")
            if "gold_candidate" in intent:
                self._last_gold_followup = journal.name
            return None
        if receipt.get("accepted") is True:
            note("accepted", block=receipt.get("block"))
        folder = self.outbox.root / "tickets" / ticket
        candidate = intent.get("gold_candidate")
        if candidate is None:
            path = folder / "gold-network-acceptance.json"
        else:
            validate_gold_candidate(candidate)
            path = folder / "gold-confirmations" / f'{candidate["lower_prime"]}-{candidate["gap"]}.json'
            path.parent.mkdir(parents=True, exist_ok=True)
        atomic_bytes(path, canonical_bytes(receipt) + b"\n")
        pending.unlink()
        if candidate is not None and receipt.get("accepted") is True:
            self._last_gold_followup = intent["request_id"] + ".json"
        if audit_handoff is not None and intent.get("audit_receipts") is not None:
            audit_handoff.retire_confirmed_after_publication()
        return receipt

    def run_genesis_releases(self, stopping, assigned_auditors, verify, *, builder=None, on_gold=None):
        scan_after = 0
        queue = None
        active_parent = None
        pending = self.outbox.root / "gold-pending-publication.json"
        while not stopping.is_set():
            try:
                head = self._ready_head()
                if active_parent != head:
                    active_parent, scan_after = head, 0
                work = self.client.planned_owner_opening(self.script, head)
                if work is not None and self.release_genesis(head, work, work["report_root"], assigned_auditors, verify):
                    continue
                if builder is not None:
                    proposal = None
                    if not pending.is_file():
                        observed_queue, proposal = self.client.planned_owner_gold(self.script, head, scan_after, queue)
                        if observed_queue != queue:
                            queue, scan_after = observed_queue, 0
                    if pending.is_file() or proposal is not None:
                        receipt = self.publish_genesis(head, proposal, builder)
                        if receipt is not None and on_gold is not None:
                            on_gold(receipt)
                        if proposal is not None:
                            scan_after = proposal["cursor"]
                        continue
            except WorkServiceUnavailable:
                pass
            stopping.wait(1.0)

    def publish_next(self):
        """Publish a retained report or recover its receipt after a lost reply."""
        entry = self.outbox.next_for_publication()
        if entry is None:
            return None
        work, root = entry["work"], hash_text(entry["report_root"])
        if work["genesis"] != self.client.genesis or work["miner_script"] != self.script:
            raise ValueError("Retained report belongs to a different chain or miner")
        request, ticket = hash_text(work["request_id"]), hash_text(work["ticket"])
        sealed, body = self._retained_report(ticket, root)
        if (sealed.get("scientific_accepted") is not False or body["issue_context"] != work["work_id"]
                or any(body[key] != work[key] for key in ("genesis", "request_id", "ticket",
                                                          "target_numerator", "target_denominator"))
                or body["computed"]["start"] != work["start"]
                or int(body["computed"]["end"]) - int(work["start"]) != int(work["length"])):
            raise ValueError("Retained report differs from its issued work")
        head = self._ready_head()
        view = self.client.reconcile(self.actor, [request], head)["items"][0]
        known = view.get("report")
        if known is None:
            intent = self.client.prepare_report(head_hash=head, request_id=request, ticket=ticket,
                                                report_root=root, miner_script=self.script)
            receipt = self.client.submit_report(head_hash=head, request_id=request, report_root=root,
                                                intent=intent, signature=self.sign(intent.challenge))
            block = hash_text(receipt["block"])
        else:
            if type(known) is not dict or known.get("report_root") != root or known.get("ticket") != ticket:
                raise WorkConnectionError("Canonical report differs from the retained seal")
            block = hash_text(known.get("block"))
        if block == "0" * 64:
            raise WorkConnectionError("Report inclusion did not identify an accepted block")
        self.outbox.acknowledge(request, root)
        self._announce("staged", work, root)
        return {"block": block, "request_id": request, "report_root": root}

    def open_report(self, request):
        head = self._ready_head()
        view = self.client.reconcile(self.actor, [request], head)["items"][0]
        report = view.get("report")
        if type(report) is not dict:
            raise WorkConnectionError("The owner report is not confirmed")
        ticket, root = hash_text(report["ticket"]), hash_text(report["report_root"])
        sealed, body = self._retained_report(ticket, root)
        if (body["genesis"] != self.client.genesis or body["request_id"] != request
                or body["ticket"] != ticket or sealed.get("scientific_accepted") is not False):
            raise ValueError("Retained opening belongs to different work")
        if report["audited"]:
            return "passed"
        path = self.outbox.root / "tickets" / ticket / "owner-opening.json"
        try:
            with path.open("rb") as stream:
                raw = stream.read(2 * MAX_REPORT_BYTES + 4097)
        except FileNotFoundError:
            signed = None
        else:
            if len(raw) > 2 * MAX_REPORT_BYTES + 4096:
                raise ValueError("Retained owner opening exceeds its size limit")
            signed = json.loads(raw)
        opening = canonical_bytes(body)
        if (not signed or signed.get("head_hash") != head or signed.get("request_id") != request
                or signed.get("body") != opening.hex()):
            signed = self.client.sign_opening(actor=self.actor, actor_script=self.script, request_id=request,
                head_hash=head, slot=0, attempt=0, action="reveal_report", report_root=root, commitment=root,
                body=opening, sign=self.sign)
            atomic_bytes(path, canonical_bytes(signed) + b"\n")
        self.client.stage_opening(signed, actor_script=self.script)
        return "opening_staged"

    def _planned_report_path(self, ticket):
        return self.outbox.root / "tickets" / ticket / "network-report.json"

    def _retain_generation(self, ticket, root, body):
        # The lane ticket and network-report.json are reused. The sealed
        # report belongs to one generation only, including after a reorg.
        current = self._planned_report_path(ticket)
        if not current.is_file():
            return
        saved = current.with_name(f"network-report-{hash_text(root)}.json")
        sealed = dict(body=body, report_root=root, scientific_accepted=False)
        verify_report_reveal(sealed, root)
        try:
            atomic_bytes(saved, canonical_bytes(sealed) + b"\n", replace=False)
        except FileExistsError:
            self._retained_report(ticket, root)

    def _retained_report(self, ticket, root=None):
        path = self._planned_report_path(ticket)
        if root is not None:
            saved = path.with_name(f"network-report-{hash_text(root)}.json")
            if saved.is_file():
                path = saved
        with path.open("rb") as stream:
            raw = stream.read(MAX_REPORT_BYTES + 2)
        if len(raw) > MAX_REPORT_BYTES + 1:
            raise ValueError("Retained report exceeds its size limit")
        sealed = json.loads(raw)
        return sealed, verify_report_reveal(sealed, sealed["report_root"] if root is None else root)

    def _ready_head(self):
        status = self.client.status()
        if not status["ready"]:
            raise WorkServiceUnavailable("Gateway is synchronizing")
        return status["head_hash"]
