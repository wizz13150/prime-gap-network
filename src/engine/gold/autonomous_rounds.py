"""Block-backed audit work. No presence list, owner callback or exclusive job lease.

The node indexes the local validated branch. Partial answers are replaceable:
a peer with only the blocks can recompute both slots. Core remains the only
authority for qualification and settlement. No network enables this by default.
"""
from dataclasses import dataclass
from threading import RLock

from autonomous_audits import AuditJob, Placed, reservation
from autonomous_deposit import Deposit
from autonomous_opening_proto import _require
from autonomous_witness_proto import Answer
from compact_audit_dialogue import AUDIT_SLOTS_PER_TICKET
from gold_chain_rules import rules_for
from horizon_core_rpc import CoreRpcError, CoreRpcUnavailable
from light_gateway import CoreObservationError, InvalidScope
from ticket_intent import _id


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


@dataclass(frozen=True)
class Slot:
    job: AuditJob
    slot: int
    expires_at: None = None  # inclusion, not an extension of the ticket's signed hour
    target: tuple | None = None  # merit target of the audited counts, from the node's own Core draw


def _answer_wire(job, answer):
    return dict(block=job.placed.block, beacon=job.draw.beacon, slot=answer.slot,
                proofs=answer.proofs.hex(), signature=answer.signature.hex())


def _answer(job, actor, item):
    _require(isinstance(item, dict) and item.keys() == {"block", "beacon", "slot", "proofs", "signature"}
             and item["block"] == job.placed.block and item["beacon"] == job.draw.beacon
             and type(item["slot"]) is int and item["slot"] in (0, 1)
             and type(item["proofs"]) is str and len(item["proofs"]) == 512,
             "Unexpected autonomous answer")
    return Answer(actor, item["slot"], bytes.fromhex(item["proofs"]), bytes.fromhex(item["signature"]))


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
            tasks.extend(Slot(job, i, target=None if None in target else target) for i in slots)
        return tuple(tasks)

    def samples(self, worker, task):
        """The function that gives (count, trace) for each centile of this slot."""
        return self.compute

    def perform(self, worker, task, submit):
        job, actor = task.job, worker.cycle.script
        answer = job.answer(self.curve, actor, task.slot, lambda _, msg: worker.cycle.sign(msg),
                            compute=self.samples(worker, task))
        worker.cycle.note_completed_computation()
        body = dict(request=job.placed.subject, answers={"autonomous": _answer_wire(job, answer)})

        def send():
            from light_work_client import WorkConnectionError
            try:
                reply = worker._open_audit_exchange(worker.cycle._ready_head(), "answer", body)
            except (OSError, ValueError, WorkConnectionError):
                worker.status("Autonomous audit answer not confirmed")
                return False
            if (not isinstance(reply, dict) or reply.get("request") != body["request"]
                    or reply.get("slot") != task.slot or reply.get("accepted") is not True):
                worker.status("Autonomous audit answer not confirmed")
                return False
            return True

        if submit is None:
            return send()
        submit(send)
        return True


