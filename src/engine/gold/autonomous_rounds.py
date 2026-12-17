"""Block-backed audit work. No presence list, owner callback or exclusive job lease.

The node indexes the local validated branch. Partial answers are replaceable:
a peer with only the blocks can recompute both slots. Core remains the only
authority for qualification and settlement. No network enables this by default.
"""
from dataclasses import dataclass
from threading import RLock
import time

from autonomous_audits import AuditJob, Placed, reservation
from autonomous_deposit import Deposit
from autonomous_index import VALIDATED, ReportIndex, validated
from autonomous_opening_proto import _require
from autonomous_witness_proto import Answer, centile_point
from compact_audit_dialogue import AUDIT_SLOTS_PER_TICKET
from gold_audit_proof import MAX_SIGNATURE_BYTES
from gold_chain_rules import rules_for
from horizon_core_rpc import CoreRpcError, CoreRpcUnavailable
from light_gateway import CoreObservationError, InvalidScope
from relay_gold import decode_piece, encode_piece
from self_reservations import SelfReservation
from ticket_intent import _id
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
ANSWER_ATTEMPTS = 6  # an answer refused while the node reads a new block is sent again for a minute
ANSWER_RETRY_SECONDS = 10
HEAD_WAIT_STEPS, HEAD_WAIT_SECONDS = 6, 0.5  # an answer on a block not read yet waits up to 3 s for it


def prior_key(request):
    """Where the answers of a report audited before its block wait for that block."""
    return PRIOR + request


@dataclass(frozen=True)
class Slot:
    job: AuditJob
    slot: int
    expires_at: None = None  # inclusion, not an extension of the ticket's signed hour
    target: tuple | None = None  # merit target of the audited counts, from the node's own Core draw


_WIRE = {"block", "beacon", "slot", "proofs", "signature"}
ANSWER = "deposit-answer"
MAX_DISPUTES = 8  # per report: enough to show that an audit failed


def _answer_wire(job, answer, points=None):
    """points: what this auditor found, only when it differs from the miner's deposit."""
    wire = dict(block=job.placed.block, beacon=job.draw.beacon, slot=answer.slot,
                proofs=answer.proofs.hex(), signature=answer.signature.hex())
    return wire if points is None else dict(wire, points=points.hex())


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
            tasks.extend(Slot(job, i, target=None if None in target else target) for i in slots)
        return tuple(tasks)

    def samples(self, worker, task):
        """The function that gives (count, trace) for each centile of this slot."""
        return self.compute

    def perform(self, worker, task, submit):
        job, actor = task.job, worker.cycle.script
        compute, found = self.samples(worker, task), []

        def searched(start, end, index):
            sample = compute(start, end, index)
            found.append(centile_point(self.curve, job.draw.report, index, sample))
            return sample

        answer = job.answer(self.curve, actor, task.slot, lambda _, msg: worker.cycle.sign(msg), compute=searched)
        worker.cycle.note_completed_computation()
        points = b"".join(found)
        if points == job.committed(task.slot):
            points = None
        else:
            worker.status("Audit failed: this search differs from the miner's deposit")
        body = dict(request=job.placed.subject, answers={"autonomous": _answer_wire(job, answer, points)})

        def send():
            # The answer is computed at the end of the miner's own search, often just as a block arrives: the
            # node refuses it until it has read that block. The answer stays valid, so it is sent again.
            from light_work_client import WorkConnectionError
            for attempt in range(ANSWER_ATTEMPTS):
                if attempt:
                    time.sleep(ANSWER_RETRY_SECONDS)
                try:
                    reply = worker._open_audit_exchange(worker.cycle._ready_head(), "answer", body)
                except (OSError, ValueError, WorkConnectionError):
                    continue
                if (isinstance(reply, dict) and reply.get("request") == body["request"]
                        and reply.get("slot") == task.slot and reply.get("accepted") is True):
                    return True
            worker.status("Autonomous audit answer not confirmed")
            return False

        if submit is None:
            return send()
        submit(send)
        return True


