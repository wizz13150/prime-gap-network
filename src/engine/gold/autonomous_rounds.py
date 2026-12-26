"""Block-backed audit work. No presence list or owner callback; the only job lease is a short one.

The node indexes the local validated branch. Partial answers are replaceable:
a peer with only the blocks can recompute both slots. Core remains the only
authority for qualification and settlement. No network enables this by default.
"""
from contextlib import closing
from dataclasses import dataclass, field
from collections import Counter
import hashlib
import json
import os
from pathlib import Path
import random
import sqlite3
from threading import Lock, RLock
import threading
import time

from autonomous_audits import AuditJob, Placed, reservation
from open_gold_audits import ticket_subject
from autonomous_deposit import Deposit
from autonomous_index import VALIDATED, ReportIndex, validated
from autonomous_opening_proto import _require
from autonomous_witness_proto import Answer, centile_point
from compact_audit_dialogue import AUDIT_SLOTS_PER_TICKET, audit_draw_key, dialogue_challenge
from gold_audit_proof import MAX_SIGNATURE_BYTES
from gold_chain_rules import open_audit_seed, reserved_seconds, rules_for
from horizon_core_rpc import CoreRpcError, CoreRpcUnavailable
from light_gateway import CoreObservationError, InvalidScope
from relay_gold import decode_piece, encode_piece
from self_reservations import SKEW, SelfReservation, reading
from ticket_intent import _id, signing_message
from work_relay import STALE


def select_slots(remaining, limit=AUDIT_SLOTS_PER_TICKET):
    """As in the paired branch of compact_audit_relay: oldest pair, then a different report.
    A report with just one slot left has first call on catch-up and single-slot turns.
    """
    _require(type(limit) is int and 1 <= limit <= AUDIT_SLOTS_PER_TICKET, "Invalid audit capacity")
    halves = [(s, slots) for s, slots in remaining.items() if len(slots) == 1]
    whole = [(s, slots) for s, slots in remaining.items() if len(slots) == 2]
    selected = []
    if limit >= 2 and whole:
        selected.append(whole.pop(0))
        limit -= 2
    for subject, slots in halves + whole:
        if not limit:
            break
        selected.append((subject, slots[:1]))
        limit -= 1
    return selected


PRIOR = "prior:"
# An answer refused while the node reads a new block is sent again for about a minute, soon first: the node reads a
# block within a second (bench zero-doublon54, WIZZ, 21 Dec 2026: a fixed 10 s wait left E17's card idle 34.9 s).
ANSWER_RETRY_DELAYS = (0.5, 1, 2, 4, 8, 10, 10, 10, 10)
ANSWER_ATTEMPTS = len(ANSWER_RETRY_DELAYS) + 1
ANSWER_RETRY_SECONDS = 10  # the longest wait between two sendings
TAKE_HOLD_SECONDS = 120  # an audit a miner took is not handed to another one meanwhile: its answer is being computed
# An audit whose search began is held as long as a ticket (reserved_seconds), counted from the second it began, once,
# never renewed (93ef19f0). A miner that comes back takes it again itself; one that never comes back delays it as long.
# A node that starts hands out no audit before its neighbours told it what was answered while it was closed. They
# announce it as they connect, and again 15 s later (EXCHANGE_LIFETIME) if this node was not listening yet.
LISTEN_SECONDS = 30
HEAD_WAIT_STEPS, HEAD_WAIT_SECONDS = 6, 0.5  # an answer on a block not read yet waits up to 3 s for it
# Two searches of one audit that crossed between two doors: both doors rank them alike (_search_rank), and the miner
# whose search ranks second stops (Alex 19 Dec 2026: no audit computed twice). It asks its door this often while it
# computes, as the second miner of a ticket does (light_ticket_cycle TAKEN_CHECK_SECONDS).
SEARCH_CHECK_SECONDS = 3.0
# An audit kept for the end of a long ticket stayed closed to the cards that came free meanwhile, up to 33 min (bench of
# Beta 144, 24 Dec 2026). Past this age, and only when what is left to hand out fits in one reply, its door calls it
# late: a card in the middle of a ticket gives it back and reserves another one, a card at the end of its own takes it.
LATE_SECONDS = 180
# One node hands out each audit place (rendezvous hashing, Thaler and Ravishankar 1996): every node computes the same
# owner from the doors it hears (node_load). The others offer it only once it stayed free this long (an owner with no
# free miner, a node that only watches, a node gone): then the takes that may cross are awaited, as before. Safety
# never rests on it (a crossing is still awaited and ranked): it only says how long an owner keeps its place first.
OWNER_FALLBACK_SECONDS = 3.0
# The owner of a place alone decides who computes it, as the holder of a lock does (Gray and Cheriton 1989, leases;
# Chubby 2006): it says yes to the first search it hears, signed, to every node. Any other door waits for that yes and
# never takes silence for one: bench zero-doublon58 (21 Dec 2026), a take reached two doors 5 s and 7 s after its
# signature, they waited 3 s, and one audit was computed twice. No yes in time: the miner goes to other work.
# The yes is a lease (TAKE_HOLD_SECONDS) that its miner's door prolongs while the miner computes. It lasted an hour,
# used or not: E02 left after 10 s, the yes came, and the audit was kept for it until 13:35 (bench zero-doublon63).
GRANT = "audit-grant"
COMPUTING = "audit-computing"
COMPUTING_SECONDS = 30  # between two of them for one audit: most audits end before the first
# 4 s, not 10: of 11,131 answers on benches 66 and 67 (22 Dec 2026), 11,102 came within 3 s, 7 within 6 s, and the 22
# others were a whole wait on a node that was gone, one card stopped each time.
GRANT_STEPS, GRANT_STEP_SECONDS = 40, 0.1
# A door may hold a search whose reply was lost: the miner asks again before it leaves, or the audit waits an hour
# for a miner that went to other work (Astra, 20 Dec 2026, replayed on two doors).
# Soon first, as for an answer (ANSWER_RETRY_DELAYS): the node reads a new block within a second. A fixed 3 s between
# two tries kept a card idle 6 to 9 s when blocks came close together (benches 71 and 72, 22 Dec 2026).
SEARCH_RETRY_DELAYS = (0.25, 0.5, 1, 2, 3, 3)
SEARCH_TRIES = 2 + len(SEARCH_RETRY_DELAYS)


def prior_key(request):
    """Where the answers of a report audited before its block wait for that block."""
    return PRIOR + request


@dataclass(frozen=True)
class Slot:
    job: AuditJob
    slot: int
    expires_at: None = None  # inclusion, not an extension of the ticket's signed hour
    target: tuple | None = None  # merit target of the audited counts, from the node's own Core draw
    late: bool = field(default=False, compare=False)  # for a card that computes it now, not one that reserves it


_WIRE = {"block", "beacon", "slot", "proofs", "signature"}
ANSWER = "deposit-answer"
PRIOR_ANSWER = "prior-answer"
TAKEN = "taken-audit"  # Beta 127 sent "audit-taken", whose signature did not name the audits: ignored
# A take signed as its search begins names that second; older nodes ignore this kind, newer ones read both.
SEARCH_TAKEN = "taken-audit-search"
MAX_DISPUTES = 8  # per report: enough to show that an audit failed
MAX_TAKES = 3 * 8  # per audit: eight successive miners (762d54a6), three takes each; the next ones hold nothing
MAX_OFFERED = 256  # per report: the miners it was handed to, a bound only
# The answers kept here, by (report request, slot, miner, proofs): an answer sent again after its block placed the
# report and its audits is told "accepted" again, as the first time (idempotent submission). Bench 52, 21 Dec 2026:
# E05's answer to ticket 97 was kept by node A and placed in block 10, but A replied too late; E05 sent it again and was
# told "Unknown autonomous report at this head", counted as refused and lost.
MAX_KEPT_ANSWERS = 4096


def _search_rank(report, actor, slot, began):
    """Of two searches of one audit, the one that ranks first holds it, as the winner of a range of self
    reservations (SelfReservation.rank, 04827c29): the one that began first, then a digest. The digest names the
    report, the miner and the audit, never the draw: two nodes may draw a report not yet in a block on two anchors
    (_drawn_on), and they rank alike."""
    request, report_id = report
    return began, audit_draw_key(report_id, actor, request, slot)


def _answer_wire(job, answer, points=None):
    """points: what this auditor found, only when it differs from the miner's deposit."""
    wire = dict(block=job.placed.block, beacon=job.draw.beacon, slot=answer.slot,
                proofs=answer.proofs.hex(), signature=answer.signature.hex())
    return wire if points is None else dict(wire, points=points.hex())


def _prior_wire(job, answer):
    """The same bytes before and after a block holds the report: a neighbour that has them asks nothing again."""
    return dict(_answer_wire(job, answer), block=None)


def _answer(job, actor, item):
    """(answer, points): points is None for an answer that confirms the deposit."""
    _require(isinstance(item, dict) and item.keys() in (_WIRE, _WIRE | {"points"})
             and item["block"] == job.placed.block and item["beacon"] == job.draw.beacon
             and type(item["slot"]) is int and item["slot"] in (0, 1)
             and type(item["proofs"]) is str and len(item["proofs"]) == 512
             and type(item["signature"]) is str and len(item["signature"]) <= 2 * MAX_SIGNATURE_BYTES
             and type(item.get("points", "")) is str and len(item.get("points", "0" * 256)) == 256,
             "Unexpected autonomous answer")
    points = bytes.fromhex(item["points"]) if "points" in item else None
    return Answer(actor, item["slot"], bytes.fromhex(item["proofs"]), bytes.fromhex(item["signature"])), points


class AutonomousWorker:
    """Explicit native interfaces. A peer cannot choose an arbitrary interval for this worker."""
    def __init__(self, curve, compute_centile, interval):
        self.curve, self.compute, self.interval = curve, compute_centile, interval

    def accepts_interval(self, number, start, end):
        return (start, end) == self.interval(number)

    def assignments(self, worker, head, work):
        chain, actor = worker.client.genesis, worker.cycle.script
        rules = rules_for(chain)
        limit = AUDIT_SLOTS_PER_TICKET - 2 * len(work.get("answer", ()))
        offers = work["autonomous"]
        _require(work["head_hash"] == head and type(offers) is list and len(offers) <= limit,
                 "Unexpected autonomous workload")
        tasks, seen = [], set()

        def verify(owner, signature, message):
            return worker.verify(owner, message, signature)

        for offer in offers:
            item = Deposit.read(chain, bytes.fromhex(offer["deposit"]), self.curve, verify)
            reservation(item.report, verify)
            if offer["block"] is None:
                # A finished report not in a block yet (Alex, 16 Dec 2026): no place, the tip is its anchor.
                _require(offer["draw"].get("prior") is True and offer["height"] is None and offer["position"] == 0
                         and offer["path"] == [], "Unexpected prior audit")
            else:
                _id(offer["block"])
            placed = Placed(item, offer["height"], offer["block"], offer["position"], tuple(offer["path"]))
            job = AuditJob.from_draw(rules, placed, work["head_height"], offer["draw"])
            _require(placed.subject not in seen and job.draw.allowed(actor)
                     and self.accepts_interval(item.report.range_number, job.start, job.end),
                     "Different audit subject, interval or author")
            seen.add(placed.subject)
            slots = offer["slots"]
            _require(type(slots) is list and slots in ([0], [1], [0, 1])
                     and all(type(i) is int for i in slots) and len(tasks) + len(slots) <= limit,
                     "Invalid audit slot assignment")
            target = offer["draw"].get("target_numerator"), offer["draw"].get("target_denominator")
            tasks.extend(Slot(job, i, target=None if None in target else target, late=offer.get("late") is True)
                         for i in slots)
        return tuple(tasks)

    def tell_taken(self, worker, head, tasks, since=None, seen=None):
        """The miner signs the very audits it takes, so that its neighbours' tables show them violet and nobody can
        paint another one in its name. Signed for all those it keeps, then for each as its search begins.
        False: this node knows that another one took or answered it. Its silence never costs the miner its work.
        since: the second the search of these audits begins. A node that has read a new block refuses the head the
        miner read before: signed again on its new head. An older node knows no `since`: the take it knows."""
        taken = [[task.job.draw.report.request, task.job.draw.report.identity[::-1].hex(), task.job.draw.beacon,
                  task.slot] for task in tasks]
        if not taken:
            return True
        tries = [(head, {"taken": taken}), (None, {"taken": taken})]
        if since is not None:
            tries = [(at, dict(answers, since=since)) for at, answers in tries + tries[1:] * (SEARCH_TRIES - 2)]
        for number, (at, answers) in enumerate(tries):
            if number > 1:
                time.sleep(SEARCH_RETRY_DELAYS[number - 2])
            try:
                reply = worker._open_audit_exchange(at or worker.cycle._ready_head(), "answer",
                                                    dict(request=taken[0][0], answers=answers))
            except Exception as error:
                if seen is not None:
                    seen.append(None)  # its reply may be lost, and its search held all the same
                if number and _refused(error):
                    return False  # a decision: nothing is held
                continue
            if seen is not None:
                seen.append(reply)
            # A redraw: the door holds this search, on the draw it hands over (_perform takes it at once).
            return reply.get("accepted") is not False or type(reply.get("redraw")) is dict
        # No node answered. A search never begins on silence, nor on a take alone (Astra, 20 Dec 2026): the audit
        # stays offered and is taken again later. A take alone (no since) only paints the tables.
        return since is None

    def still_first(self, worker, task, since):
        """False when this miner's door says another miner's search of this audit ranks first, or that it can no
        longer hold this search (its draw left the branch). None on silence: only a running search goes on.
        "late": still first, and its door would rather have it computed now (LATE_SECONDS)."""
        taken = [[task.job.draw.report.request, task.job.draw.report.identity[::-1].hex(), task.job.draw.beacon,
                  task.slot]]
        try:
            reply = worker._open_audit_exchange(worker.cycle._ready_head(), "answer",
                                                dict(request=taken[0][0], answers={"taken": taken, "since": since}))
        except Exception:
            return None
        # Astra, 20 Dec 2026 (WIZZ zero-doublon15): an earlier answer of a neighbour chose another draw of this report
        # while nobody else holds this search: the door hands this miner the same audit on that draw (redraw).
        if isinstance(reply, dict) and reply.get("outranked") is not True and type(reply.get("redraw")) is dict:
            return reply["redraw"]
        # Fable, 20 Dec 2026: after a fork the door no longer holds a search whose draw left its branch. It says so
        # (accepted False): the search stops as when it is outranked.
        if isinstance(reply, dict):
            if reply.get("accepted") is True and reply.get("late") is True:
                return "late"
            return False if reply.get("outranked") is True else reply.get("accepted")
        return None

    def _redrawn(self, worker, task, offer):
        """The same audit on the draw the door holds now (redraw), checked as any offer is (assignments): the same
        report and place, an interval and an author this miner accepts. None otherwise."""
        try:
            head = offer["head"]
            work = dict(head_hash=head, head_height=offer["head_height"], autonomous=[
                {key: offer[key] for key in ("deposit", "block", "height", "position", "path", "draw", "slots")}])
            tasks = self.assignments(worker, head, work)
        except Exception:
            return None
        old = task.job.draw.report
        if (len(tasks) != 1 or tasks[0].slot != task.slot or tasks[0].job.draw.report.request != old.request
                or tasks[0].job.draw.report.identity != old.identity):
            return None
        return tasks[0]

    def samples(self, worker, task):
        """The function that gives (count, trace) for each centile of this slot."""
        return self.compute

    def take_ahead(self, worker, task):
        """Take this audit while the card still computes what comes before it: False when another miner or card has
        it. The card waited for that yes with nothing to do, up to 10 s after a ticket (bench zero-doublon64, 21 Dec
        2026: most of its 89 pauses). Taken ahead before, an audit was computed twice because silence was a yes
        (bench zero-doublon58); the yes is now signed by the one owner of the place, and nobody else has that place
        for TAKE_HOLD_SECONDS."""
        _drop_ahead(worker, AHEAD_SECONDS)
        with _ahead_lock:
            if _ahead_key(worker, task) in _ahead:
                return True  # already taken in this card's batch, on this draw
        claim, decision = _card_claim(worker, task), None
        if claim is False:
            return False
        try:
            decision = None if _left_to_its_card(worker, task) else self._take(worker, task)
        finally:
            if decision is None and claim is not None:
                _release_claim(claim)
        if decision is None:
            return False
        with _ahead_lock:
            _ahead[_ahead_key(worker, task)] = claim, decision, time.monotonic()
        if decision[0] == "taken":
            threading.Thread(target=self._keep_ahead, args=(worker, task, claim, decision), daemon=True,
                             name="audit-kept-ahead").start()
        return True

    def holds(self, worker, task):
        """Does this card still hold the yes of this audit, not begun yet?"""
        with _ahead_lock:
            return _ahead_key(worker, task) in _ahead

    def _keep_ahead(self, worker, task, claim, decision):
        """The yes is a lease: its miner says that it still wants this audit until its card begins it, as it does while
        it computes (still_first). Without that, an audit taken as a ticket began was lost before its end (bench
        zero-doublon44), and asked near the end instead, it held the card up to 38 s (bench zero-doublon65)."""
        key = _ahead_key(worker, task)
        while True:
            time.sleep(COMPUTING_SECONDS)
            with _ahead_lock:
                if _ahead.get(key, (None, None, 0))[1] is not decision:
                    return  # begun or dropped
            held = self.still_first(worker, task, decision[1])
            with _ahead_lock:
                if _ahead.get(key, (None, None, 0))[1] is not decision:
                    return
                if held is None and time.monotonic() - _ahead[key][2] < AHEAD_SECONDS:
                    continue  # no new confirmation: keep the original deadline
                late = held == "late"
                if late and not _mid_ticket(worker):
                    late, held = False, True  # its turn comes now
                if held is True or type(held) is dict:
                    if type(held) is dict or decision[2] is not None:
                        decision = "taken", decision[1], held if type(held) is dict else None
                    _ahead[key] = claim, decision, time.monotonic()
                    continue
                if late:  # said first: the ticket may end at once
                    worker.gave_back(task)
                _ahead.pop(key)
            if late:  # never begun here, and its yes lapses: no other card can compute it at the same time
                _leave_to_any_card(worker, task)
            if claim is not None:
                _release_claim(claim)
            return

    def perform(self, worker, task, submit):
        """Voie B: the cards of one machine claim an audit in their shared folder before asking the door, so two
        cards never begin it, even in the same second (which the door, seeing one identity, cannot tell apart)."""
        _drop_ahead(worker, AHEAD_SECONDS)
        with _ahead_lock:
            claim, decision, _ = _ahead.pop(_ahead_key(worker, task), (None, None, 0))
        if decision is None:  # not taken ahead, or too long ago for its yes to be sure: asked now
            claim = _card_claim(worker, task)
        if claim is False:
            worker.status("Another card of this miner computes this audit. Moving to other work.")
            return False
        # The claim lasts until the answer's sending is over, not only its computation (bench zero-doublon51, WIZZ,
        # 20 Dec 2026, E05): the first card let it go once its answer was queued; 0.8 s later the second card took the
        # claim, found that answer kept and not confirmed yet, and sent it a second time.
        handed = []
        if claim is not None and submit is not None:
            queue = submit

            def submit(send):
                def under_claim():
                    try:
                        return send()
                    finally:
                        _release_claim(claim)
                queue(under_claim)
                handed.append(under_claim)
        try:
            return self._perform(worker, task, submit, decision)
        finally:
            if claim is not None and not handed:
                _release_claim(claim)

    def _search(self, worker, task, since):
        """One native search of this audit: (answer, points) once computed, None when another miner's search ranks
        first, or the door's redraw offer when only the draw changed (then the batch stopped, nothing sent)."""
        job, actor, found = task.job, worker.cycle.script, []
        outranked, over, redraw = threading.Event(), threading.Event(), []

        def watch():
            # A search that crossed another one between two doors is known within seconds (urgent relay): the one
            # that ranks second stops its native batch, whatever the time it already spent (as a ticket does,
            # light_ticket_cycle). Bench 19 Dec 2026: two searches 1.2 s apart, the takes known 3 s later.
            while not over.wait(SEARCH_CHECK_SECONDS):
                first = self.still_first(worker, task, since)
                if first is False or type(first) is dict:
                    if type(first) is dict:
                        redraw.append(first)
                    outranked.set()
                    return

        watcher = threading.Thread(target=watch, daemon=True, name="audit-search-watch")
        watcher.start()
        _watching.event = outranked  # the native engine stops on it (desktop_light_worker.run_jobs)
        try:
            compute = self.samples(worker, task)

            def searched(start, end, index):
                if outranked.is_set():
                    raise _SearchOutranked()
                sample = compute(start, end, index)
                found.append(centile_point(self.curve, job.draw.report, index, sample))
                return sample

            answer = job.answer(self.curve, actor, task.slot, lambda _, msg: worker.cycle.sign(msg),
                                compute=searched)
        except Exception as error:
            if not outranked.is_set() or type(error).__name__ == "WorkerInterrupted":
                raise  # a stop asked for stays a stop
            if redraw:
                return redraw[0]
            worker.status("Another miner began this audit first. Moving to other work.")
            return None
        finally:
            # A question on its way is not waited for and none is asked at the end: the card goes on (Alex, 23 Dec
            # 2026). An answer whose draw changed since the last question frees its place, handed out again.
            over.set()
            _watching.event = None
        # Computed on the old draw while the door said redraw: that answer would be refused, compute the new one.
        return redraw[0] if redraw else (answer, found)

    def _take(self, worker, task):
        """The door's decision on this card's search of the audit, before it computes: ("kept", since, answer) for an
        answer computed already, ("taken", since, redraw) once the door holds the search, None otherwise."""
        # The second of a search is kept on disk, under the cards' claim (Astra, 20 Dec 2026, bench zero-doublon31):
        # a miner cut while searching came back with a new second; its own earlier search, still held by its door
        # for an hour, ranked first, and the audit it held stayed blocked. It takes the same search again, never
        # prolonged; a door that forgot it is asked for a new one, and decides.
        since, kept = _search_second(worker, task)
        if kept and kept.get("answer") is not None and kept.get("beacon") == task.job.draw.beacon:
            # Computed already, its answer not confirmed yet (a cut, a queued send): only sent again, once at a time,
            # never computed twice (Astra, 20 Dec 2026).
            return "kept", since, kept["answer"]
        seen = []
        told = self.tell_taken(worker, None, (task,), since, seen)
        if kept is None and _known(seen):
            return _not_mine(worker, task)
        if not told:
            # Silence or a refusal keeps the first second until its hour is over: only a door that says it no longer
            # holds this search (forgotten) is asked for a new one.
            if not (kept and seen and isinstance(seen[-1], dict) and seen[-1].get("forgotten") is True):
                return None  # two miners never compute one audit: decided before the native batch starts
            since, _ = _search_second(worker, task, forgotten=since)
            seen = []
            told = self.tell_taken(worker, None, (task,), since, seen)
            if _known(seen):
                return _not_mine(worker, task)
            if not told:
                return None
        redraw = seen[-1].get("redraw") if seen and isinstance(seen[-1], dict) else None
        # Signed as before too (93ef19f0): a node older than the second of a search holds it for two minutes.
        self.tell_taken(worker, None, (task,))
        return "taken", since, redraw

    def _perform(self, worker, task, submit, decision=None):
        decision = decision or self._take(worker, task)
        if decision is None:
            return False
        if decision[0] == "kept":
            return self._send_kept(worker, task, decision[1], decision[2], submit)
        _, since, redraw = decision
        while True:
            outcome = redraw if type(redraw) is dict else self._search(worker, task, since)
            if type(outcome) is not dict:
                break
            # The same audit on the draw the network chose meanwhile: the same second, the same lease, nobody else
            # handed it (Astra, 20 Dec 2026). Its door must hold it on that draw before the search goes on.
            again, seen = self._redrawn(worker, task, outcome), []
            if again is None or not self.tell_taken(worker, None, (again,), since, seen):
                worker.status("This audit's draw changed and its door no longer holds it. Moving to other work.")
                return False
            _note_redraw(worker, task, again, since)
            task, redraw = again, seen[-1].get("redraw")
        if outcome is None:
            return False
        job, actor = task.job, worker.cycle.script
        answer, found = outcome
        worker.cycle.note_completed_computation()
        points = b"".join(found)
        if points == job.committed(task.slot):
            points = None
        else:
            worker.status("Audit failed: this search differs from the miner's deposit")
        body = dict(request=job.placed.subject, answers={"autonomous": _answer_wire(job, answer, points)})
        # Kept before the claim is let go: a card or a restart that takes this search again only sends it.
        _keep_answer(worker, task, since, body)
        return self._send_kept(worker, task, since, body, submit)

    def _send_kept(self, worker, task, since, body, submit):
        """Send this computed answer, one sending at a time per audit and draw in this process; forgotten on the
        door's receipt of it. An answer on a new draw is sent even while the old draw's one still is (Astra, 20 Dec
        2026: it stayed on disk unsent while the old one failed)."""
        path = _search_file(worker, task)
        sending = None if path is None else (path, task.job.draw.beacon)
        with _sending_lock:
            if sending is not None and sending in _sending:
                return True  # its sending is under way
            if sending is not None:
                _sending.add(sending)

        def send():
            try:
                return deliver()
            finally:
                with _sending_lock:
                    _sending.discard(sending)

        def deliver():
            # The answer is computed at the end of the miner's own search, often just as a block arrives: the
            # node refuses it until it has read that block. The answer stays valid, so it is sent again.
            from light_work_client import WorkConnectionError
            for attempt in range(ANSWER_ATTEMPTS):
                if attempt:
                    time.sleep(min(ANSWER_RETRY_DELAYS[min(attempt, len(ANSWER_RETRY_DELAYS)) - 1],
                                   ANSWER_RETRY_SECONDS))
                try:
                    reply = worker._open_audit_exchange(worker.cycle._ready_head(), "answer", body)
                except (OSError, ValueError, WorkConnectionError):
                    continue
                if (isinstance(reply, dict) and reply.get("request") == body["request"]
                        and reply.get("slot") == task.slot and reply.get("accepted") is True):
                    _forget_search(worker, task, since)
                    return True
            worker.status("Autonomous audit answer not confirmed")
            return False

        if submit is None:
            return send()
        submit(send)
        return True