class AutonomousRounds:
    """Single indexer in OpenAuditService.step, concurrent signed work/answer requests.

    No remote mining request waits for the historical block scan. Restart or
    non-descendant tip rebuilds the pending set from the activation block.
    """
    def __init__(self, service, curve, admits):
        self.service, self.curve, self.admits = service, curve, admits
        self.lock = RLock()
        self.head = None
        self.height = None
        self.pending = {}
        self.jobs = {}
        self.answers = {}
        self.incomplete = False

    def _index(self, rules, height):
        call = self.service.rpc.call
        extend = (self.height is not None and height >= self.height
                  and call("getblockhash", [self.height]) == self.head)
        pending = self.pending.copy() if extend else {}
        first = self.height if extend else rules.autonomous_audits_from
        from open_gold_audits import reports_in_block
        for h in range(first, height):  # the current tip has no child yet
            block_hash = call("getblockhash", [h])
            block = call("getblock", [block_hash, 2])
            _require(block["height"] == h and block["hash"] == block_hash, "Changed inclusion")
            parent = block["previousblockhash"]
            for placed in reports_in_block(
                    rules, block, self.service.genesis, self.curve, self.service._verify,
                    lambda report, lease: self.admits(parent, h, report, lease), lambda: ()):
                pending[placed.subject] = placed
        return pending

    def refresh(self):
        service = self.service
        head = service.gateway._head()
        if not head.get("ready"):
            return
        rules = rules_for(service.genesis)
        tip, height = head["head_hash"], head["head_height"]
        if not rules.autonomous_audits_active(height - 1):
            # A reorganisation can cross activation itself. Never carry a
            # pending pair over that boundary, even if the request recurs.
            with self.lock:
                for subject in self.jobs:
                    service._drop_receipt(subject)
                self.head = self.height = None
                self.incomplete = False
                self.answers.clear()
                self.jobs.clear()
                self.pending.clear()
            return
        if self.head != tip or self.incomplete:
            jobs, incomplete = {}, False
            pending = self._index(rules, height)
            for subject, placed in list(pending.items()):
                r = placed.deposit.report
                try:
                    draw = service._draw_at(tip, r.range_number, None, placed.member)
                    if (not draw or draw.get("claim_block") != placed.block
                            or draw.get("report_id") != r.identity[::-1].hex()):
                        incomplete = True
                        continue
                    if draw["audited"]:
                        pending.pop(subject)
                        continue
                    jobs[subject] = AuditJob.from_draw(rules, placed, height, draw), draw
                except (KeyError, TypeError, ValueError, CoreRpcError):
                    incomplete = True
            if service._head() != tip:
                return
            with self.lock:
                for subject, (old, _) in self.jobs.items():
                    new = jobs.get(subject)
                    if not new or not self._same(old, new[0]):
                        self.answers.pop(subject, None)
                        if new or subject in pending:
                            service._drop_receipt(subject)
                self.head, self.height, self.incomplete = tip, height, incomplete
                self.pending, self.jobs = pending, jobs
        # A temporarily unavailable preview never consumes the answers.
        with self.lock:
            ready = [s for s, pair in self.answers.items() if len(pair) == 2]
        for subject in ready:
            self._qualify(subject)

    @staticmethod
    def _same(a, b):
        return (a.placed == b.placed and a.draw.beacon == b.draw.beacon
                and a.draw.universal == b.draw.universal and a.draw.solo == b.draw.solo)

    def offers(self, actor, tip, limit=AUDIT_SLOTS_PER_TICKET):
        with self.lock:
            if self.head != tip or not limit:
                return []
            remaining = {}
            for subject, (job, _) in self.jobs.items():
                if subject in self.service.receipt_pieces or not job.draw.allowed(actor):
                    continue
                pair = self.answers.get(subject, {})
                slots = [i for i in (0, 1) if i not in pair]
                if not (job.draw.universal or job.draw.solo):
                    # Historical draw during a staggered activation.
                    if any(item.actor == actor for item in pair.values()):
                        continue
                    slots = slots[:1]
                remaining[subject] = slots
            offers = []
            for subject, slots in select_slots(remaining, limit):
                job, draw = self.jobs[subject]
                p = job.placed
                offers.append(dict(deposit=p.deposit.script().hex(), block=p.block, height=p.height,
                                   position=p.position, path=list(p.path), draw=draw, slots=slots))
            return offers

    def receive(self, actor, tip, subject, item):
        with self.lock:
            if type(subject) is not str or self.head != tip or subject not in self.jobs:
                raise InvalidScope("Unknown autonomous report at this head")
            job = self.jobs[subject][0]
        try:
            answer = _answer(job, actor, item)
            job.verify_answer(self.curve, answer, self.service._verify)
        except (KeyError, ValueError, TypeError) as error:
            raise InvalidScope("Invalid autonomous answer") from error
        if self.service._head() != tip:
            raise CoreObservationError("Changed audit head")
        with self.lock:
            if self.head != tip or self.jobs.get(subject, (None,))[0] != job:
                raise CoreObservationError("Changed audit subject")
            pair = self.answers.setdefault(subject, {})
            if not (job.draw.universal or job.draw.solo) and any(
                    a.actor == actor and i != answer.slot for i, a in pair.items()):
                raise InvalidScope("Two distinct authors required before activation")
            pair.setdefault(answer.slot, answer)
        self._qualify(subject)
        return dict(request=subject, slot=answer.slot, accepted=True)

    def _qualify(self, subject):
        with self.lock:
            pair = self.answers.get(subject, {})
            if len(pair) != 2 or subject in self.service.receipt_pieces:
                return
            job = self.jobs[subject][0]
            answers = (pair[0], pair[1])
        try:
            self.service.qualify_placed(job, self.curve, answers)
        except (CoreRpcUnavailable, CoreObservationError, CoreRpcError, OSError, ValueError, KeyError, TypeError):
            self.service.stats["errors"] += 1