class AutonomousRounds:
    """Single indexer in OpenAuditService.step, concurrent signed work/answer requests.

    No remote mining request waits for the historical block scan, and a restart
    resumes it where it stopped (ReportIndex).
    """
    def __init__(self, service, curve, admits, store=None):
        self.service, self.curve, self.admits = service, curve, admits
        self.index = ReportIndex(service.genesis, store)
        self.lock = RLock()
        self.head = None
        self.height = None
        self.pending = {}
        self.jobs = {}
        self.draws = {}  # subject -> its draw at this head, for the ticket table
        self.answers = {}
        self.disputes = {}  # subject -> {(actor, slot): wire}: searches that differ from the miner's deposit
        self.announce = None  # the neighbour relay's publish_soon, once it carries DepositAnswerKind
        self.incomplete = False
        # Finished reports not in a block yet, audited on the tip their auditor read (Alex, 16 Dec 2026: "les
        # audits deviennent affectables dès que la ligne est orange"): request -> (job, draw, anchor height).
        # Their answers are kept under prior_key(request) until a block holds the report.
        self.prior = {}
        self.offered = {}  # prior_key(request) -> {slot: actor}: the audits a miner took (violet)
        self.anchors = {}  # subject -> anchor height of a placed report audited before its block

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
        service = self.service
        head = service.gateway._head()
        if not head.get("ready"):
            return
        rules = rules_for(service.genesis)
        tip, height = head["head_hash"], head["head_height"]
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
        if self.head != tip or self.incomplete:
            jobs, draws = {}, {}
            # Complete only when the last block read is this tip, not its rival of the same height.
            incomplete = not self._index(rules, height) or not self.index.stands_on(tip)
            pending = self.index.pending()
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
            with self.lock:
                prior, kept = dict(self.prior), {s: (self.jobs.get(s), a) for s, a in self.anchors.items()}
            for subject, placed in pending.items():
                old, anchor = kept.get(subject, (None, None))
                if (old is not None and old[0].prior and old[0].placed == placed and
                        rules.prior_anchor_allowed(placed.height, anchor) and self._on_branch(old[0].draw.beacon, anchor)):
                    jobs[subject], anchors[subject] = old, anchor  # same job: its answers stay
                    continue
                held = prior.get(placed.deposit.report.request)
                if (held is None or not rules.prior_anchor_allowed(placed.height, held[2]) or
                        placed.deposit != held[0].placed.deposit or not self._on_branch(held[0].draw.beacon, held[2])):
                    continue
                key = prior_key(placed.deposit.report.request)
                with self.lock:
                    answers, taken = dict(self.answers.get(key, {})), self.offered.get(key)
                if answers or taken:
                    jobs[subject] = held[0].placed_in(placed), held[1]
                    moved[subject], anchors[subject] = (answers, dict(taken or {})), held[2]
            if service._head() != tip:
                return
            self.index.keep()
            with self.lock:
                for subject, (old, _) in self.jobs.items():
                    new = jobs.get(subject)
                    if not new or not self._same(old, new[0]):
                        self.answers.pop(subject, None)
                        self.disputes.pop(subject, None)
                        self.offered.pop(subject, None)
                        if new or subject in pending:
                            service._drop_receipt(subject)
                for subject, (answers, taken) in moved.items():
                    held = self.answers.setdefault(subject, {})
                    for slot, answer in answers.items():
                        held.setdefault(slot, answer)
                    for slot, actor in taken.items():
                        self.offered.setdefault(subject, {}).setdefault(slot, actor)
                self.anchors = anchors
                self.head, self.height, self.incomplete = tip, height, incomplete
                self.pending, self.jobs, self.draws = pending, jobs, draws
        # A report finished since the last look is offered at once, not at the next block (Alex, 16 Dec 2026).
        with self.lock:
            same, held, pending, incomplete = self.head == tip, dict(self.prior), dict(self.pending), self.incomplete
        if same:
            prior = {} if incomplete else self._prior_jobs(rules, tip, height, pending, held)
            if service._head() == tip:
                with self.lock:
                    for request, (job, _, _) in self.prior.items():
                        # Gone, or drawn again on another tip: the answers of the old draw are worthless.
                        if request not in prior or prior[request][0].draw.beacon != job.draw.beacon:
                            self.answers.pop(prior_key(request), None)
                            self.disputes.pop(prior_key(request), None)
                            self.offered.pop(prior_key(request), None)
                    self.prior = prior
        # A temporarily unavailable preview never consumes the answers.
        with self.lock:
            ready = [s for s, pair in self.answers.items() if len(pair) == 2 and not s.startswith(PRIOR)]
        for subject in ready:
            self._qualify(subject)

    def _on_branch(self, block, height):
        try:
            return self.service.rpc.call("getblockhash", [height]) == block
        except (CoreRpcError, CoreRpcUnavailable, OSError, ValueError):
            return False

    def _staged(self):
        """The signed deposits of the reports finished on this node and not in a block yet."""
        import sqlite3
        from contextlib import closing
        store = getattr(getattr(self.service.gateway, "gold_settlement", None), "database", None)
        if store in (None, ":memory:"):
            return []
        try:
            with closing(sqlite3.connect(str(store), timeout=2)) as db:
                return db.execute("""SELECT request_id,report_id,script FROM compact_gold_deposits
                                     WHERE genesis=? AND deadline>?""",
                                  (self.service.genesis, int(time.time()))).fetchall()
        except sqlite3.Error:
            return []

    def _prior_jobs(self, rules, tip, height, pending, held):
        """Every finished report of this node that no block holds yet, with the draw of the tip its audits
        were first offered on, while a block placing it now could still settle them on that tip."""
        if not rules.prior_anchor_open(height + 1):
            return {}
        placed = {p.deposit.report.request for p in pending.values()}
        found = {}
        for request, report_id, script in self._staged():
            if request in placed or request in self.service.settled or type(script) is not bytes:
                continue
            kept = held.get(request)
            if (kept is not None and kept[0].placed.deposit.script() == script and
                    rules.prior_anchor_allowed(height + 1, kept[2]) and self._on_branch(kept[0].draw.beacon, kept[2])):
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

    def offers(self, actor, tip, limit=AUDIT_SLOTS_PER_TICKET):
        with self.lock:
            if self.head != tip or not limit:
                return []
            remaining = {}
            every = list(self.jobs.items()) + [(prior_key(request), (job, draw))
                                               for request, (job, draw, _) in self.prior.items()]
            for subject, (job, _) in every:
                if subject in self.service.receipt_pieces or not job.draw.allowed(actor):
                    continue
                pair = self.answers.get(subject, {})
                # A search that differs is not repeated by the same auditor: the report waits for another one.
                if any(author == actor for author, _ in self.disputes.get(subject, ())):
                    continue
                slots = [i for i in (0, 1) if i not in pair]
                if not (job.draw.universal or job.draw.solo):
                    # Historical draw during a staggered activation.
                    if any(item.actor == actor for item in pair.values()):
                        continue
                    slots = slots[:1]
                remaining[subject] = slots
            offers = []
            for subject, slots in select_slots(remaining, limit):
                job, draw = (self.jobs[subject] if subject in self.jobs else
                             self.prior[subject[len(PRIOR):]][:2])
                p = job.placed
                # Every audit handed to a miner is recorded, in a block or not (Alex, 17 Dec 2026: violet only
                # once a miner took it, at most 3 at a ticket's start; the others stay orange).
                taken = self.offered.setdefault(subject, {})
                for slot in slots:
                    taken[slot] = actor
                offers.append(dict(deposit=p.deposit.script().hex(), block=p.block, height=p.height,
                                   position=p.position, path=list(p.path), draw=draw, slots=slots))
            return offers

    def receive(self, actor, tip, subject, item):
        # The answer often arrives with the block that follows it: the indexer reads that block within seconds
        # (3 s at most here, under the miner's 5 s request timeout).
        # Waiting for it here spares the miner a refusal and a resend (WIZZ, 17 Dec 2026).
        for _ in range(HEAD_WAIT_STEPS):
            with self.lock:
                if self.head == tip:
                    break
            time.sleep(HEAD_WAIT_SECONDS)
        with self.lock:
            if type(subject) is not str or self.head != tip:
                raise InvalidScope("Unknown autonomous report at this head")
            if subject not in self.jobs and subject in self.prior:
                job, subject = self.prior[subject][0], prior_key(subject)
            elif subject in self.jobs:
                job = self.jobs[subject][0]
            else:
                raise InvalidScope("Unknown autonomous report at this head")
        try:
            answer, points = self._judge(job, actor, item)
        except (KeyError, ValueError, TypeError) as error:
            raise InvalidScope("Invalid autonomous answer") from error
        if self.service._head() != tip:
            raise CoreObservationError("Changed audit head")
        with self.lock:
            current = (self.prior.get(subject[len(PRIOR):], (None,))[0] if subject.startswith(PRIOR)
                       else self.jobs.get(subject, (None,))[0])
            if self.head != tip or current != job:
                raise CoreObservationError("Changed audit subject")
            if points is None and self._second_of_one_author(job, subject, actor, answer.slot):
                raise InvalidScope("Two distinct authors required before activation")
            self._keep(subject, actor, answer, points, item)
        if subject.startswith(PRIOR):
            return dict(request=subject[len(PRIOR):], slot=answer.slot, accepted=True)
        if self.announce is not None:
            self.announce()
        self._qualify(subject)
        return dict(request=subject, slot=answer.slot, accepted=True)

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

    def _keep(self, subject, actor, answer, points, item):
        if points is None:
            self.answers.setdefault(subject, {}).setdefault(answer.slot, answer)
            return
        held = self.disputes.setdefault(subject, {})
        if (actor, answer.slot) not in held and len(held) < MAX_DISPUTES:
            held[(actor, answer.slot)] = dict(item)
            self.service.stats["dissent"] += 1

    def placed_ranges(self, tip):
        """The ranges of the reports the blocks of this branch hold and that are not audited yet, as Core confirmed
        them at this tip (self.draws): during a reorganisation a report of the rival branch never counts."""
        with self.lock:
            if self.head != tip:
                return frozenset()
            return frozenset(placed.deposit.report.range_number for subject, placed in self.pending.items()
                             if subject in self.draws)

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
                    taken = dict(self.offered.get(subject, {}))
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
            pair, taken = dict(self.answers.get(key, {})), dict(self.offered.get(key, {}))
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
            job = rounds.jobs[subject][0]
        if wire.get("block") != job.placed.block or wire.get("beacon") != job.draw.beacon:
            return None  # another branch, perhaps ahead of this node
        if not job.draw.allowed(actor):
            # The window of authors widens with each block: a neighbour one block ahead may already see it.
            return None if actor in job.draw.ranked else False
        try:
            answer, points = rounds._judge(job, actor, wire)
        except Exception:
            return False
        with rounds.lock:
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
            job = rounds.jobs.get(subject, (None,))[0]
            if job is None or wire.get("block") != job.placed.block or wire.get("beacon") != job.draw.beacon:
                return
            answer, points = _answer(job, actor, wire)
            if points is None and rounds._second_of_one_author(job, subject, actor, answer.slot):
                return
            rounds._keep(subject, actor, answer, points, wire)
        rounds._qualify(subject)

    def pieces(self):
        rounds, found = self.rounds, []
        with rounds.lock:
            for subject, pair in rounds.answers.items():
                job = rounds.jobs.get(subject, (None,))[0]
                if job is not None:
                    found.extend(self.encode(rounds.service.genesis, subject, a.actor, _answer_wire(job, a))
                                 for a in pair.values())
            for subject, held in rounds.disputes.items():
                found.extend(self.encode(rounds.service.genesis, subject, actor, wire)
                             for (actor, _), wire in held.items())
        return found