def _note_redraw(worker, old, new, since):
    """The trace of a search taken again on a new draw (Astra, 20 Dec 2026): the same report, place and lease second,
    both draws, and the first result dropped unsent. The bench tells it apart from an audit computed twice."""
    message = "This audit's draw changed on the network: computing it again on the new draw."
    if not getattr(worker, "_detailed_status", False):
        worker.status(message)
        return
    report = old.job.draw.report
    worker.status(message, phase="audit_redrawn", request_id=str(report.request),
                  report_id=report.identity[::-1].hex(), audit_slot=old.slot, since=since,
                  beacon_before=str(old.job.draw.beacon), beacon_after=str(new.job.draw.beacon), first_sent=False)


def _refused(error):
    """Only a decision ends the existing search retry budget."""
    status = getattr(error, "http_status", None) or (getattr(error, "observation", None) or {}).get("http_status")
    if status in (409, 429):
        from light_work_client import WorkHeadChanged, WorkServiceUnavailable
        if isinstance(error, WorkHeadChanged) or (status == 429 and isinstance(error, WorkServiceUnavailable)):
            return False  # The head moved or the node is busy. No decision on this take yet.
    return type(status) is int and 400 <= status < 500


_watching = threading.local()


def audit_outranked():
    """While this thread computes an autonomous audit: the event set once another miner's search of it ranks
    first. The native engine stops on it as on a taken ticket (desktop_light_worker.run_jobs). None otherwise."""
    return getattr(_watching, "event", None)


def _search_file(worker, task):
    """Where the second of this miner's search of this audit is kept: the cards' shared folder, else the miner's own
    state. None when the miner has neither (then a search is never resumed, as before)."""
    client = getattr(worker, "client", worker)
    root = getattr(client, "card_root", None)
    if root is None:
        cycle = getattr(worker, "cycle", None)
        root = getattr(getattr(cycle, "outbox", None), "root", None)
    if root is None:
        return None
    report = task.job.draw.report
    name = hashlib.sha256(repr((report.request, report.identity.hex(), task.slot)).encode()).hexdigest()[:40]
    return Path(root) / "audit-searches" / (name + ".json")


def _search_record(worker, task):
    report = task.job.draw.report
    return dict(genesis=str(getattr(getattr(worker, "client", worker), "genesis", "")),
                actor=getattr(getattr(worker, "cycle", None), "script", None), request=report.request,
                report=report.identity.hex(), slot=task.slot)


def _card(worker):
    return getattr(getattr(worker, "client", worker), "worker", 0)


_begun_by_a_sibling = {}  # (search file, second) -> when this card, busy with a ticket, first found it let go


def _left_to_its_card(worker, task):
    """Is this the audit a sibling card had begun when it stopped, while this one computes a ticket? This card could
    only compute it after that ticket, and the other one, back 12 s later, found it reserved and began a ticket from
    zero (private bench, N08, 24 Dec 2026). Left to it as long as a door keeps a search whose miner is silent."""
    if not getattr(worker, "card_searching", False):
        return False
    path = _search_file(worker, task)
    try:
        kept = json.loads(path.read_text())
        if kept["card"] in (None, _card(worker)):  # None: given back (_leave_to_any_card)
            return False
        found = path, kept["since"]
    except (OSError, ValueError, KeyError, TypeError, AttributeError):
        return False
    now = time.monotonic()
    return now - _begun_by_a_sibling.setdefault(found, now) < TAKE_HOLD_SECONDS


def _mid_ticket(worker):
    """Does this card compute a ticket that does not end within seconds? What it takes now waits for that end."""
    return getattr(worker, "card_searching", False) and not getattr(worker, "ticket_ending", False)


def _leave_to_any_card(worker, task):
    """The search this card gives back, never begun: a sibling card goes on with its second at once. Called under the
    cards' claim."""
    path = _search_file(worker, task)
    try:
        part = path.with_suffix(".part")
        part.write_text(json.dumps(dict(json.loads(path.read_text()), card=None)))
        os.replace(part, path)
    except (OSError, ValueError, TypeError, AttributeError):
        pass  # left to its card for TAKE_HOLD_SECONDS, as before


# The nodes know a search by its miner and its second, and nothing else in the message can tell two computers of one
# identity apart: asked in the same second, one audit was computed by both. Each names a second drawn among the last
# ones (never lanes drawn once: two computers in one lane shared all their seconds, review of 25 Dec 2026), well within
# what a node accepts (SKEW) and read by every version. A node of this version also says when it knew that search
# (note_taken, "known").
SECOND_SPAN = 32


def _own_second(worker, now, forgotten=None):
    """A second just passed, among those of this card's place of its identity (CardPlaces) once it has one: no other
    computer has that place. Never the one its door forgot."""
    client = getattr(worker, "client", worker)
    place = getattr(getattr(client, "_places", None), "place", None)
    step, lane = (4, place % 4) if type(place) is int else (1, 0)
    last = now - (now - lane) % step
    return random.choice([second for second in range(last, now - SECOND_SPAN, -step) if second != forgotten])


def _search_second(worker, task, forgotten=None):
    """(second, kept): the second this miner's search of this audit began and its kept record, read again when this
    very search (same chain, miner, report and place) began less than its hold ago; else now and None, written
    before the door is asked. Called under the cards' claim (perform), so a sibling card never reads a second another one is using.
    forgotten: the second its door forgot, never named again."""
    path, record, now = _search_file(worker, task), _search_record(worker, task), int(time.time())
    if path is None:
        return _own_second(worker, now, forgotten), None
    if forgotten is None:
        try:
            kept = json.loads(path.read_text())
            since = kept.get("since")
            if ({k: kept.get(k) for k in record} == record and type(since) is int
                    and 0 <= now - since < reserved_seconds(record["genesis"], since)):
                return since, kept
        except (OSError, ValueError, KeyError, TypeError, AttributeError):
            pass
    now = _own_second(worker, now, forgotten)
    try:
        path.parent.mkdir(parents=True, exist_ok=True)
        part = path.with_suffix(".part")
        part.write_text(json.dumps(dict(record, since=now, card=_card(worker))))
        os.replace(part, path)
        for old in path.parent.glob("*.json"):  # searches past their hold are never taken again
            try:
                began = json.loads(old.read_text())["since"]
                if old != path and now - began >= reserved_seconds(record["genesis"], began):
                    old.unlink()
            except (OSError, ValueError, KeyError, TypeError):
                pass
    except OSError:
        pass  # not kept: a restart asks for a new search, as before
    return now, None


_sending, _sending_lock = set(), Lock()


def _known(seen):
    """Did the door hold this search before it was ever asked for it? Read in the reply to the very first question: after
    a lost reply, the search it knows may be this one."""
    return bool(seen) and isinstance(seen[0], dict) and seen[0].get("known") is True


def _not_mine(worker, task):
    """Another computer of this identity named the same second first: that search is its own, not kept here."""
    path = _search_file(worker, task)
    if path is not None:
        try:
            path.unlink(missing_ok=True)
        except OSError:
            pass


def _keep_answer(worker, task, since, body):
    """The answer computed for this search, kept with its second and draw until its door confirms it."""
    path = _search_file(worker, task)
    if path is None:
        return
    try:
        part = path.with_suffix(".part")
        part.write_text(json.dumps(dict(_search_record(worker, task), since=since, card=_card(worker),
                                        beacon=task.job.draw.beacon, answer=body)))
        os.replace(part, path)
    except (OSError, TypeError, ValueError):
        pass


def _forget_search(worker, task, since):
    """Once its door confirmed the answer of this very search (same second)."""
    path = _search_file(worker, task)
    if path is None:
        return
    try:
        if json.loads(path.read_text()).get("since") == since:
            path.unlink()
    except (OSError, ValueError, AttributeError):
        pass


# Audits taken while their card computes something else: {key: (claim, the door's decision, when)}.
_ahead, _ahead_lock = {}, Lock()
AHEAD_SECONDS = TAKE_HOLD_SECONDS / 2  # used within it, or asked again: far from the end of the yes


def _ahead_key(worker, task):
    report = task.job.draw.report
    return id(worker), report.request, report.identity, task.slot, task.job.draw.beacon


def _drop_ahead(worker, age):
    """This card did not compute them in time: their claims are let go, their yes lapses by itself."""
    with _ahead_lock:
        old = [key for key, (_, _, at) in _ahead.items() if key[0] == id(worker) and time.monotonic() - at > age]
        claims = [_ahead.pop(key)[0] for key in old]
    for claim in claims:
        if claim is not None:
            _release_claim(claim)


def _card_claim(worker, task):
    """None when this miner has no sibling cards (no shared folder); False when another card holds the audit, or the
    claim cannot be taken (the audit waits: never computed without it); else the open claim, released by
    _release_claim once this card is done. An operating system lock: a card that dies releases it at once, and the
    file is never removed, so two cards can never both hold it (Astra, 20 Dec 2026). The root is read on the door
    client: perform gets the audit handoff, whose client the worker set it on (desktop_light_worker)."""
    client = getattr(worker, "client", worker)
    root = getattr(client, "card_root", None)
    if root is None:
        return None
    report = task.job.draw.report
    # Never the draw (Astra, 20 Dec 2026): a search redrawn on another one keeps its claim, and no sibling takes it.
    name = hashlib.sha256(repr((report.request, report.identity.hex(), task.slot))
                          .encode()).hexdigest()[:40]
    try:
        folder = Path(root) / "audit-claims"
        folder.mkdir(parents=True, exist_ok=True)
        claim = open(folder / name, "a+b")
    except OSError:
        return False
    try:
        if os.name == "nt":
            import msvcrt
            claim.seek(0)
            msvcrt.locking(claim.fileno(), msvcrt.LK_NBLCK, 1)
        else:
            import fcntl
            fcntl.flock(claim.fileno(), fcntl.LOCK_EX | fcntl.LOCK_NB)
    except OSError:
        claim.close()
        return False
    return claim


def _release_claim(claim):
    try:
        if os.name == "nt":
            import msvcrt
            claim.seek(0)
            msvcrt.locking(claim.fileno(), msvcrt.LK_UNLCK, 1)
    except OSError:
        pass
    finally:
        claim.close()


class _SearchOutranked(Exception):
    """Another miner's search of this audit ranks first: this one stops (SEARCH_CHECK_SECONDS)."""


VIEW_DEPTH = 2048  # blocks of a tip's ancestry kept in memory; an older height is asked of Core


class _ChainView:
    """The ancestors of one tip: {height: block hash} and {height: header time}, never changed once built."""
    __slots__ = ("tip", "height", "hashes", "times")

    def __init__(self, tip, height, hashes, times=()):
        self.tip, self.height, self.hashes, self.times = tip, height, dict(hashes), dict(times)


class AutonomousRounds:
    """Single indexer in OpenAuditService.step, concurrent signed work/answer requests.

    No remote mining request waits for the historical block scan, and a restart
    resumes it where it stopped (ReportIndex).
    """
    def __init__(self, service, curve, admits, store=None):
        self.service, self.curve, self.admits = service, curve, admits
        self.store = store  # beside the index: the audits of finished reports survive a restart
        self._save_lock, self._saved, self._restored = Lock(), None, store is None
        self.index = ReportIndex(service.genesis, store)
        self.lock = RLock()
        self.head = None
        self.height = None
        # Bench zero-doublon36 (20 Dec 2026): the relay thread waited up to 2.4 s on Core for getblockhash while Core
        # connected a block, so a reservation reached a neighbour 3 s late. A block's height never changes: asked
        # once. The branch is read from an immutable view of one tip's ancestors, built by refresh (never by the
        # relay thread), as Bitcoin Core's CChain::Contains does; it answers only for its own tip (Astra 07:20).
        self._heights = {}  # block hash -> height (headers never change height)
        self._views = {}  # tip hash -> _ChainView of its ancestors; the last two tips
        self._target = threading.local()  # .tip: the tip a refresh on this thread is rebuilding for
        self.pending = {}
        self.jobs = {}
        self.draws = {}  # subject -> its draw at this head, for the ticket table
        self.answers = {}
        self.disputes = {}  # subject -> {(actor, slot): wire}: searches that differ from the miner's deposit
        self.announce = None  # the neighbour relay's publish_soon, once it carries DepositAnswerKind
        self.offers_from = 0  # LISTEN_SECONDS after the first head read and after the neighbours come back
        self.neighbours = None  # the relay's count of neighbours, once it carries these pieces
        self.in_contact = False
        self.incomplete = False
        # Finished reports not in a block yet, audited on the tip their auditor read (Alex, 16 Dec 2026: "les
        # audits deviennent affectables dès que la ligne est orange"): request -> (job, draw, anchor height).
        # Their answers are kept under prior_key(request) until a block holds the report.
        self.prior = {}
        # Tickets settled on a draw from before their block: request -> (job, draw, anchor height, answers). The Gold of
        # such a ticket can still win a later block, where Core reads its audits again (_follow_places).
        self.settled_draws = {}
        self.offered = {}  # subject or prior_key(request) -> {(slot, actor)}: who an audit was handed to, never shown
        self.anchors = {}  # subject -> anchor height of a placed report audited before its block
        # The ticket table is the same on every node (Alex, 17 Dec 2026): the audits taken and answered before a
        # block travel between neighbours. Two nodes may have drawn one report on two blocks; see _choose.
        self.rivals = {}  # (request, report id) -> {beacon: (height, {slot: answer})}: answers on another draw
        self.adopted = set()  # (request, beacon): draws taken from a neighbour, left if Core refuses their receipt
        self.refused = set()  # (request, beacon) of such a refusal
        self.takes = {}  # (request, report id) -> {(beacon, slot): signed piece}: the audits a miner took
        self.searches = {}  # the same, for a take signed as its search began (SEARCH_TAKEN)
        # (request, report id) -> {slot: {signature: (actor, end, since)}}: the takes of an audit, here or at a
        # neighbour, first come first; violet, and closed to the other miners, until TAKE_HOLD_SECONDS are over. A
        # miner signs again as its search begins (since), held by _held_for; one that stops delays it once.
        self.held = {}
        self.grants = {}  # (report key, slot) -> the owner's last yes: seq, actor, since, take, beacon, by, piece
        self.silent = {}  # {door: second of its last announcement when it left a search without an answer}
        self.views = []  # [(doors, second they were replaced)]: a door decides only what it owned all along
        # (report key, slot, signature) -> beacon: the draw a take or search was signed on. An answer set aside on
        # another draw gives back the takes of that draw only, never a take its miner signed since on the chosen one.
        self.drawn_takes = {}
        # (report key, beacon, slot, miner): answers set aside on that draw. A take of theirs that arrives after its
        # answer (the relay keeps no order between kinds) holds nothing (Astra NON-GO 13:50, point 1).
        self.given = set()
        self.touched = set()  # requests a neighbour changed while refresh was reading Core: kept as they are now
        self.follow_begun = False  # a block was read: the draws of the audits under way are looked at again, once

    def _index(self, rules, height):
        """True once every block since the activation was read; the newest ones come first."""
        call = self.service.rpc.call
        from open_gold_audits import reports_in_block

        def block_hash(h):
            return call("getblockhash", [h])

        def read(h):  # the tip's reports are shown at once, their audits need its child
            at = block_hash(h)
            block = call("getblock", [at, 2])
            _require(block["height"] == h and block["hash"] == at, "Changed inclusion")
            parent = block["previousblockhash"]
            return at, parent, tuple(reports_in_block(rules, block, self.service.genesis, VALIDATED, validated,
                                              lambda report, lease: self.admits(parent, h, report, lease), lambda: ()))
        return self.index.advance(rules.autonomous_audits_from, height, block_hash, read)

    def refresh(self):
        # Every branch question of this pass is about the tip it is rebuilt for, never about the head it replaces
        # (Astra 07:20: a reorganisation read at the new tip must not reuse the old tip's yes).
        try:
            return self._refresh()
        finally:
            self._target.tip = None

    def _refresh(self):
        service = self.service
        head = service.gateway._head()
        if not head.get("ready"):
            return
        self._listen()
        rules = rules_for(service.genesis)
        tip, height = head["head_hash"], head["head_height"]
        self._follow(tip, height)  # before self.head becomes tip: the relay thread then reads the branch from memory
        self._target.tip = tip
        if not rules.autonomous_audits_active(height):
            # A reorganisation can cross activation itself. Never carry a
            # pending pair over that boundary, even if the request recurs.
            with self.lock:
                for subject in self.jobs:
                    service._drop_receipt(subject)
                self.head = self.height = None
                self.incomplete = False
                self.answers.clear()
                self.disputes.clear()
                self.jobs.clear()
                self.draws.clear()
                self.pending.clear()
            return
        self._restore(rules)
        with self.lock:
            self.touched = set()
        if self.head != tip or self.incomplete:
            jobs, draws, unread = {}, {}, set()
            # Complete only when the last block read is this tip, not its rival of the same height.
            incomplete = not self._index(rules, height) or not self.index.stands_on(tip)
            pending = self.index.pending()
            ahead = getattr(service, "_draws_ahead", None)
            if ahead is not None:  # every draw of this tip in one Core call; what it misses is read one by one below
                ahead(tip, [(placed.deposit.report.range_number, placed.member) for placed in pending.values()])
            for subject, placed in list(pending.items()):
                r = placed.deposit.report
                try:
                    draw = service._draw_at(tip, r.range_number, None, placed.member)
                    if not draw:
                        unread.add(subject)
                    if (not draw or draw.get("claim_block") != placed.block
                            or draw.get("report_id") != r.identity[::-1].hex()):
                        incomplete = True
                        continue
                    if draw["audited"]:
                        pending.pop(subject)
                        if self.index.stands_on(tip):
                            self.index.settle(subject)
                        continue
                    draws[subject] = draw
                    if rules.audit_anchor_height(placed.height) <= height:  # its anchor block is on the branch
                        jobs[subject] = AuditJob.from_draw(rules, placed, height, draw), draw
                except (KeyError, TypeError, ValueError, CoreRpcError):
                    incomplete = True
            # A report audited before its block keeps its draw and its answers once a block holds it.
            moved, anchors = {}, {}
            silent = self._follow_places(rules, height, pending)
            incomplete |= bool(silent)
            jobs.update(silent)
            with self.lock:
                prior, kept = dict(self.prior), {s: (self.jobs.get(s), a) for s, a in self.anchors.items()}

            def on_branch(block, at):
                """A Core that does not answer erases no audit: what is held stays, read again at the next turn."""
                nonlocal incomplete
                found = self._on_branch(block, at)
                incomplete |= found is None
                return found is not False
            anchors.update((subject, kept[subject][1]) for subject in silent if subject in kept)
            for subject, placed in pending.items():
                old, anchor = kept.get(subject, (None, None))
                if (old is not None and old[0].prior and old[0].placed == placed and
                        self._in_reach(rules, placed.height, anchor) and on_branch(old[0].draw.beacon, anchor)):
                    jobs[subject], anchors[subject] = old, anchor  # same job: its answers stay
                    continue
                held = prior.get(placed.deposit.report.request)
                if (held is None or not self._in_reach(rules, placed.height, held[2]) or
                        placed.deposit != held[0].placed.deposit or not on_branch(held[0].draw.beacon, held[2])):
                    continue
                key = prior_key(placed.deposit.report.request)
                with self.lock:
                    answers, taken = dict(self.answers.get(key, {})), set(self.offered.get(key, ()))
                    refused = (placed.deposit.report.request, held[0].draw.beacon) in self.refused
                # Always this draw, answered or not (bench 54, 21 Dec 2026): a node that kept it only once it had seen
                # an answer or a take used Core's draw of the block instead, so two nodes handed the same report on
                # two draws, one answer was dropped and its audit computed again. The draw a report had before its
                # block, while the block can still settle it, is the one every node that saw it uses.
                if not refused:
                    jobs[subject] = held[0].placed_in(placed), held[1]
                    moved[subject], anchors[subject] = (answers, taken, key), held[2]
            if service._head() != tip:
                return
            self.index.keep()
            with self.lock:
                incomplete |= self._merge_touched(rules, pending, jobs, moved, anchors)
                for subject in unread - jobs.keys():  # asked again at the next turn: its answers stay meanwhile
                    old = self.jobs.get(subject)
                    if old is not None and not old[0].prior and old[0].placed == pending[subject]:
                        jobs[subject] = old
                dropped = {}  # subject -> answers of its old draw, dropped while the report stays here
                for subject, (old, _) in self.jobs.items():
                    new = jobs.get(subject)
                    if not new or not self._same(old, new[0]):
                        lost = self.answers.pop(subject, None)
                        if new and lost:
                            dropped[subject] = old.draw.beacon, lost
                        self.disputes.pop(subject, None)
                        self.offered.pop(subject, None)
                        if subject not in moved:
                            self.held.pop(_report_key(old), None)
                        if new or subject in pending:
                            service._drop_receipt(subject)
                for subject, (answers, taken, key) in moved.items():
                    # The answers read at the start of the turn, and those that came in since (bench zero-doublon39,
                    # 20 Dec 2026: one came 2 s before the block, was left behind, and the door handed the other
                    # audit of the report to the same miner).
                    late = dict(self.answers.get(key, {}))
                    self.answers[subject] = self._merge_pair(jobs[subject][0], self.answers.get(subject, {}),
                                                             answers, late)
                    self.offered.setdefault(subject, set()).update(taken | set(self.offered.get(key, ())))
                for subject, (beacon, lost) in dropped.items():  # their slots are handed out again on the new draw
                    self._give_back(jobs[subject][0], self.answers.get(subject, {}), lost, beacon)
                self.anchors = anchors
                if self.head is None and self.neighbours is not None:
                    self.offers_from = time.monotonic() + LISTEN_SECONDS
                self.head, self.height, self.incomplete = tip, height, incomplete
                self.pending, self.jobs, self.draws = pending, jobs, draws
                self.follow_begun = True
        # A report finished since the last look is offered at once, not at the next block (Alex, 16 Dec 2026).
        with self.lock:
            same, held, pending, incomplete = self.head == tip, dict(self.prior), dict(self.pending), self.incomplete
            self.touched = set()
        if same:
            if incomplete:  # blocks still to read: nothing new is offered, and nothing held is lost
                placed = {p.deposit.report.request for p in pending.values()}
                prior = {request: kept for request, kept in held.items() if request not in placed}
            else:
                prior = self._prior_jobs(rules, tip, height, pending, held)
            current = prior is not None and service._head() == tip
            with self.lock:
                if current:
                    prior.update((r, self.prior[r]) for r in self.touched if r in prior and r in self.prior
                                 and self._on_branch(self.prior[r][0].draw.beacon, self.prior[r][2]) is True)
                    for request, (job, _, _) in self.prior.items():
                        if request not in prior:  # placed in a block since: its answers go with it (same draw)
                            self._carry_prior(request, job)
                        # Gone, or drawn again on another tip: the answers of the old draw are worthless.
                        if request not in prior or prior[request][0].draw.beacon != job.draw.beacon:
                            self.answers.pop(prior_key(request), None)
                            self.disputes.pop(prior_key(request), None)
                            self.offered.pop(prior_key(request), None)
                        if request in prior and prior[request][0].draw.beacon != job.draw.beacon:
                            self.held.pop(_report_key(job), None)
                    self.prior = prior
                    if self.follow_begun:
                        self.follow_begun = False
                        self._follow_begun()
                    self._note_arrivals()
                    self._count_idle()
                    self._forget()
        self._wake_visible()
        self._save()
        # A temporarily unavailable preview never consumes the answers.
        with self.lock:
            ready = [s for s, pair in self.answers.items() if len(pair) == 2 and not s.startswith(PRIOR)]
        for subject in ready:
            self._qualify(subject)

    def _listen(self):
        """Neighbours that come back, after a restart or a network cut, first tell what they answered meanwhile: no
        audit is handed out for LISTEN_SECONDS. A neighbour that comes and goes in a loop never closes the offers
        for more than half the time."""
        if self.neighbours is None:
            return
        try:
            contact = self.neighbours() > 0
        except Exception:
            return
        now = time.monotonic()
        with self.lock:
            if contact and not self.in_contact and now >= self.offers_from + LISTEN_SECONDS:
                self.offers_from = now + LISTEN_SECONDS
            self.in_contact = contact

    def _height_of(self, block):
        """A header's height, asked of Core once: it never changes. None when Core cannot tell now."""
        with self.lock:
            known = self._heights.get(block)
        if known is not None:
            return known
        height = self.service._header_height(block)
        if type(height) is int:
            with self.lock:
                if len(self._heights) >= 4096:
                    self._heights.clear()
                self._heights[block] = height
        return height

    def _wake_visible(self):
        """The takes waiting for a report are judged again once this node shows it (prior or jobs), not when it was
        written: TakenKind finds a report only there (Astra 07:45). Outside the lock; deadlines untouched."""
        with self.lock:
            visible = {("report", job.draw.report.identity[::-1].hex())
                       for job in [entry[0] for entry in self.jobs.values()] + [entry[0] for entry in self.prior.values()]
                       if job is not None}
            new, self._visible = visible - getattr(self, "_visible", set()), visible
        wake = getattr(self, "wake", None)
        if new and callable(wake):
            try:
                wake(new)
            except Exception:
                pass  # a wake only saves time: the takes keep their own retries

    def _follow(self, tip, height):
        """The ancestors of tip, from the view of the previous tip down to their fork point (CChain::SetTip). The
        ancestry of one block hash never changes, whatever Core does next: the view is exact for that tip."""
        call = self.service.rpc.call
        with self.lock:
            if tip in self._views:
                return
            older = max(self._views.values(), key=lambda v: v.height, default=None)
        hashes, times, at, h = {}, {}, tip, height
        try:
            while h >= 0 and height - h < VIEW_DEPTH:
                if older is not None and older.hashes.get(h) == at:
                    hashes.update((k, v) for k, v in older.hashes.items() if k <= h and height - k < VIEW_DEPTH)
                    times.update((k, v) for k, v in older.times.items() if k in hashes)
                    break
                header = call("getblockheader", [at])
                _require(header["hash"] == at and header["height"] == h, "Changed header")
                hashes[h] = at
                if type(header.get("time")) is int:
                    times[h] = header["time"]  # the clock of prior_anchor_allowed
                at, h = header.get("previousblockhash"), h - 1
                if at is None:
                    break
        except Exception:  # the view only saves Core calls: whatever fails, the branch is asked of Core as before
            return
        view = _ChainView(tip, height, hashes, times)
        with self.lock:
            self._views = {t: v for t, v in self._views.items() if v.height >= height - 1 and t != tip}
            while len(self._views) >= 2:
                self._views.pop(min(self._views, key=lambda t: self._views[t].height))
            self._views[tip] = view

    def _on_branch(self, block, height, tip=None):
        """Whether block is at height on the branch of tip (this node's head when not given). Answered from the view
        of that tip when there is one; else asked of Core. None when Core does not answer: its silence says nothing
        of the branch."""
        target = getattr(getattr(self, "_target", None), "tip", None)
        with self.lock:
            view = self._views.get(tip or target or self.head)
        if view is not None and type(height) is int:
            if height > view.height:
                return False
            known = view.hashes.get(height)
            if known is not None:
                return known == block
        try:
            return self.service.rpc.call("getblockhash", [height]) == block
        except (CoreRpcError, CoreRpcUnavailable, OSError, ValueError):
            return None

    def _in_reach(self, rules, claim, anchor, unknown=True):
        """rules.prior_anchor_allowed on this node's branch, its times read from memory. A report not yet in a block
        is judged as Core will: on the tip, the parent of the next block. `unknown` when the times are not read yet:
        what is held stays, as for a branch Core does not answer about (_on_branch)."""
        if not rules.prior_anchor_timed(claim):
            return rules.prior_anchor_allowed(claim, anchor)
        target = getattr(getattr(self, "_target", None), "tip", None)
        with self.lock:
            view = self._views.get(target or self.head)
        times = view.times if view is not None else {}
        allowed = rules.prior_anchor_allowed(claim, anchor, times.get(claim - 1), times.get(anchor))
        return unknown if allowed is None else allowed

    def _follow_places(self, rules, height, pending):
        """A report audited before its block, whose block left the branch, is a finished report in no block again: its
        draw, its answers and the searches under way stay with it, whatever block holds it next. Two blocks 71 (bench
        zero-doublon66, 22 Dec 2026): in the other one, the report was taken for a new one, drawn again, and its audit
        under way for 51 s was handed to a second miner. The same for a ticket held by another Gold's block whose own
        Gold wins a later one: Core reads its audits again there, under another subject, and ticket 906, answered 90 s
        before, was drawn again and computed twice (bench zero-doublon73, 22 Dec 2026, blocks 45 and 46, 10 s apart).
        Returns the jobs Core could not place: kept as they are."""
        golds = {p.deposit.report.request for p in pending.values() if not p.path}
        with self.lock:
            self.settled_draws = {request: kept for request, kept in self.settled_draws.items()
                                  if self._in_reach(rules, height + 1, kept[2])}
            for request in golds & self.settled_draws.keys() - self.prior.keys():
                job, draw, anchor, self.answers[prior_key(request)] = self.settled_draws.pop(request)
                self.prior[request] = job, draw, anchor
                self.adopted.add((request, job.draw.beacon))  # Core judges it for the Gold (_leave)
            held = [(subject, job, draw, self.anchors[subject] if job.prior else
                     rules.audit_anchor_height(job.placed.height)) for subject, (job, draw) in self.jobs.items()
                    if (subject in self.anchors if job.prior else job.placed.path and self._in_reach(
                        rules, job.placed.height + 1, rules.audit_anchor_height(job.placed.height)))]
        silent = {}
        for subject, job, draw, anchor in held:
            placed = pending.get(subject)
            here = placed == job.placed if placed is not None else self._on_branch(job.placed.block, job.placed.height)
            request = job.draw.report.request
            if job.placed.path and here:
                if request in golds:
                    here = False
                elif placed is None:
                    prior, drawn = self._drawn_on(job, draw, job.draw.beacon, anchor)
                    with self.lock:
                        self.settled_draws[request] = (_unplaced(prior), drawn, anchor,
                                                       dict(self.answers.get(subject, {})))
            drawn = here is False and self._on_branch(job.draw.beacon, anchor)
            if here is None or drawn is None:
                silent[subject] = job, draw
            if here is not False or not drawn:
                continue
            prior, draw = self._drawn_on(job, draw, job.draw.beacon, anchor)
            with self.lock:
                if request in self.prior or self.jobs.get(subject, (None,))[0] is not job:
                    continue
                del self.jobs[subject]
                self.anchors.pop(subject, None)
                self.prior[request] = _unplaced(prior), draw, anchor
                if request in golds:
                    self.adopted.add((request, prior.draw.beacon))
                self.service._drop_receipt(subject)
                for kept in (self.answers, self.offered, self.disputes):
                    if subject in kept:
                        kept[prior_key(request)] = kept.pop(subject)
        return silent

    # ------------------------------------------------------- audits of finished reports, between neighbours
    def _merge_touched(self, rules, pending, jobs, moved, anchors):
        """What neighbours brought while refresh was reading Core for this new block is kept, without reading again:
        among hundreds of nodes a message always comes meanwhile. True when a draw must be asked again at the next
        turn. Caller holds the lock."""
        again = False
        for subject, placed in pending.items():
            request = placed.deposit.report.request
            if request not in self.touched:
                continue
            job, held = self.jobs.get(subject, (None,))[0], self.prior.get(request)
            # What arrived meanwhile was judged at the old head: kept only when its draw is on the branch of the
            # tip this pass rebuilds for, else a reorganised-away beacon came back (Astra 07:45). Unsure: next turn.
            carried = (subject in self.anchors and job is not None and job.placed == placed
                       and self._on_branch(job.draw.beacon, self.anchors[subject]))
            kept = (held is not None and held[0].placed.deposit == placed.deposit
                    and self._on_branch(held[0].draw.beacon, held[2]))
            if carried is None or kept is None:
                again = True
            if carried:
                jobs[subject], anchors[subject] = self.jobs[subject], self.anchors[subject]
                moved.pop(subject, None)
            elif kept and self._in_reach(rules, placed.height, held[2]):
                key = prior_key(request)
                answers, taken = dict(self.answers.get(key, {})), set(self.offered.get(key, ()))
                if (request, held[0].draw.beacon) not in self.refused:  # answered or not (bench 54, see refresh)
                    jobs[subject] = held[0].placed_in(placed), held[1]
                    moved[subject], anchors[subject] = (answers, taken, key), held[2]
            elif subject in jobs and (request, jobs[subject][0].draw.beacon) in self.refused:
                del jobs[subject]
                anchors.pop(subject, None)
                if job is not None and job.placed == placed:
                    jobs[subject] = self.jobs[subject]
                again = True
        return again

    def _find(self, request, report_id):
        """(key, job, draw, anchor height) of this exact report, in a block or not, or None. Caller holds the lock."""
        held = self.prior.get(request)
        if held is not None and held[0].draw.report.identity[::-1].hex() == report_id:
            return (prior_key(request), *held)
        for subject, (job, draw) in self.jobs.items():
            r = job.draw.report
            if r.request == request and r.identity[::-1].hex() == report_id:
                anchor = self.anchors.get(subject)
                return subject, job, draw, (rules_for(self.service.genesis).audit_anchor_height(job.placed.height)
                                            if anchor is None else anchor)
        return None

    def _anchor_verdict(self, job, beacon):
        """The height of a block an audit before the report's block may be drawn on, None when this node cannot
        tell yet, STALE when it is out of reach."""
        if beacon == job.draw.beacon and job.prior:
            return self._height_of(beacon)
        height = self._height_of(beacon)
        if type(height) is not int or not self._on_branch(beacon, height):
            return None
        with self.lock:
            claim = job.placed.height if job.placed.block is not None else (self.height or 0) + 1
        rules = rules_for(self.service.genesis)
        if job.placed.block is not None and height == rules.audit_anchor_height(claim):
            # The report's official anchor (its own block): never stale. A node that drew this audit before the
            # block judged a take there "stale", held nothing and handed the same audit to a second miner (bench
            # 19 Dec 2026, 6 of the last 7 benches: audits computed by two miners at the same time).
            return height
        if height >= claim:
            return None if job.placed.block is None else STALE
        allowed = self._in_reach(rules, claim, height, None)
        return None if allowed is None else height if allowed else STALE

    def _drawn_on(self, job, draw, beacon, height):
        """This report's audit on the block a neighbour drew it on. Core gives a draw for its own tip only: the
        interval and the auditors come from this node's draw, the samples from that block. Core still judges the
        receipt on its own draw at that block, and a refusal brings this node back to its own (_qualify)."""
        if job.prior and job.draw.beacon == beacon:
            return job, draw
        rules, r = rules_for(self.service.genesis), job.draw.report
        draw = dict(draw, prior=True, beacon=beacon, window=rules.draw.window(0),
                    seed=open_audit_seed(r.chain, beacon, r.request, r.identity[::-1].hex()))
        other = AuditJob.from_prior_draw(rules, Placed(job.placed.deposit, None, None, 0, ()), height, draw)
        return (other if job.placed.block is None else other.placed_in(job.placed)), draw

    def _choose(self, request, report_id):
        """One draw per report, the same on every node that holds the same answers: the one with both answers,
        else the oldest one answered; this node's own while nobody answered. Caller holds the lock."""
        key, job, draw, anchor = self._find(request, report_id)
        if key in self.service.receipt_pieces and len(self.answers.get(key, {})) == 2:
            return  # Core already accepted the receipt of these two answers: no draw replaces them
        known = {beacon: held for beacon, held in self.rivals.get((request, report_id), {}).items() if held[1]}
        own = self.answers.get(key, {})
        if own:
            known[job.draw.beacon] = anchor, own
        # The draw of a search that has its owner's yes counts before any answer: the two audits of one report agree
        # on their draw as they begin, never once one is computed (bench zero-doublon64, 21 Dec 2026, ticket 227: a
        # report finished 1 s before a block, one audit computed on each side of it, one of them for nothing).
        for slot in (0, 1):
            grant = self._granted((request, report_id), slot)
            if grant and grant["beacon"] not in known:
                height = anchor if grant["beacon"] == job.draw.beacon else self._anchor_verdict(job, grant["beacon"])
                if type(height) is int:
                    known[grant["beacon"]] = height, {}
        if not known:
            return
        beacon = min(known, key=lambda b: (-len(known[b][1]), known[b][0], b))
        if beacon == job.draw.beacon:
            self._give_back_rivals((request, report_id), job, own)
            return
        height, answers = known[beacon]
        rivals = self.rivals.setdefault((request, report_id), {})
        if own:
            rivals[job.draw.beacon] = anchor, dict(own)
        rivals.pop(beacon, None)
        job, new = self._drawn_on(job, draw, beacon, height)
        self.answers[key] = self._one_author(job, answers)
        self.disputes.pop(key, None)
        if key.startswith(PRIOR):
            self.prior[request] = job, new, height
        else:
            self.jobs[key], self.anchors[key] = (job, new), height
        self.adopted.add((request, beacon))
        self._give_back_rivals((request, report_id), job, self.answers[key])

    def _follow_begun(self):
        """A yes can name a block this node had not read when it came: its report kept another draw here, its other
        audit was handed on that one, and the audit already under way was computed again (bench of Beta 144, 24 Dec
        2026, twice in 664). Asked again once the block is read, for the few places under way. Caller holds the
        lock."""
        begun = {}
        for (report, slot), grant in self.grants.items():
            if self._granted(report, slot) is grant:
                begun.setdefault(report, set()).add(grant["beacon"])
        if not begun:
            return
        drawn = {_report_key(job): job.draw.beacon for job, *_ in (*self.jobs.values(), *self.prior.values())}
        for report, beacons in begun.items():
            if report in drawn and beacons != {drawn[report]}:
                self._choose(*report)

    def _give_back(self, job, kept, lost, beacon):
        """Answers this report no longer counts (lost, {slot: answer}: set aside on another draw, or dropped with an
        old draw) while it stays with this job and its answers (kept). An answer is never lost unseen: the take of
        its author on a slot the job still lacks ends here, and that slot is handed to another miner at once (bench
        zero-doublon40, 20 Dec 2026: D answered audit 0 of report 23 on the report's own block, the other doors
        held its draw before the block, D's search held audit 0 for its hour on every door and nobody computed it
        again). Caller holds the lock."""
        report, now = _report_key(job), time.monotonic()
        takes, drawn = self.held.get(report, {}), getattr(self, "drawn_takes", {})
        if getattr(self, "given", None) is None:
            self.given = set()
        for slot, answer in lost.items():
            if slot in kept:
                continue
            self.given.add((report, beacon, slot, answer.actor))
            for signature, (who, end, began) in list(takes.get(slot, {}).items()):
                # Only a take signed on that very draw: one whose draw is unknown here is never given back on this
                # alone (Astra NON-GO 13:50, point 2: it may be its miner's new search on the chosen draw).
                if who == answer.actor and now < end and drawn.get((report, slot, signature)) == beacon:
                    takes[slot][signature] = who, 0, began
                    self.service.stats["given_back"] = self.service.stats.get("given_back", 0) + 1

    def _give_back_rivals(self, report, job, kept):
        """Every answer held on another draw of this report than the chosen one (_choose). Caller holds the lock."""
        for beacon, (_, aside) in self.rivals.get(report, {}).items():
            if beacon != job.draw.beacon:
                self._give_back(job, kept, aside, beacon)

    def _count_idle(self):
        """A search held to the end of its lease while its audit got no answer: the audit waited an hour for nothing
        (bench counter). Counted once: it then ends at 0. Caller holds the lock."""
        now = time.monotonic()
        for subject, job in [*((prior_key(request), job) for request, (job, *_) in self.prior.items()),
                             *((subject, job) for subject, (job, _) in self.jobs.items())]:
            for slot, takes in self.held.get(_report_key(job), {}).items():
                for signature, (who, end, began) in takes.items():
                    if began is not None and 0 < end <= now:
                        takes[signature] = who, 0, began
                        self.service.stats["held_idle"] += slot not in self.answers.get(subject, ())

    def _forget(self):
        """Keep nothing of a report that is settled or out of its hour. Caller holds the lock."""
        current = {(job.draw.report.request, job.draw.report.identity[::-1].hex())
                   for job, *_ in (*self.prior.values(), *self.jobs.values())}
        for kept in (self.rivals, self.takes, self.searches, self.held):
            for key in [key for key in kept if key not in current]:
                del kept[key]
        drawn = getattr(self, "drawn_takes", {})
        for key in [key for key in drawn if key[0] not in current]:
            del drawn[key]
        self.given = {key for key in getattr(self, "given", ()) if key[0] in current}
        for key in [key for key in self.grants if key[0] not in current]:
            del self.grants[key]
        requests = {request for request, _ in current}
        self.adopted = {key for key in self.adopted if key[0] in requests}
        self.refused = {key for key in self.refused if key[0] in requests}

    def note_taken(self, actor, head, signature, request, taken, since=None):
        """The audits a miner says it took, signed by it, for the neighbours' tables (violet) and so that no other
        miner is handed them meanwhile. Only those this node handed to it are kept. Not accepted: see _free.
        since: its search begins now. Its take leaves at once; this node waits for the takes that may have crossed
        it, up to the 3 s an answer waits for its block (receive), then tells whether this search goes on."""
        try:
            _check_taken(request, taken)
            _check_since(since)
        except (TypeError, ValueError) as error:
            raise InvalidScope("Expected the audits this miner took") from error
        if since is not None:
            keys = [((number, report), slot, beacon) for number, report, beacon, slot in taken]
            settled = since + HEAD_WAIT_STEPS * HEAD_WAIT_SECONDS + 1  # since is a whole second
            with self.lock:
                asked_again = self._owner_view() is not None and any(
                    self._began(key, slot, actor) == since for key, slot, _ in keys)
            if asked_again:  # asked again before the owner's yes came: that yes is awaited, then told
                self._await_grants(keys)
                settled = 0
            for attempt in range(2):
                with self.lock:
                    again = any(self._began(key, slot, actor) == since for key, slot, _ in keys)
                    outranked = any(self._outranked(key, slot, actor, since) for key, slot, _ in keys)
                    if not again and not outranked:
                        if self._owner_view() is not None and any(
                                self.held.get(key, {}).get(slot, {}).get(signature) for key, slot, _ in keys):
                            return dict(request=request, accepted=False, outranked=False, forgotten=True)
                        if not -SKEW <= since - time.time() <= SKEW:
                            if -self._held_for(since) < since - time.time() < -SKEW:
                                # A search this door does not hold (or no longer): taken again after a cut, it is
                                # told so, and asks for a new one (Astra, 20 Dec 2026). Nothing is held.
                                return dict(request=request, accepted=False, outranked=False, forgotten=True)
                            # As a door of self reservations (04827c29): never a search dated by another clock.
                            raise InvalidScope("A search that does not begin now")
                        break
                    # Asked again while the miner computes (SEARCH_CHECK_SECONDS), or a search another one held here
                    # ranks before: nothing is held or announced again, the second one stops. Asked again before
                    # the first answer's wait is over (its reply lost): answered once that wait is over. Accepted
                    # while this very search is held here; on another draw, that draw is handed (_redraw).
                    if outranked or attempt or time.time() >= settled:
                        held = not outranked and all(self._searching(key, slot, actor, since)
                                                     and self._open_to(key, slot, actor, since)
                                                     and self._allowed(key, slot, actor, since)
                                                     for key, slot, _ in keys)
                        # Before the draw is answered: an audit kept for the end of a long ticket is asked for on its
                        # first draw, and its lease ran out after two minutes (Astra, report 7, 24 Dec 2026).
                        for key, slot, _ in keys if held else ():
                            grant = self._granted(key, slot)
                            if grant and grant["until"] - time.monotonic() < TAKE_HOLD_SECONDS - COMPUTING_SECONDS:
                                self._prolong(key, slot, int(time.time()))
                                grant["told"] = None  # signed and sent by ComputingKind.pieces
                        if held and len(keys) == 1:
                            # None on the same draw, or while the new one cannot be read yet: asked again in 3 s.
                            redraw = self._redraw(*keys[0], actor, since)
                            if redraw is not None:
                                return dict(request=request, accepted=False, outranked=False, redraw=redraw, known=True)
                        reply = dict(request=request, accepted=held, outranked=outranked)
                        if again:
                            reply["known"] = True  # for a computer that never asked (_known); older ones do not look
                        if held and all(self._late(key, slot) for key, slot, _ in keys):
                            reply["late"] = True  # an older miner does not look at it, and keeps its audit
                        return reply
                time.sleep(max(0.0, min(settled - time.time(), HEAD_WAIT_STEPS * HEAD_WAIT_SECONDS + 1)))
        accepted, crossed, foreign, known = True, [], False, False
        with self.lock:
            view = self._owner_view()
            for index, (number, report, beacon, slot) in enumerate(taken):
                found = self._find(number, report)
                if (found is None or found[1].draw.beacon != beacon
                        or (slot, actor) not in self.offered.get(found[0], ())):
                    # Astra, 20 Dec 2026: a search this node cannot hold (report not indexed here yet, another draw,
                    # an offer gone with a new head) was told to go on with nothing held, and another miner was
                    # handed the same audit. A search goes on only once it is held here.
                    if since is not None:
                        accepted = False
                    continue
                if not self._free(found[0], found[1], slot, actor, since):
                    accepted = False
                    continue
                known |= since is not None and self._began((number, report), slot, actor) == since  # it came just now
                if since is not None and self._began((number, report), slot, actor) is None:
                    crossed.append((number, report, slot))
                    if not self._owned_here(view, found[1], slot):
                        foreign = True
                self._hold((number, report), slot, actor, signature, since, beacon)
                if since is not None:
                    self._decide(view, (number, report), slot)
                if since is not None and not self._searching((number, report), slot, actor, since):
                    accepted = False  # the place is full of takes (MAX_TAKES): nothing held, no search
                (self.takes if since is None else self.searches).setdefault((number, report), {})[beacon, slot] = \
                    encode_piece(dict(genesis=self.service.genesis, actor=actor, head=head, request=request,
                                      taken=taken, item=index, signature=signature, **_since(since)))
        known = dict(known=True) if known else {}
        if self.announce is not None:
            self.announce()
        if view is not None:
            self._await_grants([(key, slot, None) for *key, slot in crossed])
        else:  # no other door is known: a take that may cross this one is awaited, then ranked (_hold)
            for _ in range(HEAD_WAIT_STEPS if crossed and foreign else 0):
                time.sleep(HEAD_WAIT_SECONDS)
        with self.lock:
            for number, report, slot in crossed:
                found = self._find(number, report)
                # A place is held for its miner and second, whatever the draw: a "no" while it stays held would keep
                # the audit from everybody for its hour (bench zero-doublon43, 20 Dec 2026, ticket 28: the draw
                # changed during this wait). The search goes on, and its next question gets that draw (_redraw).
                accepted &= (found is not None and self._free(found[0], found[1], slot, actor, since)
                             and self._allowed((number, report), slot, actor, since)
                             and self._searching((number, report), slot, actor, since))
            for number, report, slot in crossed if view is not None and not accepted else ():
                if self._granted((number, report), slot) is None:  # its miner leaves without a yes
                    self.held[number, report][slot][signature] = actor, 0, since
            if accepted and since is not None and len(taken) == 1:
                # The draw changed while the yes was awaited: its miner starts on the new one, not 3 s later.
                number, report, beacon, slot = taken[0]
                redraw = self._redraw((number, report), slot, beacon, actor, since)
                if redraw is not None:
                    return dict(request=request, accepted=False, outranked=False, redraw=redraw, **known)
        return dict(request=request, accepted=accepted, **known)

    def _redraw(self, report, slot, beacon, actor, since):
        """The current offer of this one audit for the miner whose search of it is still held here when only its draw
        changed (a neighbour's earlier answer chose another one, _choose): it goes on with its second and its lease,
        and nobody else is handed it (Astra, 20 Dec 2026, WIZZ zero-doublon15: the search stopped, its hold blocked
        the audit for an hour). None in any other case: the usual refusal. Caller holds the lock."""
        found = self._find(*report)
        if found is None or found[1].draw.beacon == beacon or not self._searching(report, slot, actor, since):
            return None
        subject, job, draw, _ = found
        if (subject in self.service.receipt_pieces or not job.draw.allowed(actor) or self.head is None
                or (subject in self.jobs and subject not in self.draws)
                or not self._free(subject, job, slot, actor, since)):
            return None
        self.offered.setdefault(subject, set()).add((slot, actor))
        p = job.placed
        return dict(head=self.head, head_height=self.height, deposit=p.deposit.script().hex(), block=p.block,
                    height=p.height, position=p.position, path=list(p.path), draw=draw, slots=[slot])

    def _open_to(self, report, slot, actor, since):
        """May this search of this place still be computed (Astra, 20 Dec 2026): no answer, no receipt, the miner
        still admitted, the place free for it. A search taken again after a cut is held only then. Caller holds the
        lock."""
        found = self._find(*report)
        if found is None:
            return False
        subject, job = found[0], found[1]
        return (subject not in self.service.receipt_pieces and job.draw.allowed(actor)
                and self._free(subject, job, slot, actor, since))

    def _searching(self, report, slot, actor, since):
        """Is this very search (miner and second) held here, not outranked? Caller holds the lock."""
        now = time.monotonic()
        return any(who == actor and began == since and now < end
                   for who, end, began in self.held.get(report, {}).get(slot, {}).values())

    def _rows(self):
        """What a restart must not lose: the draw, the answers and the taken audits of every finished report."""
        with self.lock:
            held = [(prior_key(request), job, draw, anchor) for request, (job, draw, anchor) in self.prior.items()]
            held += [(subject, *self.jobs[subject], anchor) for subject, anchor in self.anchors.items()
                     if subject in self.jobs]
            return sorted((job.draw.report.request, job.placed.deposit.script().hex(), json.dumps(dict(
                draw=draw, anchor=anchor, adopted=(job.draw.report.request, job.draw.beacon) in self.adopted,
                answers=[[a.actor, _prior_wire(job, a)] for _, a in sorted(self.answers.get(key, {}).items())],
                taken=sorted(self.offered.get(key, ())), holds=self._hold_times(_report_key(job)),
                signed=[[*at, piece.decode("ascii")] for at, piece in sorted(self.takes.get(
                    (job.draw.report.request, job.draw.report.identity[::-1].hex()), {}).items())],
                searches=[[*at, piece.decode("ascii")] for at, piece in sorted(self.searches.get(
                    (job.draw.report.request, job.draw.report.identity[::-1].hex()), {}).items())],
                began=self._began_times(_report_key(job)), drawn=self._drawn_rows(_report_key(job))), sort_keys=True))
                for key, job, draw, anchor in held if self.answers.get(key) or self.offered.get(key))

    def write_behind(self):
        """From now on the state is written by a thread of its own, never by the audit turn (bench 54, 21 Dec 2026:
        waiting on the shared database and its commit was 1.6 to 2.4 s of a turn, the longest turn 12.5 s). Writes
        coalesce: the thread always writes the latest state. Only a restart reads it; a node that stops between two
        writes checks its answers again on restart (_restore), as after any interrupted write."""
        with self._save_lock:
            if self.__dict__.get("_behind") is None:
                self._behind = threading.Event()
                threading.Thread(target=self._write_behind, name="pgn-audit-state", daemon=True).start()

    def _write_behind(self):
        while True:
            self._behind.wait()
            self._behind.clear()
            try:
                self._write()
            except Exception:  # never stops the writer: the next turn asks again
                self.service.stats["errors"] += 1

    def _save(self):
        behind = self.__dict__.get("_behind")
        if behind is not None:
            behind.set()  # the writer thread takes it; the turn goes on at once
            return
        self._write()

    def _write(self):
        if self.store is None or not self._restored:
            return
        with self._save_lock:
            rows = self._rows()
            if rows == self._saved:
                return
            # Only the rows that changed since the last write (bench 53, 21 Dec 2026: rewriting every row at each
            # turn took 1.9 s of a 4.2 s turn under load). The first write after a start rewrites them all.
            try:
                with closing(sqlite3.connect(self.store, timeout=2)) as db, db:
                    db.execute("CREATE TABLE IF NOT EXISTS prior_audits (chain TEXT, request TEXT, script TEXT, state TEXT)")
                    if self._saved is None:
                        db.execute("DELETE FROM prior_audits")
                        db.executemany("INSERT INTO prior_audits VALUES (?,?,?,?)",
                                       [(self.service.genesis, *row) for row in rows])
                    else:
                        before, after = Counter(self._saved), Counter(rows)
                        removed = before - after
                        if removed:
                            # Scan the snapshot once, then remove exact rows by their existing primary key.
                            db.execute("BEGIN IMMEDIATE")
                            requests = {request for request, _, _ in removed}
                            remaining, ids = removed.total(), []
                            with closing(db.execute("""SELECT rowid,request,script,state FROM prior_audits
                                            WHERE chain=? AND request IN (SELECT value FROM json_each(?))
                                            ORDER BY rowid""",
                                                    (self.service.genesis, json.dumps(sorted(requests))))) as stored:
                                for rowid, request, script, state in stored:
                                    key = request, script, state
                                    if removed[key]:
                                        ids.append((rowid,))
                                        removed[key] -= 1
                                        remaining -= 1
                                        if not remaining:
                                            break
                            db.executemany("DELETE FROM prior_audits WHERE rowid=?", ids)
                        db.executemany("INSERT INTO prior_audits VALUES (?,?,?,?)",
                                       [(self.service.genesis, *row) for row in (after - before).elements()])
                self._saved = rows
            except sqlite3.Error:
                self.service.stats["errors"] += 1  # written again at the next turn

    def _restore(self, rules):
        """Once, after a restart: the audits already taken and answered, each answer checked again."""
        if self._restored:
            return
        try:
            with closing(sqlite3.connect(self.store, timeout=2)) as db:
                found = db.execute("SELECT 1 FROM sqlite_master WHERE name='prior_audits'").fetchone()
                # Restart preserves insertion order for offers of the same age.
                rows = db.execute("SELECT script,state FROM prior_audits WHERE chain=? ORDER BY rowid",
                                  (self.service.genesis,)).fetchall() if found else []
        except sqlite3.OperationalError:
            return  # busy: read at the next turn, and nothing is written over it meanwhile
        except sqlite3.Error:
            rows = []
        for script, state in rows:
            try:
                state = json.loads(state)
                item = Deposit.read(self.service.genesis, bytes.fromhex(script), self.curve, self.service._verify)
                draw, anchor, request = state["draw"], state["anchor"], item.report.request
                job = AuditJob.from_prior_draw(rules, Placed(item, None, None, 0, ()), anchor, draw)
                answers = {}
                for actor, wire in state["answers"]:
                    answer, points = self._judge(job, actor, wire)
                    _require(points is None, "Unexpected stored answer")
                    answers[answer.slot] = answer
                taken = {(slot, actor) for slot, actor in state["taken"] if slot in (0, 1) and type(actor) is str}
                takes = {(beacon, slot): piece.encode("ascii") for beacon, slot, piece in state.get("signed", ())}
                searches = {(beacon, slot): piece.encode("ascii") for beacon, slot, piece in state.get("searches", ())}
                held = self._read_holds(self.service.genesis, state.get("holds", ()), state.get("began", ()))
                drawn = self._read_drawn(_report_key(job), state.get("drawn", ()))
            except (KeyError, TypeError, ValueError):
                continue  # computed again, as before
            with self.lock:
                self.prior[request] = job, draw, anchor
                self.answers[prior_key(request)], self.offered[prior_key(request)] = answers, taken
                self.takes[request, item.report.identity[::-1].hex()] = takes
                self.searches[request, item.report.identity[::-1].hex()] = searches
                self.held[_report_key(job)] = held
                self.drawn_takes.update(drawn)
                if state.get("adopted") is True:
                    self.adopted.add((request, job.draw.beacon))
        self._restored = True

    def audited_reports(self):
        """The reports whose two audits are done here, their block still to come: they wait for it without an hour
        (Alex, 7 Dec 2026). None: this node just started and has not read its audits back yet."""
        with self.lock:
            if not self._restored:
                return None
            held = [*((prior_key(request), request) for request in self.prior),
                    *((subject, job.draw.report.request) for subject, (job, _) in self.jobs.items())]
            return frozenset(request for key, request in held if len(self.answers.get(key, ())) == 2)

    def _staged(self):
        """The signed deposits of the reports finished on this node and not in a block yet; None: unreadable now.

        One row holds them all: sqlite3 gives the interpreter away at each row, and takes it back only after the
        threads that compute. 315 deposits took 2 ms alone and 1.8 s beside four such threads, 0.06 s in one row; at
        each new block a node read them for seconds while its Light Miners waited (bench zero-doublon68, 22 Dec 2026).

        A report past its hour is found by its request, never by walking every report past its hour: this is read
        each second, and nothing ever leaves that table. With 3,734 of them it took 1.1 to 1.6 s of processor each
        time, more than half a core for good on a node that does not even mine (ALEX, 24 Dec 2026)."""
        store = getattr(getattr(self.service.gateway, "gold_settlement", None), "database", None)
        if store in (None, ":memory:"):
            return []
        now = int(time.time())
        try:
            with reading(store, timeout=2) as db:
                (rows,), = db.execute("""SELECT json_group_array(json_array(request_id,report_id,hex(script)))
                                         FROM (SELECT request_id,report_id,script FROM compact_gold_deposits
                                               WHERE genesis=? AND deadline>?
                                               UNION ALL SELECT * FROM (SELECT d.request_id,d.report_id,d.script
                                               FROM (SELECT DISTINCT value FROM json_each(?)) j
                                               CROSS JOIN compact_gold_deposits d
                                               WHERE d.genesis=? AND d.request_id=j.value AND +d.deadline<=?
                                               ORDER BY d.deadline,d.request_id,d.report_id))
                                         WHERE typeof(script)='blob'""",
                                      (self.service.genesis, now, json.dumps(list(self.audited_reports() or ())),
                                       self.service.genesis, now))
            return [(request, report, bytes.fromhex(script)) for request, report, script in json.loads(rows)]
        except sqlite3.Error:
            return None

    def _prior_jobs(self, rules, tip, height, pending, held):
        """Every finished report of this node that no block holds yet, with the draw of the tip its audits
        were first offered on, while a block placing it now could still settle them on that tip. None: unreadable
        now, what is held stays."""
        if not rules.prior_anchor_open(height + 1):
            return {}
        staged = self._staged()
        if staged is None:
            return None
        placed = {p.deposit.report.request for p in pending.values()}
        if self.index.stands_on(tip):
            # Audited in its block, a report leaves pending: each one was then read and asked of Core again at every
            # turn until its deadline, an hour later. After 25 minutes of 25 miners a node read a new block 18 to 26 s
            # late and a miner's answer was refused meanwhile (bench zero-doublon46, WIZZ, 20 Dec 2026).
            placed |= self.index.requests()
        found = {}
        for request, report_id, script in staged:
            if request in placed or request in self.service.settled or type(script) is not bytes:
                continue
            kept = held.get(request)
            if (kept is not None and kept[0].placed.deposit.script() == script and
                    self._in_reach(rules, height + 1, kept[2])
                    and self._on_branch(kept[0].draw.beacon, kept[2]) is not False):
                found[request] = kept
                continue
            try:
                item = Deposit.read(self.service.genesis, script, self.curve, self.service._verify)
                r = item.report
                draw = self.service.rpc.call("getpgngoldpriordraw", [r.range_number, tip, r.request,
                                                                    r.identity[::-1].hex(), r.owner])
                if type(draw) is not dict or draw.get("audited") is not False:
                    continue
                job = AuditJob.from_prior_draw(rules, Placed(item, None, None, 0, ()), height, draw)
                found[request] = job, draw, height
            except (KeyError, TypeError, ValueError, CoreRpcError, CoreRpcUnavailable, OSError):
                continue
        return found

    @staticmethod
    def _same(a, b):
        return (a.placed == b.placed and a.draw.beacon == b.draw.beacon
                and a.draw.universal == b.draw.universal and a.draw.solo == b.draw.solo)

    def _owner_view(self):
        """(doors, this door) when this node hears at least one other door that hands out audits; None otherwise:
        then every door offers every audit, as before. Notes when the doors changed (_decides). Caller holds the
        lock."""
        loads = getattr(getattr(self.service, "gateway", None), "node_loads", None)
        if loads is None or not callable(getattr(loads, "doors", None)):
            return None
        try:
            doors, me = loads.doors(), loads.me()
        except Exception:
            return None
        if not any(door != me for door in doors):
            return None
        now, views = time.monotonic(), self.views
        if not views or views[-1][0] != doors:
            if views:
                views[-1] = views[-1][0], now
            else:
                views.append(((), now))  # a door that starts owned nothing before
            views.append((doors, None))
            views[:] = [v for v in views if v[1] is None or now - v[1] < LISTEN_SECONDS]
        return doors, me

    @staticmethod
    def _place(job, slot):
        # Never the draw: two nodes that hold one report on two draws must name the same owner.
        return _report_key(job) + (slot,)

    def _steady_owner(self, place):
        """The owner of that place in every view of the last LISTEN_SECONDS; None while it changes. A place that
        changes owner is decided by nobody meanwhile: the new owner hears the yes given before."""
        now = time.monotonic()
        owners = {self._owner_of(doors, place) if doors else None for doors, until in self.views
                  if until is None or now - until < LISTEN_SECONDS}
        return owners.pop() if len(owners) == 1 else None

    def _decides(self, view, place):
        """May this door say yes for that place?"""
        return self._steady_owner(place) == view[1]

    def _heard(self, door):
        return self.service.gateway.node_loads.heard(door)

    def _is_silent(self, door):
        """Did this door leave a search without an answer, and not a word from it since? Its places are neither
        offered nor awaited: a card waited 10 s for each of them in turn, up to 58 s (bench zero-doublon60, 21 Dec
        2026, node A stopped)."""
        if door in self.silent and self.silent[door] != self._heard(door):
            del self.silent[door]
        return door in self.silent

    def _granted(self, report, slot):
        """The owner's yes on this place while the search it names is held here; None otherwise. Caller holds the
        lock."""
        grant = self.grants.get((report, slot))
        return grant if grant and self._searching(report, slot, grant["actor"], grant["since"]) else None

    def _allowed(self, report, slot, actor, since):
        """Did the owner of this place say yes to this very search? Caller holds the lock."""
        if self._owner_view() is None:
            return True
        grant = self._granted(report, slot)
        return grant is not None and (grant["actor"], grant["since"]) == (actor, since)

    def _decide(self, view, report, slot):
        """The owner's yes to the first search it holds on a place nobody has. Signed and sent by GrantKind.pieces.
        True when it was given now. Caller holds the lock."""
        if view is None or not self._decides(view, report + (slot,)) or self._granted(report, slot) is not None:
            return False
        found = self._find(*report)
        if found is None:
            return False
        now = time.monotonic()
        for take, (actor, end, began) in self.held.get(report, {}).get(slot, {}).items():
            # A take whose search has not begun yields to a search, as in _free.
            if (began is None or now >= end or slot in self.answers.get(found[0], ())
                    or any(author == actor for author, _ in self.disputes.get(found[0], ()))):
                continue
            last = self.grants.get((report, slot))
            self.grants[report, slot] = dict(
                seq=last["seq"] + 1 if last else 1, actor=actor, since=began, take=take, by=view[1], piece=None,
                until=now + TAKE_HOLD_SECONDS,
                beacon=getattr(self, "drawn_takes", {}).get((report, slot, take), found[1].draw.beacon))
            self._give(report, slot)
            self._choose(*report)
            # The other audit of the report may already stand on another draw, which this take did not know: the yes
            # names the draw that stands, so its miner starts on it. Never a draw kept for want of reading this one.
            grant, now_on = self.grants[report, slot], self._find(*report)[1].draw.beacon
            if grant["beacon"] != now_on and type(self._anchor_verdict(found[1], grant["beacon"])) is int:
                grant["beacon"] = now_on
            return True
        return False

    def _give(self, report, slot):
        """Hold the search the owner said yes to, and nothing else on that place. Caller holds the lock."""
        grant, takes = self.grants[report, slot], self.held.setdefault(report, {}).setdefault(slot, {})
        spent = (report, grant["beacon"], slot, grant["actor"]) in getattr(self, "given", ())
        for signature, (who, _, began) in list(takes.items()):
            if began is not None:
                takes[signature] = who, 0, began
        takes[grant["take"]] = grant["actor"], 0 if spent else grant["until"], grant["since"]

    def _held_for(self, since):
        """How long an audit whose search began at that second is held."""
        return reserved_seconds(self.service.genesis, since)

    def _prolong(self, report, slot, at):
        """The miner told yes still computes at that second: its lease starts again, never past the longest search.
        Caller holds the lock."""
        grant = self.grants[report, slot]
        grant["computing"] = at
        over = grant["since"] + self._held_for(grant["since"])
        grant["until"] = time.monotonic() + min(TAKE_HOLD_SECONDS, over - time.time())
        self._give(report, slot)

    def _await_grants(self, keys):
        """Until the owner decided every one of these places, or GRANT_STEPS are over: that owner is silent."""
        places = [(tuple(key), slot) for key, slot, _ in keys]
        for step in range(GRANT_STEPS + 1):
            with self.lock:
                view = self._owner_view()
                missing = [] if view is None else [
                    self._steady_owner(key + (slot,)) for key, slot in places if self._granted(key, slot) is None]
                if not missing or any(owner is not None and self._is_silent(owner) for owner in missing):
                    return
                if step == GRANT_STEPS:
                    self.silent.update({owner: self._heard(owner) for owner in missing
                                        if owner is not None and owner != view[1]})
            if step < GRANT_STEPS:
                time.sleep(GRANT_STEP_SECONDS)
        self.service.stats["grants_missed"] = self.service.stats.get("grants_missed", 0) + 1

    @staticmethod
    def _owner_of(doors, place):
        """The door that hands out this audit place: the same on every node that hears the same doors (rendezvous
        hashing: a door that comes or goes moves only the places it owns)."""
        return max(doors, key=lambda door: hashlib.sha256(repr((place, tuple(door))).encode()).digest())

    def _owned_here(self, view, job, slot):
        """Is this door the owner of that place: no other door offers it before OWNER_FALLBACK_SECONDS."""
        return view is not None and self._owner_of(view[0], self._place(job, slot)) == view[1]

    def _note_arrivals(self):
        """The fallback counts from the second a report arrives, not from the first miner that asks: that one left
        for a ticket with nothing (bench zero-doublon62, 21 Dec 2026). Caller holds the lock."""
        now, seen = time.monotonic(), self.__dict__.setdefault("offerable", {})
        for job, *_ in (*self.jobs.values(), *self.prior.values()):
            for slot in (0, 1):
                seen.setdefault(self._place(job, slot), now)

    def _offered_here(self, view, job, slot, now):
        """Does this door offer this place now: its owner, or any door once it stayed free OWNER_FALLBACK_SECONDS
        since this door first could offer it. Never a place nobody can say yes to now. Caller holds the lock."""
        owner = self._steady_owner(self._place(job, slot))
        if owner is None or self._is_silent(owner):
            return False
        if owner == view[1]:
            return True
        seen, place = self.__dict__.setdefault("offerable", {}), self._place(job, slot)
        if len(seen) > 4096:
            for old in [k for k, at in seen.items() if now - at > self._held_for(time.time())]:
                del seen[old]
        return now - seen.setdefault(place, now) >= OWNER_FALLBACK_SECONDS

    def _late(self, report, slot):
        """Did this audit wait LATE_SECONDS while a card that comes free finds next to nothing here? With no other door
        no yes ever lapses, so giving it back would serve nobody: never. Caller holds the lock."""
        now = time.monotonic()
        if (now - self.__dict__.get("offerable", {}).get((*report, slot), now) < LATE_SECONDS
                or self._owner_view() is None):
            return False
        at, few = self.__dict__.get("few_left", (None, False))
        if at is None or now - at >= 10:  # asked every 3 s by each card that computes: counted once for all
            free = 0
            for subject, (job, *_) in (*self.jobs.items(), *((prior_key(r), p) for r, p in self.prior.items())):
                if subject not in self.service.receipt_pieces:
                    free += sum(self._free(subject, job, i, None) for i in (0, 1))
                if free > AUDIT_SLOTS_PER_TICKET:
                    break
            few = free <= AUDIT_SLOTS_PER_TICKET
            self.few_left = now, few
        return few

    def reading(self, tip):
        """This node has not read the block `tip` yet: its empty list of audits means "ask again", not "nothing"."""
        with self.lock:
            return self.head is not None and self.head != tip

    def offers(self, actor, tip, limit=AUDIT_SLOTS_PER_TICKET, card=0):
        """card: which card of this miner asks (voie B). An audit that a sibling card searches or keeps ahead comes only
        when nothing else is left (that card may have stopped): offered first, it was refused again and again, and the
        card waited 3 s and began its ticket without an audit (benches 72 and 73, 22 Dec 2026)."""
        with self.lock:
            cards = self.__dict__.setdefault("cards", {})  # (place, actor) -> card; unknown after a restart: anyone's
            view = self._owner_view()
            if self.head != tip or not limit:
                return []
            now = time.monotonic()
            listening = now < self.offers_from
            if listening and not self.grants:
                return []
            remaining, siblings = {}, {}
            every = list(self.jobs.items()) + [(prior_key(request), (job, draw))
                                               for request, (job, draw, _) in self.prior.items()]
            # The report this door has known longest first: both tables are filled again at each block, in no order of
            # age, and a second audit waited up to 13 min behind newer reports (bench zero-doublon69, 22 Dec 2026).
            known = self.__dict__.get("offerable", {})
            every.sort(key=lambda row: min(known.get(self._place(row[1][0], slot), now) for slot in (0, 1)))
            # The authors of a report, wherever its answers sit (prior key or its block's job): during a turn the
            # same report shows under both (bench zero-doublon39, 20 Dec 2026).
            authors = {}
            for subject, (job, _) in every:
                authors.setdefault(job.draw.report.request, set()).update(
                    a.actor for a in self.answers.get(subject, {}).values())
            for subject, (job, _) in every:
                if subject in self.service.receipt_pieces or not job.draw.allowed(actor):
                    continue
                if subject in self.jobs and subject not in self.draws:
                    continue  # its draw could not be read at this head: offered again once it is
                pair = self.answers.get(subject, {})
                slots = [i for i in (0, 1) if self._free(subject, job, i, actor)]
                if view is not None or listening:
                    # A place whose owner already said yes to this miner is its own: nothing is left to wait for.
                    slots = [i for i in slots if (self._granted(_report_key(job), i) or {}).get("actor") == actor
                             or not listening and self._offered_here(view, job, i, now)]
                if not (job.draw.universal or job.draw.solo):
                    # Historical draw during a staggered activation.
                    if actor in authors.get(job.draw.report.request, ()):
                        continue
                    slots = slots[:1]
                siblings[subject] = [i for i in slots if self._began(_report_key(job), i, actor) is not None
                                     and cards.get((self._place(job, i), actor), card) != card]
                remaining[subject] = [i for i in slots if i not in siblings[subject]]
            offers = []
            few = view is not None and sum(map(len, remaining.values())) <= limit
            for subject, slots in select_slots(remaining, limit) or select_slots(siblings, limit):
                job, draw = (self.jobs[subject] if subject in self.jobs else
                             self.prior[subject[len(PRIOR):]][:2])
                p = job.placed
                # Every audit handed to a miner is recorded, in a block or not, so that its draw stays. It turns
                # violet only once that miner says it takes it (note_taken): a miner asks for work during its
                # search too, and leaves those audits to the others.
                handed = self.offered.setdefault(subject, set())
                if len(handed) >= MAX_OFFERED:
                    handed.clear()
                handed.update((slot, actor) for slot in slots)
                for slot in slots:
                    if slot not in siblings[subject]:
                        cards[self._place(job, slot), actor] = card
                while len(cards) > 4096:
                    cards.pop(next(iter(cards)))
                offers.append(dict(deposit=p.deposit.script().hex(), block=p.block, height=p.height,
                                   position=p.position, path=list(p.path), draw=draw, slots=slots))
                if few and all(now - known.get(self._place(job, slot), now) >= LATE_SECONDS for slot in slots):
                    offers[-1]["late"] = True  # an older miner does not look at it
            return offers

    def _hold(self, report, slot, actor, signature, since=None, beacon=None):
        """An old copy of a take changes nothing: each signature holds once, while its place keeps it. A full place
        keeps only the takes still in force (MAX_TAKES): a hard report sees one search after another. A search holds
        its audit until its lease ends, counted from the second it began. Of two searches that crossed, the one that
        ranks first holds it (_search_rank); the other one holds nothing more, alike on every node, so that the
        audit is open at once if the first one fails. Caller holds the lock."""
        takes, now = self.held.setdefault(report, {}).setdefault(slot, {}), time.monotonic()
        # Until its owner says yes (_give), a search holds its place only while its miner waits for that yes: said
        # later, the yes went to a miner busy with a ticket, up to 463 s (bench zero-doublon61, 21 Dec 2026).
        if since is None:
            left = TAKE_HOLD_SECONDS
        elif self._owner_view() is None:
            left = min(self._held_for(since), since + self._held_for(since) - time.time())
        else:
            hold = GRANT_STEPS * GRANT_STEP_SECONDS
            left = min(hold, since + hold + SKEW - time.time())
        # Its answer on that draw came first and was set aside (_give_back): this late take holds nothing.
        spent = beacon is not None and (report, beacon, slot, actor) in getattr(self, "given", ())
        if len(takes) >= MAX_TAKES and signature not in takes:
            for over in [held for held, (_, end, _) in takes.items() if end <= now]:
                del takes[over]
        if len(takes) < MAX_TAKES and left > 0:
            takes.setdefault(signature, (actor, 0 if spent else now + left, since))
            if beacon is not None:
                if getattr(self, "drawn_takes", None) is None:
                    self.drawn_takes = {}
                self.drawn_takes.setdefault((report, slot, signature), beacon)
        if since is None:
            return
        if self._granted(report, slot) is not None:
            self._give(report, slot)  # decided: any other search holds nothing
            return
        if self._owner_view() is not None:
            return  # its owner decides, never a rank two doors may read at two moments
        searches = {signature: _search_rank(report, who, slot, began)
                    for signature, (who, end, began) in takes.items() if began is not None and now < end}
        if not searches:
            return
        first = takes[min(searches, key=searches.get)]
        for signature in searches:
            who, _, began = takes[signature]
            if (who, began) != (first[0], first[2]):
                takes[signature] = who, 0, began

    def _outranked(self, report, slot, actor, since):
        """Does a search of another miner held here rank before this one (_hold)? A door keeps the first one it
        knows (_free); a search relayed from another door is ranked, alike on every node. Caller holds the lock."""
        # Voie B (bench zero-doublon7, 20 Dec 2026): two cards of one identity are two searches. A search is its
        # miner and its second, so another card's earlier search outranks this one as another miner's would.
        grant = self._granted(report, slot)
        if grant is not None or self._owner_view() is not None:
            return grant is not None and (grant["actor"], grant["since"]) != (actor, since)
        now, mine = time.monotonic(), _search_rank(report, actor, slot, since)
        return any(_search_rank(report, who, slot, began) < mine
                   for who, end, began in self.held.get(report, {}).get(slot, {}).values()
                   if (who, began) != (actor, since) and began is not None and now < end)

    def _holders(self, report, slot, searching=False):
        """The miners whose take or search (searching: search) still holds this audit here. Caller holds the
        lock."""
        now = time.monotonic()
        return {who for who, end, began in self.held.get(report, {}).get(slot, {}).values()
                if now < end and (began is not None or not searching)}

    def _began(self, report, slot, actor):
        """The second this miner's search of that audit began, for a search still held. Caller holds the lock."""
        now = time.monotonic()
        return min((began for who, end, began in self.held.get(report, {}).get(slot, {}).values()
                    if who == actor and began is not None and now < end), default=None)

    def _free(self, subject, job, slot, actor, since=None):
        """May this miner compute this audit? Two miners never compute one audit (Alex, 17 Dec 2026), and a search
        that differs is not repeated by the same auditor: the report waits for another one. An audit another miner
        holds is not handed out. A search (since) goes on unless another miner's search holds the audit here: the
        first one known is kept, as a door keeps the reservation it served first (04827c29); only two that crossed
        are ranked (_hold). A take of a miner that has not begun its search yields to a search. Caller holds the
        lock."""
        if (slot in self.answers.get(subject, ())
                or any(author == actor for author, _ in self.disputes.get(subject, ()))):
            return False
        # Two cards can take opposite slots before either answers (bench 62).
        if not (job.draw.universal or job.draw.solo) and (
                self._second_of_one_author(job, subject, actor, slot)
                or self._began(_report_key(job), 1 - slot, actor) is not None):
            return False
        now = time.monotonic()
        held = self.held.get(_report_key(job), {}).get(slot, {}).values()
        if since is None:
            return not [began for who, end, began in held if who != actor and now < end]
        # A search yields to any other search held here, another card of the same identity included (Voie B).
        return not [began for who, end, began in held
                    if began is not None and (who, began) != (actor, since) and now < end]

    def _taken(self, report):
        """{slot: miner} of the audits taken and still awaited, for the ticket table (violet). A miner that stopped
        gives its audit back: orange again, as offers() hands it out. Caller holds the lock."""
        now, found = time.monotonic(), {}
        for slot, takes in self.held.get(report, {}).items():
            for actor, end, _ in takes.values():
                if now < end:
                    found.setdefault(slot, actor)
        return found

    def _hold_times(self, report):
        """The takes in their order, their end in wall time: a restart neither ends nor prolongs them."""
        shift = time.time() - time.monotonic()
        return [[slot, actor, round(end + shift) if end else 0, signature]
                for slot, takes in sorted(self.held.get(report, {}).items())
                for signature, (actor, end, _) in takes.items()]

    def _began_times(self, report):
        """The second each search began, beside the takes: 66007aa1 reads its takes as they were."""
        return sorted([signature, began] for takes in self.held.get(report, {}).values()
                      for signature, (_, _, began) in takes.items() if began is not None)

    def _drawn_rows(self, report):
        """The draw each take of this report was signed on, saved with the takes (Astra NON-GO 13:50, point 2)."""
        return sorted([slot, signature, beacon] for (key, slot, signature), beacon in
                      getattr(self, "drawn_takes", {}).items() if key == report)

    @staticmethod
    def _read_drawn(report, saved):
        """Those draws read back; a line that cannot be read is left: its take's draw stays unknown."""
        drawn = {}
        for row in saved if type(saved) is list else ():
            if (type(row) is list and len(row) == 3 and row[0] in (0, 1) and type(row[1]) is str
                    and type(row[2]) is str):
                drawn[(report, row[0], row[1])] = row[2]
        return drawn

    @staticmethod
    def _read_holds(genesis, saved, began=()):
        """762d54a6 saved [slot, miner, end], one take per miner. A take that cannot be read is left, never the
        report with its answers."""
        now, wall, held = time.monotonic(), time.time(), {}
        began = {signature: second for signature, second in began if type(second) is int}
        for take in saved:
            if type(take) is not list or len(take) not in (3, 4) or take[0] not in (0, 1) or type(take[2]) is not int:
                continue
            slot, actor, end, signature = take if len(take) == 4 else (*take, take[1])
            since = began.get(signature)
            left = end - wall  # never longer than a new hold, whatever the clock did meanwhile
            longest = TAKE_HOLD_SECONDS if since is None else reserved_seconds(genesis, since)
            held.setdefault(slot, {})[signature] = actor, now + left if 0 < left <= longest + 1 else 0, since
        return held

    def recent_head(self, head):
        """Is this block one of the last ones of this node's branch?"""
        with self.lock:
            return any(head in view.hashes.values() for view in self._views.values())

    def receive_now(self, actor, subject, item):
        """receive at this node's head, again when a block comes meanwhile: the answer does not depend on it."""
        for left in (2, 1, 0):
            tip = self.service._head()
            try:
                return self.receive(actor, tip, subject, item)
            except CoreObservationError:
                if not left or self.service._head() == tip:
                    raise

    def receive(self, actor, tip, subject, item):
        # The answer often arrives with the block that follows it: the indexer reads that block within seconds
        # (3 s at most here, under the miner's 5 s request timeout).
        # Waiting for it here spares the miner a refusal and a resend (WIZZ, 17 Dec 2026).
        for _ in range(HEAD_WAIT_STEPS):
            with self.lock:
                if self.head == tip:
                    break
            time.sleep(HEAD_WAIT_SECONDS)
        asked = subject
        with self.lock:
            if type(subject) is not str:
                raise InvalidScope("Unknown autonomous report at this head")
            if self.head != tip:
                # Not caught up with that block yet (the indexer took more than HEAD_WAIT under 25 miners, WIZZ
                # bench 19 Dec 2026): "try again", like the changed-head case below, never "unknown report".
                raise CoreObservationError("Audit head not read yet")
            if subject not in self.jobs and subject not in self.prior:  # named by a place it left (_follow_places)
                subject = next((r.request for r in (job.draw.report for job, *_ in (*self.prior.values(),
                                                                                   *self.jobs.values()))
                                if ticket_subject(r.request, r.owner) == subject), subject)
            if subject not in self.jobs and subject in self.prior:
                (job, draw, _), subject = self.prior[subject], prior_key(subject)
            elif subject in self.jobs:
                job, draw = self.jobs[subject]
            else:
                # Computed before the report's block and sent when the miner's ticket ended (Alex, 17 Dec 2026):
                # the report was placed meanwhile. Same draw, kept under its place, as the relay does.
                subject, job, draw = next(((s, j, d) for s, (j, d) in self.jobs.items()
                                           if j.draw.report.request == subject), (None, None, None))
                if job is None:
                    if self._kept_before(asked, actor, item):
                        return dict(request=asked, slot=item["slot"], accepted=True)
                    raise InvalidScope("Unknown autonomous report at this head")
        # Its hour was over before its block: Core drew it on that block, and the answer names the anchor before.
        # It is kept on that draw as the relay keeps it (_keep_on), never lost (Fable, 18 Dec 2026).
        # So is one computed on the draw this report had until a neighbour's answer chose another: refused, its miner
        # left and its place stayed held for an hour; kept, the place is handed out at once (_give_back; bench
        # zero-doublon43, 20 Dec 2026).
        elsewhere = (subject != asked and not job.prior
                     or type(item) is dict and item.get("beacon") != job.draw.beacon)
        try:
            if elsewhere:
                beacon = item["beacon"]
                _id(beacon)
                height = self._anchor_verdict(job, beacon)
                if type(height) is not int:
                    raise InvalidScope("Unknown autonomous report at this head")
                job, _ = self._drawn_on(job, draw, beacon, height)
            if job.prior and type(item) is dict:  # signed on the draw: its report may have changed block since
                item = dict(item, block=job.placed.block)
            answer, points = self._judge(job, actor, item)
        except (KeyError, ValueError, TypeError) as error:
            raise InvalidScope("Invalid autonomous answer") from error
        if self.service._head() != tip:
            raise CoreObservationError("Changed audit head")
        with self.lock:
            if self.head != tip:
                raise CoreObservationError("Changed audit subject")
            if elsewhere:
                r = job.draw.report
                subject = self._keep_on(r.request, r.identity[::-1].hex(), actor, job, height, answer, points, item)
                if subject is None:
                    raise CoreObservationError("Changed audit subject")
            else:
                current = (self.prior.get(subject[len(PRIOR):], (None,))[0] if subject.startswith(PRIOR)
                           else self.jobs.get(subject, (None,))[0])
                if current != job:
                    raise CoreObservationError("Changed audit subject")
                if points is None and self._second_of_one_author(job, subject, actor, answer.slot):
                    raise InvalidScope("Two distinct authors required before activation")
                self._keep(subject, actor, answer, points, item)
        self._save()
        if self.announce is not None:
            self.announce()
        if subject.startswith(PRIOR):
            return dict(request=asked, slot=answer.slot, accepted=True)
        self._qualify(subject)
        return dict(request=asked, slot=answer.slot, accepted=True)

    def _judge(self, job, actor, item):
        answer, points = _answer(job, actor, item)
        if points is None:
            job.verify_answer(self.curve, answer, self.service._verify)
        else:
            job.verify_dispute(self.curve, answer, points, self.service._verify)
        return answer, points

    def _second_of_one_author(self, job, subject, actor, slot):
        return not (job.draw.universal or job.draw.solo) and any(
            a.actor == actor and i != slot for i, a in self.answers.get(subject, {}).items())

    def _keep_on(self, request, report, actor, job, height, answer, points, wire):
        """An answer to this report drawn on that block (job, at height): kept with this node's answers when it is
        the same draw, else beside them, and the draw that has the answers is chosen (_choose). The subject, None
        when the report is gone. Caller holds the lock."""
        found = self._find(request, report)
        if found is None:
            return None
        if found[1].draw.beacon == job.draw.beacon:
            if points is not None or not self._second_of_one_author(found[1], found[0], actor, answer.slot):
                self._keep(found[0], actor, answer, points, wire)
        elif points is not None:  # a dispute counts on the report's own draw only: its place is open again here
            self._give_back(found[1], {}, {answer.slot: answer}, job.draw.beacon)
        else:
            known = self.rivals.get((request, report), {}).get(job.draw.beacon, (0, {}))[1]
            self.rivals.setdefault((request, report), {})[job.draw.beacon] = height, {answer.slot: answer, **known}
            self._choose(request, report)
        self.touched.add(request)
        return found[0]

    def _keep(self, subject, actor, answer, points, item):
        known = self.answers.get(subject, {}).get(answer.slot)
        if known is not None and known.actor != actor:
            self.service.stats["audit_twice"] += 1  # two miners computed one audit (bench counter)
        if points is None:
            if self.answers.setdefault(subject, {}).setdefault(answer.slot, answer).actor == actor:
                self._remember_kept(subject, actor, answer)
            return
        held = self.disputes.setdefault(subject, {})
        if (actor, answer.slot) not in held and len(held) < MAX_DISPUTES:
            held[(actor, answer.slot)] = dict(item)
            self.service.stats["dissent"] += 1
            job = self.prior[subject[len(PRIOR):]][0] if subject.startswith(PRIOR) else self.jobs[subject][0]
            for takes in self.held.get(_report_key(job), {}).values():  # it now needs another auditor, at once
                takes.update((signature, (who, 0, began)) for signature, (who, _, began) in takes.items()
                             if who == actor)

    def _remember_kept(self, subject, actor, answer):
        """Lock held."""
        job = (self.prior.get(subject[len(PRIOR):], (None,))[0] if subject.startswith(PRIOR)
               else self.jobs.get(subject, (None,))[0])
        if job is None:
            return
        kept = self.__dict__.setdefault("kept_answers", {})
        kept[(job.draw.report.request, answer.slot, actor, answer.proofs)] = True
        while len(kept) > MAX_KEPT_ANSWERS:
            del kept[next(iter(kept))]

    def _kept_before(self, request, actor, item):
        """Was this very answer (same miner, slot and proofs) kept here before its report left this head? Lock held."""
        try:
            key = (request, item["slot"], actor, bytes.fromhex(item["proofs"]))
        except (KeyError, TypeError, ValueError):
            return False
        return key in self.__dict__.get("kept_answers", {})

    def placed_ranges(self, tip):
        """The ranges of the reports the blocks of this branch hold and that are not audited yet, as Core confirmed
        them at this tip (self.draws): during a reorganisation a report of the rival branch never counts.

        Nor does a report whose hour passed without its two audits: its ticket went back to the draw
        (release_expired_self_reports, placed_for_draw). Counted here, the next miner's reservation was refused by
        every neighbour, and two cards searched the ticket to its end (890 and 863 of bench zero-doublon76)."""
        with self.lock:
            if self.head != tip:
                return frozenset()
            held = [(placed.deposit.report, len(self.answers.get(subject, ())) == 2)
                    for subject, placed in self.pending.items() if subject in self.draws]
            kept = not self._restored  # audits not read back yet after a start: nothing is given back on a guess
            height = self.height + 1
        now = int(time.time())

        def returned(report):
            if not rules_for(report.chain).unique_tickets_active(height):
                return False
            try:
                return SelfReservation.from_lease(report.chain, report.request, report.range_number, report.owner,
                                                  report.assigned_ticket).deadline <= now
            except (TypeError, ValueError):
                return False  # no trustworthy hour: still spent, as release_expired_self_reports keeps it
        return frozenset(report.range_number for report, audited in held if kept or audited or not returned(report))

    def members_for_display(self, tip):
        """Every ticket without a Gold read from the blocks and not audited yet, as own_members_for_display:
        {(request, owner): ((range, owner, report id, block, height, draw), hour)}. No neighbour is needed."""
        with self.lock:
            if self.head != tip:
                return {}
            found = [(placed, self.draws[subject]) for subject, placed in self.pending.items() if subject in self.draws]
        rows = {}
        for placed, draw in found:
            report = placed.deposit.report
            if placed.path:
                rows[report.request, report.owner] = (
                    (report.range_number, report.owner, report.identity[::-1].hex(), placed.block, placed.height,
                     draw), SelfReservation.from_lease(report.chain, report.request, report.range_number,
                                                       report.owner, report.assigned_ticket).deadline)
        return rows

    def audit_jobs(self, request, owner, report_id, drawn):
        """The two audits of one pending report as the ticket table shows them, or None for another report:
        an answer is committed, a search that differs is failed until an auditor confirms the deposit, and a
        slot a miner took is assigned (violet). A free slot shows nothing: orange, open to any miner (Alex,
        17 Dec 2026: never the chain's draw painted violet). An included report has no hour left to lose."""
        with self.lock:
            for subject, (job, _) in self.jobs.items():
                report = job.draw.report
                if (report.request, report.owner, report.identity[::-1].hex()) == (request, owner, report_id):
                    pair = self.answers.get(subject, {})
                    disputed = {slot: actor for actor, slot in self.disputes.get(subject, ())}
                    taken = self._taken(_report_key(job))
                    break
            else:
                return None
        height, jobs = job.placed.height, []
        for slot in (0, 1):
            row = dict(slot=slot, expired=False, attempt=0, issued=rules_for(job.placed.deposit.report.chain)
                       .audit_anchor_height(height))
            if slot in pair:
                jobs.append(dict(row, actor=pair[slot].actor, state="committed"))
            elif slot in disputed:
                jobs.append(dict(row, actor=disputed[slot], state="failed"))
            elif slot in taken:
                jobs.append(dict(row, actor=taken[slot], state="assigned"))
        return jobs

    def prior_audit_jobs(self, request):
        """The audits of a finished report not in a block yet, as the ticket table shows them (Alex, 16 Dec 2026):
        none until a miner takes them (orange), assigned once taken (violet), committed once answered (blue).
        issued: the block that drew them. Horizon refuses a whole page that holds an audit without it, so the first
        audit taken before a block froze the ticket table (WIZZ, 17 Dec 2026)."""
        key = prior_key(request)
        with self.lock:
            if request not in self.prior:
                return None
            anchor = self.prior[request][2]
            pair, taken = dict(self.answers.get(key, {})), self._taken(_report_key(self.prior[request][0]))
            disputed = {slot: actor for actor, slot in self.disputes.get(key, ())}
        jobs = []
        for slot in (0, 1):
            row = dict(slot=slot, expired=False, attempt=0, issued=anchor)
            if slot in pair:
                jobs.append(dict(row, actor=pair[slot].actor, state="committed"))
            elif slot in disputed:
                jobs.append(dict(row, actor=disputed[slot], state="failed"))
            elif slot in taken:
                jobs.append(dict(row, actor=taken[slot], state="assigned"))
        return jobs or None

    def _one_author(self, job, answers):
        """A pair has two authors (Core: "Need distinct actors"), except for a universal or solo draw: a second
        answer by the author of the other slot is dropped, its slot is handed to another miner (bench zero-doublon39,
        20 Dec 2026: such a pair stayed in the node, refused by Core at every turn, and the report never reached a
        block). Caller holds the lock."""
        pair = dict(answers)
        if not (job.draw.universal or job.draw.solo) and len(pair) == 2 and pair[0].actor == pair[1].actor:
            self._end_take(job, 1, pair.pop(1).actor)
        return pair

    def _merge_pair(self, job, *sources):
        """The answers of one report from several places, first source first, one answer per slot, never a second
        answer of an author already in the pair (universal and solo draws excepted): a valid pair of two authors is
        never broken by a third answer (Astra, 20 Dec 2026 08:14: E01/D plus a late E01 on slot 1 lost D). The
        take of a refused author on that slot ends: the slot goes to another miner. Caller holds the lock."""
        one = job.draw.universal or job.draw.solo
        pair, refused = {}, []
        for source in sources:
            for slot, answer in sorted(dict(source).items()):
                if slot in pair:
                    continue
                if not one and any(a.actor == answer.actor for a in pair.values()):
                    refused.append((slot, answer.actor))
                    continue
                pair[slot] = answer
        for slot, actor in refused:
            if slot not in pair:
                self._end_take(job, slot, actor)
        return pair

    def _end_take(self, job, slot, actor):
        takes = self.held.get(_report_key(job), {}).get(slot, {})
        takes.update((signature, (who, 0, began)) for signature, (who, _, began) in list(takes.items())
                     if who == actor)
        self.service.stats["one_author"] = self.service.stats.get("one_author", 0) + 1

    def _carry_prior(self, request, job):
        """A report drawn before its block, now placed in it on the same draw: answers that reached its prior key
        after the turn read it go to its block's job instead of being dropped. Caller holds the lock."""
        late = self.answers.get(prior_key(request))
        if not late:
            return
        other = None
        for subject, (placed, _) in self.jobs.items():
            if placed.draw.report.request == request and placed.draw.beacon == job.draw.beacon:
                self.answers[subject] = self._merge_pair(placed, self.answers.get(subject, {}), late)
                self.offered.setdefault(subject, set()).update(self.offered.get(prior_key(request), ()))
                self.touched.add(request)
                return
            if placed.draw.report.request == request:
                other = subject, placed
        if other is not None:  # placed on another draw: these answers are dropped, their takes given back
            self._give_back(other[1], self.answers.get(other[0], {}), late, job.draw.beacon)

    def _qualify(self, subject):
        with self.lock:
            held = self.jobs.get(subject)
            if held is None:  # gone since it was picked (Astra, 20 Dec 2026 08:14)
                return
            job, current = held[0], self.answers.get(subject)
            if not current:
                return
            pair = self._one_author(job, current)
            if len(pair) != len(current):
                self.answers[subject] = pair
            if len(pair) != 2 or subject in self.service.receipt_pieces:
                return
            answers = (pair[0], pair[1])
        try:
            self.service.qualify_placed(job, self.curve, answers)
        except (CoreRpcUnavailable, CoreObservationError, CoreRpcError, OSError, ValueError, KeyError, TypeError) as error:
            self.service.stats["errors"] += 1
            # Never silent again (benches zero-doublon37 and 39: 3 errors here, audits answered never in a block).
            import logging
            logging.warning("Autonomous audit not qualified, request %s: %s: %s",
                            job.draw.report.request, type(error).__name__, str(error)[:200])
            if isinstance(error, CoreRpcError) and self.service._core_verdict(error) is False:
                self._leave(subject, job)

    def _leave(self, subject, job):
        """Core refused the receipt of a draw taken from a neighbour: it drew other auditors on that block. The
        answers set aside for it come back, on their own draw; else this node asks Core for a draw again."""
        rules, r = rules_for(self.service.genesis), job.draw.report
        key = r.request, r.identity[::-1].hex()
        with self.lock:
            aside = {beacon: held for beacon, held in self.rivals.get(key, {}).items() if held[1]}
        usable = {beacon for beacon, (height, _) in aside.items() if self._on_branch(beacon, height)}
        with self.lock:
            held = self.jobs.get(subject)
            if (r.request, job.draw.beacon) not in self.adopted or held is None or held[0] != job:
                return
            self.refused.add((r.request, job.draw.beacon))
            self.adopted.discard((r.request, job.draw.beacon))
            for kept in (self.jobs, self.anchors, self.answers, self.offered, self.disputes):
                kept.pop(subject, None)
            self.touched.add(r.request)
            rivals = self.rivals.get(key, {})
            for beacon in sorted(usable & rivals.keys(), key=lambda b: (len(rivals[b][1]) < 2, rivals[b][0], b)):
                height, answers = rivals[beacon]
                claim = self.draws.get(subject)
                if (r.request, beacon) in self.refused:
                    continue
                try:
                    if claim is not None and claim.get("beacon") == beacon:
                        self.jobs[subject] = AuditJob.from_draw(rules, job.placed, self.height, claim), claim
                    elif self._in_reach(rules, job.placed.height, height):
                        self.jobs[subject], self.anchors[subject] = self._drawn_on(*held, beacon, height), height
                        self.adopted.add((r.request, beacon))  # judged by Core like any other
                    else:
                        continue
                except (KeyError, TypeError, ValueError):
                    continue
                self.answers[subject] = self._one_author(self.jobs[subject][0], answers)
                del rivals[beacon]
                return  # its receipt is made at the next turn, or its missing answer is offered
            self.incomplete = True


class DepositAnswerKind:
    """One signed answer between neighbours. The two authors of an audit may be served by different nodes:
    their answers meet here, and any node that holds both makes the receipt."""
    name = ANSWER

    def __init__(self, rounds):
        self.rounds = rounds

    @staticmethod
    def encode(genesis, subject, actor, wire):
        return encode_piece(dict(genesis=genesis, request=subject, actor=actor, answer=wire))

    def _item(self, data):
        item = decode_piece(data, self.rounds.service.genesis, frozenset({"genesis", "request", "actor", "answer"}))
        _id(item["request"])
        _require(type(item["actor"]) is str and type(item["answer"]) is dict, "Malformed autonomous answer")
        return item

    def _elsewhere(self, job, draw, wire):
        """(verdict, job, height) of an answer to this placed report on another draw than this node's: the one a
        door drew before the block, or the report's own block. Bench zero-doublon40 (20 Dec 2026): door D held the
        report on its own block, the others on the block before; each judged the other's answer "not yet", for good,
        and D's search held its audit for an hour. Such an answer is kept beside this node's, as receive() and
        PriorAnswerKind keep it (_keep_on), and the draw that has the answers is chosen (_choose)."""
        rounds, beacon = self.rounds, wire.get("beacon")
        try:
            _id(beacon)
        except Exception:
            return False, None, None
        with rounds.lock:
            if (job.draw.report.request, beacon) in rounds.refused:
                return STALE, None, None
        height = rounds._anchor_verdict(job, beacon)
        if type(height) is not int:
            return height, None, None
        try:
            return True, rounds._drawn_on(job, draw, beacon, height)[0], height
        except (KeyError, TypeError, ValueError):
            return None, None, None  # this node's draw cannot carry it now: judged again later

    def verify(self, data):
        rounds = self.rounds
        try:
            item = self._item(data)
        except Exception:
            return False
        subject, actor, wire = item["request"], item["actor"], item["answer"]
        with rounds.lock:
            if subject in rounds.service.settled:
                return STALE
            if subject not in rounds.jobs:
                return None  # its block, or its beacon, has not reached this node yet
            job, draw = rounds.jobs[subject]
        if wire.get("block") != job.placed.block:
            return None  # another branch, perhaps ahead of this node
        elsewhere = wire.get("beacon") != job.draw.beacon
        if elsewhere:
            verdict, job, _ = self._elsewhere(job, draw, wire)
            if job is None:
                return verdict
            if not job.draw.allowed(actor):
                return None  # this node drew later, perhaps among other auditors: the receipt will tell
        elif not job.draw.allowed(actor):
            # The window of authors widens with each block: a neighbour one block ahead may already see it.
            return None if actor in job.draw.ranked else False
        try:
            answer, points = rounds._judge(job, actor, wire)
        except Exception:
            return False
        with rounds.lock:
            if elsewhere:
                if points is not None:
                    return None  # a dispute counts on this node's own draw only
                r = job.draw.report
                known = rounds.rivals.get((r.request, r.identity[::-1].hex()), {}).get(job.draw.beacon, (0, {}))[1]
                if answer.slot in known:
                    return True if known[answer.slot] == answer else STALE
                one = job.draw.universal or job.draw.solo
                return STALE if not one and any(a.actor == actor for a in known.values()) else True
            if points is None:
                held = rounds.answers.get(subject, {}).get(answer.slot)
                if held is not None:
                    return True if held == answer else STALE
                return STALE if rounds._second_of_one_author(job, subject, actor, answer.slot) else True
            held = rounds.disputes.get(subject, {})
            return True if (actor, answer.slot) in held or len(held) < MAX_DISPUTES else STALE

    def deliver(self, data):
        rounds, item = self.rounds, self._item(data)
        subject, actor, wire = item["request"], item["actor"], item["answer"]
        with rounds.lock:
            job, draw = rounds.jobs.get(subject, (None, None))
            if job is None or wire.get("block") != job.placed.block:
                return
            if wire.get("beacon") == job.draw.beacon:
                answer, points = _answer(job, actor, wire)
                if points is None and rounds._second_of_one_author(job, subject, actor, answer.slot):
                    return
                rounds._keep(subject, actor, answer, points, wire)
                job = None
        if job is not None:
            _, job, height = self._elsewhere(job, draw, wire)
            if job is None:
                return
            answer, points = _answer(job, actor, wire)
            if points is not None:
                return
            r = job.draw.report
            with rounds.lock:
                subject = rounds._keep_on(r.request, r.identity[::-1].hex(), actor, job, height, answer, points, wire)
            if subject is None or subject.startswith(PRIOR):
                return
        rounds._qualify(subject)

    def pieces(self):
        rounds, found = self.rounds, []
        with rounds.lock:
            for subject, pair in rounds.answers.items():
                job = rounds.jobs.get(subject, (None,))[0]
                if job is not None:
                    found.extend(self.encode(rounds.service.genesis, subject, a.actor, _answer_wire(job, a))
                                 for a in pair.values())
            # The answers set aside on another draw of a placed report travel too: a door that holds that draw
            # keeps them, the others give back their authors' takes (_give_back). Never lost unseen.
            for subject, (job, _) in rounds.jobs.items():
                r = job.draw.report
                for beacon, (_, aside) in rounds.rivals.get((r.request, r.identity[::-1].hex()), {}).items():
                    if beacon != job.draw.beacon:
                        found.extend(self.encode(rounds.service.genesis, subject, a.actor,
                                                 dict(_answer_wire(job, a), beacon=beacon)) for a in aside.values())
            for subject, held in rounds.disputes.items():
                found.extend(self.encode(rounds.service.genesis, subject, actor, wire)
                             for (actor, _), wire in held.items())
        return found


class PriorAnswerKind:
    """One answer to an audit taken before its report's block, between neighbours (Alex, 17 Dec 2026: the ticket
    table is the same on every node, alone or among 500). The piece names the report, never its place: it is the
    same before and after a block. An older engine ignores this kind."""
    name = PRIOR_ANSWER
    fields = frozenset({"genesis", "request", "report", "actor", "answer"})

    def __init__(self, rounds):
        self.rounds = rounds

    def _item(self, data):
        item = decode_piece(data, self.rounds.service.genesis, self.fields)
        _id(item["request"]), _id(item["report"])
        _require(type(item["actor"]) is str and type(item["answer"]) is dict and item["answer"].get("block", 0) is None
                 and type(item["answer"].get("beacon")) is str, "Malformed prior answer")
        _id(item["answer"]["beacon"])
        return item

    def _job(self, item):
        """(verdict, job, height): this report's audit on the block the answer was drawn on."""
        rounds, beacon = self.rounds, item["answer"]["beacon"]
        with rounds.lock:
            found = rounds._find(item["request"], item["report"])
            if (item["request"], beacon) in rounds.refused:
                return STALE, None, None
        if found is None:
            return None, None, None  # the finished report has not reached this node yet
        height = rounds._anchor_verdict(found[1], beacon)
        if type(height) is not int:
            return height, None, None
        job, _ = rounds._drawn_on(found[1], found[2], beacon, height)
        return True, job, height

    def _known(self, item, job):
        """The answers held on that draw. Caller holds the lock."""
        rounds = self.rounds
        found = rounds._find(item["request"], item["report"])
        if found is None:
            return None
        if found[1].draw.beacon == job.draw.beacon:
            return rounds.answers.get(found[0], {})
        return rounds.rivals.get((item["request"], item["report"]), {}).get(job.draw.beacon, (0, {}))[1]

    def verify(self, data):
        rounds = self.rounds
        try:
            item = self._item(data)
        except Exception:
            return False
        actor = item["actor"]
        verdict, job, _ = self._job(item)
        if job is None:
            return verdict
        if not job.draw.allowed(actor):
            return None  # this node drew later, perhaps among other auditors: the receipt will tell
        try:
            answer, points = rounds._judge(_unplaced(job), actor, item["answer"])
        except Exception:
            return False
        with rounds.lock:
            known = self._known(item, job)
            if known is None:
                return None
            if points is not None:
                found = rounds._find(item["request"], item["report"])
                if found[1].draw.beacon != job.draw.beacon:
                    return None
                held = rounds.disputes.get(found[0], {})
                return True if (actor, answer.slot) in held or len(held) < MAX_DISPUTES else STALE
            if answer.slot in known:
                return True if known[answer.slot] == answer else STALE
            if not (job.draw.universal or job.draw.solo) and any(a.actor == actor for a in known.values()):
                return STALE
        return True

    def deliver(self, data):
        rounds, item = self.rounds, self._item(data)
        _, job, height = self._job(item)
        if job is None:
            raise ValueError("The report of this answer moved")
        request, report = item["request"], item["report"]
        answer, points = _answer(_unplaced(job), item["actor"], item["answer"])
        with rounds.lock:
            subject = rounds._keep_on(request, report, item["actor"], job, height, answer, points, item["answer"])
        if subject is not None and not subject.startswith(PRIOR):
            rounds._qualify(subject)

    def pieces(self):
        rounds, found = self.rounds, []
        with rounds.lock:
            held = [(prior_key(request), job) for request, (job, _, _) in rounds.prior.items()]
            held += [(subject, rounds.jobs[subject][0]) for subject in rounds.anchors if subject in rounds.jobs]
            for key, job in held:
                r = job.draw.report
                wires = [(a.actor, _prior_wire(job, a)) for a in rounds.answers.get(key, {}).values()]
                wires += [(actor, dict(wire, block=None)) for (actor, _), wire in rounds.disputes.get(key, {}).items()]
                found.extend(encode_piece(dict(genesis=rounds.service.genesis, request=r.request,
                                               report=r.identity[::-1].hex(), actor=actor, answer=wire))
                             for actor, wire in wires)
        return found


def _report_key(job):
    return job.draw.report.request, job.draw.report.identity[::-1].hex()


def _unplaced(job):
    """The job its auditor answered: before any block."""
    return job if job.placed.block is None else AuditJob(Placed(job.placed.deposit, None, None, 0, ()), job.draw,
                                                         job.start, job.end, True)


def _since(since):
    return {} if since is None else {"since": since}


def _check_since(since):
    _require(since is None or type(since) is int and since > 0, "Malformed second of a search")


def _check_taken(request, taken):
    _require(type(taken) is list and 1 <= len(taken) <= AUDIT_SLOTS_PER_TICKET, "Unexpected number of taken audits")
    for item in taken:
        _require(type(item) is list and len(item) == 4 and type(item[3]) is int and item[3] in (0, 1),
                 "Malformed taken audit")
        for value in item[:3]:
            _id(value)
    _require(request == taken[0][0] and len({tuple(item) for item in taken}) == len(taken), "Malformed taken audits")


class TakenKind:
    """An audit a miner took, between neighbours: its line is violet on every node. The miner signed the list of the
    audits it took (report, draw and slot); the piece names one of them. It colours the table, and no other miner is
    handed that audit for TAKE_HOLD_SECONDS, once."""
    name = TAKEN
    fields = frozenset({"genesis", "actor", "head", "request", "taken", "item", "signature"})
    held, searching = "takes", False

    def __init__(self, rounds):
        self.rounds = rounds

    def _item(self, data):
        item = decode_piece(data, self.rounds.service.genesis, self.fields)
        _id(item["head"])
        _check_taken(item["request"], item["taken"])
        _require(type(item["item"]) is int and 0 <= item["item"] < len(item["taken"]) and type(item["actor"]) is str
                 and type(item["signature"]) is str, "Malformed taken audit")
        _check_since(item.get("since"))
        return item, *item["taken"][item["item"]]

    def wake_keys(self, data):
        """Waits for the report whose audit it took (WorkRelay's keyed wake); brings nothing another piece waits
        for."""
        _, _, report, _, _ = self._item(data)
        return {("report", report)}, ()

    def verify(self, data):
        rounds, service = self.rounds, self.rounds.service
        try:
            item, request, report, beacon, slot = self._item(data)
            signed = dialogue_challenge(service.genesis, item["head"], item["actor"], "open-answer",
                                        dict(actor=item["actor"], request=item["request"],
                                             answers={"taken": item["taken"], **_since(item.get("since"))}))
        except Exception:
            return False
        since, now = item.get("since"), time.time()
        if since is not None and since > now + SKEW:
            return False  # as a self reservation issued ahead (04827c29)
        if since is not None and since + rounds._held_for(since) <= now:
            return STALE
        with rounds.lock:
            found = rounds._find(request, report)
            if (request, beacon) in rounds.refused:
                return STALE
            if (since is not None and found is not None and since < now - SKEW
                    and rounds._outranked((request, report), slot, item["actor"], since)):
                return STALE  # an old search never displaces one that ranks first here (audit B2, second form)
        if found is None:
            return None
        if beacon != found[1].draw.beacon:
            height = rounds._anchor_verdict(found[1], beacon)
            if type(height) is not int:
                return height
        return service._verify(item["actor"], item["signature"], signed)

    def deliver(self, data):
        rounds = self.rounds
        item, request, report, beacon, slot = self._item(data)
        with rounds.lock:
            found = rounds._find(request, report)
            if found is None:
                raise ValueError("The report of this take is not here now")  # offered again by the relay
            rounds.offered.setdefault(found[0], set()).add((slot, item["actor"]))
            rounds._hold((request, report), slot, item["actor"], item["signature"], item.get("since"), beacon)
            decided = item.get("since") is not None and rounds._decide(rounds._owner_view(), (request, report), slot)
            rounds.touched.add(request)
        if decided and rounds.announce is not None:
            rounds.announce()

    def pieces(self):
        rounds = self.rounds
        with rounds.lock:
            current = {(job.draw.report.request, job.draw.beacon) for job, *_ in (*rounds.prior.values(),
                                                                                  *rounds.jobs.values())}
            # A take is announced while its miner holds the audit here, a search while it is held: one that is
            # over, or the second of two searches that crossed (_hold), would hold it again on a node that starts.
            return [piece for report, held in getattr(rounds, self.held).items()
                    for (beacon, slot), piece in held.items()
                    if (report[0], beacon) in current
                    and self._item(piece)[0]["actor"] in rounds._holders(report, slot, self.searching)]


class SearchTakenKind(TakenKind):
    """A take signed as its search began (SEARCH_TAKEN): the same piece with the second it began."""
    name = SEARCH_TAKEN
    fields = TakenKind.fields | {"since"}
    held, searching = "searches", True


def _grant_challenge(genesis, item, kind=None):
    # Bench zero-doublon59 (21 Dec 2026): a message the wallet does not sign, no yes was ever signed, and every take of
    # another door's place was refused after 10 s.
    kind = kind or GrantKind
    fields = json.dumps([genesis] + [item[key] for key in sorted(kind.signed)], separators=(",", ":"))
    return signing_message(kind.domain, fields.encode("ascii"))


class GrantKind:
    """The yes of the door that owns an audit place to one search, signed by that door, for every node."""
    name, domain = GRANT, "PGN/GOLD/AUDIT-GRANT/1"
    signed = frozenset({"owner", "node", "request", "report", "beacon", "slot", "actor", "since", "take", "seq"})

    def __init__(self, rounds):
        self.rounds = rounds

    def _item(self, data):
        item = decode_piece(data, self.rounds.service.genesis, self.signed | {"genesis", "signature"})
        for key in ("request", "report", "beacon"):
            _id(item[key])
        _check_since(item["since"])
        _require(item["since"] is not None and item["slot"] in (0, 1) and type(item["slot"]) is int
                 and type(item["seq"]) is int and item["seq"] > 0
                 and all(type(item[key]) is str for key in ("owner", "node", "actor", "take", "signature")),
                 "Malformed audit grant")
        return item, ((item["request"], item["report"]), item["slot"])

    def wake_keys(self, data):
        item, _ = self._item(data)
        return {("report", item["report"])}, ()

    def _older(self, key, item, data):
        known = self.rounds.grants.get(key)
        return known is not None and known["piece"] != data and known["seq"] >= item["seq"]

    def verify(self, data):
        rounds = self.rounds
        try:
            item, key = self._item(data)
            challenge = _grant_challenge(rounds.service.genesis, item)
        except Exception:
            return False
        if item["since"] + rounds._held_for(item["since"]) <= time.time():
            return STALE
        with rounds.lock:
            if self._older(key, item, data):
                return STALE
            if rounds._find(*key[0]) is None or rounds._owner_view() is None:
                return None
            place, by = key[0] + (key[1],), (item["owner"], item["node"])
            if not any(doors and rounds._owner_of(doors, place) == by for doors, _ in rounds.views):
                return None  # not its owner here (yet): judged again
        return rounds.service.gateway.node_loads.verify_signature(item["owner"], item["signature"], challenge)

    def deliver(self, data):
        rounds = self.rounds
        item, key = self._item(data)
        with rounds.lock:
            found = rounds._find(*key[0])
            if found is None:
                raise ValueError("The report of this grant is not here now")  # offered again by the relay
            if self._older(key, item, data) or rounds.grants.get(key, {}).get("piece") == data:
                return  # the same yes again never prolongs it
            rounds.offered.setdefault(found[0], set()).add((item["slot"], item["actor"]))
            rounds.grants[key] = dict({name: item[name] for name in ("seq", "actor", "since", "take", "beacon")},
                                      by=(item["owner"], item["node"]), piece=data,
                                      until=time.monotonic() + TAKE_HOLD_SECONDS)
            rounds.silent.pop((item["owner"], item["node"]), None)
            rounds._give(*key)
            rounds._choose(*key[0])
            rounds.touched.add(item["request"])

    def pieces(self):
        rounds, service = self.rounds, self.rounds.service
        with rounds.lock:
            view = rounds._owner_view()
            if view is None:
                return []
            for report, slots in list(rounds.held.items()):
                for slot in list(slots):
                    rounds._decide(view, report, slot)  # a place it could not decide when its take came
            live = [(key, grant) for key, grant in rounds.grants.items() if rounds._granted(*key) is grant]
        out = []
        for ((request, report), slot), grant in live:
            if grant["piece"] is None:  # signed outside the lock: the wallet may be slow
                item = dict(owner=grant["by"][0], node=grant["by"][1], request=request, report=report, slot=slot,
                            **{name: grant[name] for name in ("seq", "actor", "since", "take", "beacon")})
                item["signature"] = service.gateway.node_loads.sign(item["owner"], _grant_challenge(service.genesis, item))
                grant["piece"] = encode_piece(dict(item, genesis=service.genesis))
            out.append(grant["piece"])
        return out


class ComputingKind(GrantKind):
    """The door of a miner told yes says that it still computes: every node prolongs its lease (_prolong)."""
    name, domain = COMPUTING, "PGN/GOLD/AUDIT-COMPUTING/1"
    signed = frozenset({"owner", "node", "request", "report", "slot", "actor", "since", "at"})

    def _item(self, data):
        item = decode_piece(data, self.rounds.service.genesis, self.signed | {"genesis", "signature"})
        for key in ("request", "report"):
            _id(item[key])
        _check_since(item["since"])
        _require(item["slot"] in (0, 1) and type(item["slot"]) is int
                 and type(item["since"]) is int and type(item["at"]) is int
                 and all(type(item[key]) is str for key in ("owner", "node", "actor", "signature")),
                 "Malformed audit being computed")
        return item, ((item["request"], item["report"]), item["slot"])

    def verify(self, data):
        rounds = self.rounds
        try:
            item, key = self._item(data)
            challenge = _grant_challenge(rounds.service.genesis, item, ComputingKind)
        except Exception:
            return False
        if not -TAKE_HOLD_SECONDS < item["at"] - time.time() <= SKEW:
            return STALE
        with rounds.lock:
            grant, view = rounds.grants.get(key), rounds._owner_view()
            if grant is None or view is None or (item["owner"], item["node"]) not in view[0]:
                return None  # its yes or its door is not known here yet: judged again
            if (grant["actor"], grant["since"]) != (item["actor"], item["since"]) or grant.get("computing", 0) > item["at"]:
                return STALE
        return rounds.service.gateway.node_loads.verify_signature(item["owner"], item["signature"], challenge)

    def deliver(self, data):
        item, key = self._item(data)
        with self.rounds.lock:
            grant = self.rounds.grants.get(key)
            if (grant and (grant["actor"], grant["since"]) == (item["actor"], item["since"])
                    and grant.get("computing", 0) < item["at"]):
                self.rounds._prolong(*key, item["at"])

    def pieces(self):
        rounds, loads, out = self.rounds, self.rounds.service.gateway.node_loads, []
        with rounds.lock:
            view = rounds._owner_view()
            live = [] if view is None else [(key, grant, grant["computing"]) for key, grant in rounds.grants.items()
                                            if "told" in grant and rounds._granted(*key) is grant]
        for ((request, report), slot), grant, at in live:
            if grant["told"] is None:  # signed outside the lock, as the yes
                item = dict(owner=view[1][0], node=view[1][1], request=request, report=report, slot=slot,
                            actor=grant["actor"], since=grant["since"], at=at)
                item["signature"] = loads.sign(item["owner"], _grant_challenge(rounds.service.genesis, item, ComputingKind))
                grant["told"] = encode_piece(dict(item, genesis=rounds.service.genesis))
            out.append(grant["told"])
        return out
