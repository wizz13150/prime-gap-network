"""M19. One SQLite history, one miner outbox and one chain across expiry, blocks and audits.

The GPU, native certificates, signatures, transport and Core are simulated. The miner,
stage/quote/submit, batch index, opening, audit selection and receipt collection run offline.
"""
import json
import math
from hashlib import sha256
from types import SimpleNamespace
import unittest
from unittest.mock import patch

import test_compact_gold_expired_rebind as h440
import test_expired_self_reports as exp
import test_relay_open_audits as actors
import compact_audit_worker as audit
import gold_publication
from gold_chain_rules import open_audit_seed
from horizon_core_rpc import CoreRpcError
from light_ticket_cycle import LightTicketCycle
from receipt_budget_contract import real_receipt_request
from open_gold_audits import OpenGoldAuditOpening
from relay_open_audits import OpenAuditService, open_audit_route
from report_commitment import canonical_bytes, digest, seal_report
from ticket_intent import _id, _tagged_hash
from planned_gold_settlement import _claim_payload

DRAW = (actors.AUDITOR, actors.OTHER)
GAPS = {1478: (150369541790214236881, 1288), 1353: (150338268368908818019, 1302)}
COUNTS = actors.COUNTS


class CountProof(actors.FakeCountProof):
    def pending_state(self):
        return dict(count_root=self.count_root)


class Core:
    """A claim becomes visible only after submitblock. Its child supplies the beacon."""
    def __init__(self, gateway):
        self.g = gateway
        self.original = gateway._call
        self.blocks = [exp.PARENT]
        self.claims = {}
        self.settled = {}
        self.receipts = {}
        self.quotes = {}
        self.reports = {}
        self.candidate = None

    @property
    def height(self):
        return 439 + len(self.blocks)

    def head(self):
        return dict(genesis=exp.CHAIN, head_hash=self.blocks[-1], head_height=self.height, ready=True)

    def call(self, method, args):
        head = self.blocks[-1]
        if method == "getpgngoldticketplan" and len(args) == 6:
            return dict(head_hash=head, self_admitted=[v for v in args[-1] if int(v) not in self.claims])
        if method == "getblockheader":
            h = 440 + self.blocks.index(args[0])
            return dict(height=h, hash=args[0], confirmations=self.height - h + 1)
        if method == "getblockhash":
            return self.blocks[args[0] - 440]
        if method == "getpgnscientificwork":
            key, root, _, claim, commitment, candidate = args
            r = self.reports[key]
            assert root == r.scientific_root and r.range_number not in self.claims
            assert int(candidate["gap"]) / math.log(int(candidate["lower_prime"])) >= 27.5
            self.quotes[claim] = (r, commitment)
            return dict(schema="PGN_NATIVE_SCIENTIFIC_WORK1", parent=head, height=self.height+1,
                        request_id=key, accepted=False, genesis=exp.CHAIN, report_root=root,
                        gold_candidate=candidate, target_numerator="55", target_denominator="2")
        if method == "getpgnscientifictemplate":
            r, root = self.quotes[args[4]]
            assert args[5] == root
            block = sha256(bytes.fromhex(head + root + args[0])).hexdigest()
            self.candidate = (block, r, root, args[10] if len(args) > 10 else None)
            return dict(height=self.height+1, parent=head, work_verified=True, accepted=False,
                        hash=block, block=block)
        if method == "submitblock":
            block, r, root, witness = self.candidate
            assert args == [block] and r.range_number not in self.claims
            self.blocks.append(block)
            self.g.tip = block
            self.g.roots[block] = root
            self.claims[r.range_number] = (r, self.height)
            if witness is not None:
                self.settle(witness)
            self.candidate = None
            return None
        if method == "getpgngoldauditseed":
            return dict(block=self.blocks[args[0]-440], material="11"*32)
        if method == "getpgngoldauditdraw":
            number, tip, *actor = args
            assert head == tip
            if number not in self.claims:
                raise CoreRpcError(-8, "No Gold on this range")
            r, h = self.claims[number]
            report_id = r.identity[::-1].hex()
            start = 150_000_000_000_000_000_000 + number * 250_000_000_000_000
            draw = dict(request_id=r.request, report_id=report_id, owner=r.owner, bootstrap=False, solo=False,
                        audited=r.request in self.settled, start=str(start), end=str(start+250_000_000_000_000),
                        target_numerator="55", target_denominator="2", entries=2, ranked=[])
            if self.height > h:
                beacon = self.blocks[h+1-440]
                draw.update(beacon=beacon, seed=open_audit_seed(exp.CHAIN, beacon, r.request, report_id),
                            window=2, ranked=list(DRAW))
                if actor:
                    draw["drawn"] = actor[0] in DRAW
            return draw
        if method == "pgnpreviewearlyaudit":
            if len(args) == 6:
                return dict(counts_opening_verified=True)
            if args[0] is None:
                return dict(answers_verified=True, compact_counts_opening_verified=True,
                            receipt_hex=args[7], challenge_anchor=self.receipts[args[7]][1])
            beacon, claim, challenger, nonce, pledge, opening, chosen = args
            r = self.reports[_claim_payload(claim)[:32][::-1].hex()]
            assert {a["actor"] for a in chosen} == set(DRAW)
            proof = OpenGoldAuditOpening(r, beacon, challenger, nonce, pledge, "-", opening)
            receipt = sha256(bytes.fromhex(r.request+beacon)).hexdigest()*6
            self.receipts[receipt] = r, beacon
            return dict(answers_verified=True, compact_counts_opening_verified=True, challenge_anchor=beacon,
                        audit_seed=proof.seed, report_id=proof.report_id, receipt_hex=receipt)
        if method == "getpgnauditstate":
            keys = args[3] if args[3] is not None else [args[2]]
            return [self.settled[k][0] for k in keys if k in self.settled]
        if method == "getpgnworkview" and args[0] == "audits":
            rows = self.settled.get(args[-1])
            return dict(state=dict(bestblockhash=head), reports=[rows[1]] if rows else [], audits=[])
        return self.original(method, args)

    def settle(self, witness):
        r, beacon = self.receipts[witness]
        assert beacon == self.blocks[self.claims[r.range_number][1]+1-440]
        assert r.request not in self.settled
        self.settled[r.request] = (
            dict(request_id=r.request, details_root=r.scientific_root, audited=True,
                 jobs=[dict(slot=i, state="passed", passed_height=self.height) for i in range(2)]),
            dict(request_id=r.request, miner_script=r.owner, report_root=r.identity[::-1].hex(),
                 block=self.blocks[-1], height=self.height))


class ProductionCycle(unittest.TestCase):
    def setUp(self):
        self.fixture = fx = h440.RetainedReport()
        fx.setUp()
        self.addCleanup(fx.doCleanups)
        self.f = f = fx.f
        self.p = p = fx.pub
        self.core = core = Core(f.g)
        f.g._head, f.g._call = core.head, core.call
        f.g.gold_followups_at = lambda head: True
        f.g.gold_audit_centiles_at = lambda head: 8
        f.g.rpc = core
        f.g.work_signer = f.g.signer
        f.g.light_door = object()
        challenger = SimpleNamespace(script=actors.OUTSIDER, sign=exp.sign)
        f.g.open_audits = self.service = OpenAuditService(f.g, challenger=challenger, handoff=True)
        self.proof = CountProof()
        proofs = {}

        def count_proof(helper, counts, *, retained=None):
            # Like the native helper, reopen the saved commitment, even after
            # the next generation has selected a different blinding factor.
            self.assertEqual(tuple(map(int, counts)), tuple(COUNTS))
            if retained is None:
                proofs[self.proof.count_root] = self.proof
                return self.proof
            self.assertIn(retained["count_root"], proofs)
            saved = proofs[retained["count_root"]]
            self.assertEqual(retained, saved.pending_state())
            return saved

        self.enterContext(patch.object(audit.EarlyGoldCountProof, "create", side_effect=count_proof))
        self.enterContext(patch("light_ticket_cycle.time", side_effect=lambda: f.now))
        p.client.status.side_effect = core.head
        p.client.stage_compact_report.side_effect = self.stage
        p.client.planned_gold_work.side_effect = self.quote
        p.client.submit_planned_gold.side_effect = self.submit
        p.client.collect_compact_receipts.return_value = (None, p.client.preferred_gateway)
        p.client.collect_compact_receipts.side_effect = real_receipt_request
        p.client.exchange_open_audit = self.exchange
        reader = object.__new__(exp.LightWorkClient)
        reader.genesis = exp.CHAIN
        reader._exchange = self.request
        reader._gateways, reader._preferred = (p.client.preferred_gateway,), p.client.preferred_gateway
        reader._exchange_at = lambda endpoint, *args: self.request(*args)
        reader._assigned_work_gateway = lambda head, report: None
        reader._door_tickets = None
        self.reader = reader
        quote = f.g.planned_work

        def planned(payload):
            observation = quote(payload)
            observation["work"]["anchor"] = payload["anchor"]
            return observation

        f.g.planned_work = planned
        p.client.observe_compact_report = reader.observe_compact_report
        p.client.settled_compact_report = reader.settled_compact_report
        p.miner.verify = self.verify
        self.addCleanup(self.service.stop)

    @staticmethod
    def verify(actor, challenge, signature):
        return exp.verify(actor, signature, challenge)

    def request(self, method, route, schema, payload):
        if route == "/v1/planned-report":
            try:
                return self.f.settlement.stage_report(payload)
            except exp.InvalidScope as error:
                raise h440.WorkConnectionError(str(error)).at(("offline", 0, None), route, 400) from error
        self.assertEqual(route, "/v1/planned-gold-inclusion")
        return self.fixture.batch.inclusion(payload)

    def stage(self, anchor, parent, r, sig):
        result = self.reader.stage_compact_report(anchor, parent, r, sig)
        self.core.reports[r.request] = r
        return result

    def quote(self, head, request, *, report, **fields):
        self.assertEqual(self.core.reports[request], report)
        return self.f.settlement.prepare_compact(dict(head_hash=head, request_id=request, **fields))

    def submit(self, parent, request, root, proof, height, **fields):
        self.assertEqual(height, self.core.height+1)
        return self.f.settlement.submit(dict(head_hash=parent, request_id=request,
                                             commitment=root, proof=proof, **fields))

    def exchange(self, head, action, payload):
        return open_audit_route(self.f.g, action, dict(payload, head_hash=head))

    def expire(self):
        f = self.f
        for number in (1466, 1434):
            old = f.stage(exp.reservation(number))
            path = audit.compact_report_path(self.p.root, old.request)
            self.fixture.retain(old, path)
        f.now = old.deadline
        f.g.window = [1434, 1466, *sorted(GAPS)]
        f.service.window()
        self.assertEqual(len(f.archive()), 2)
        self.assertEqual(f.db.execute("SELECT count(*) FROM compact_gold_reports").fetchone()[0], 0)
        self.assertEqual(len(list(self.fixture.handoff._active())), 2)

    def produce(self, number):
        f, p = self.f, self.p
        f.g.window = [number]
        f.store.rng = SimpleNamespace(choice=lambda pool: pool[pool.index(number)])
        piece = f.service.reserve(f.now)
        self.assertEqual(piece.range, number)
        self.assertEqual(piece.deadline, f.now + exp.HOUR)
        lower, gap = GAPS[number]
        start = 150_000_000_000_000_000_000 + number * 250_000_000_000_000
        self.assertTrue(start <= lower < lower + gap < start + 250_000_000_000_000)
        ticket = _tagged_hash("PGN/TICKET-LANE-TICKET/1", _id(piece.request))
        p.work.update(range=number, request_id=piece.request, ticket=ticket,
                      start=str(start), length="250000000000000", assigned_ticket=piece.lease_wire(),
                      target_numerator="55", target_denominator="2")
        p.best = dict(lower_prime=str(lower), upper_prime=str(lower+gap), gap=gap)
        body = p.computed["body"]
        body.update(start=str(start), end=str(start+int(p.work["length"])), positions=p.work["length"],
                    ticket_id=ticket, counts=list(map(str, COUNTS)), best=[p.best])
        p.computed["sha256"] = digest(body)
        p.sealed = seal_report(p.computed, p.work)
        p.folder = p.root/"tickets"/ticket
        p.folder.mkdir(parents=True, exist_ok=True)
        (p.folder/"network-report.json").write_bytes(canonical_bytes(p.sealed))
        p.catalogue()
        p.builder.return_value = dict(p.evidence, lower_prime=str(lower))
        proof = b"\x6a" + gold_publication.push(b"PGNPROOF-UNAPPROVED-1")
        proof += gold_publication.push(gold_publication.SCIENCE_BLOCK + _id(piece.request))
        gold_publication.assemble.return_value = proof.hex()
        p.client.gold_followup_head = f.g.tip
        answer = self.fixture.publish()
        self.assertTrue(answer["accepted"])
        self.assertEqual(answer["block"], self.core.blocks[-1])
        self.assertEqual(self.core.claims[number][0].request, piece.request)
        return piece.request

    def inclusion(self, request):
        return self.fixture.batch.inclusion(dict(head_hash=self.f.g.tip, request_id=request))["inclusion"]

    def test_expired_reports_then_gold_child_and_two_audits(self):
        self.expire()
        first = self.produce(1478)
        self.assertEqual(self.inclusion(first)["height"], 441)
        self.assertNotIn("seed", self.inclusion(first))
        self.fixture.handoff.open_audit_round(self.f.g.tip)
        self.assertFalse(self.service.openings)
        self.f.now += 300
        self.produce(1353)
        self.assertEqual(self.core.height, 442)
        self.assertEqual(self.inclusion(first)["seed"]["block"], self.f.g.tip)
        self.fixture.handoff.open_audit_round(self.f.g.tip)
        self.assertIn(first, self.service.openings, self.fixture.handoff.status.call_args_list)

        opening = self.service.openings[first][0]
        self.assertEqual(opening.beacon, self.f.g.tip)
        self.assertEqual(opening.report, self.core.reports[first])
        for actor in DRAW:
            self.answer(actor, opening)
            self.service.step()
            if actor == DRAW[0]:
                self.assertIsNone(self.service.collect(), "One auditor is insufficient")
        receipt = self.service.collect(expected_head=self.f.g.tip)
        self.assertIsNotNone(receipt)
        # Another miner carries the qualified receipt in the next block.
        child = digest({"parent": self.f.g.tip, "receipt": receipt})
        self.core.blocks.append(child)
        self.f.g.tip = child
        self.core.settle(receipt)
        self.assertEqual(self.inclusion(first)["settlement"], dict(block=child, height=443))
        self.assertIsNone(self.service.collect(), "A settled receipt must never be collected twice")
        self.assertEqual(len(self.f.archive()), 2)

    def answer(self, actor, opening):
        def calculate(jobs):
            start = 150_000_000_000_000_000_000 + opening.report.range_number * 250_000_000_000_000
            for job in jobs:
                index = (int(job["start"]) - start) // 2_500_000_000_000
                body = dict(schema="PGN_HORIZON_COMPUTED_REPORT_V1", start=job["start"], end=job["end"],
                            positions=str(int(job["end"])-int(job["start"])), ticket_id=job["ticket_id"],
                            policy_sha256=job["threshold_policy"]["sha256"],
                            counts=[str(COUNTS[index])] + ["0"]*99, best=[])
                yield dict(body=body, sha256=digest(body), network_accepted=False)

        cycle = LightTicketCycle(self.p.client, actor=actor, actor_script=actor, state=self.p.root/actor,
                                 sign=lambda msg: exp.sign(actor, msg))
        worker = audit.CompactAuditHandoff(cycle, lambda jobs: list(calculate(jobs)), self.verify, self.fail)
        jobs = worker.open_audit_round(self.f.g.tip)
        self.assertEqual(len(jobs), 1)
        self.assertTrue(worker.compute(jobs[0]))
        answers = self.service.answers[opening.subject][actor][0]
        self.assertEqual(tuple(c for a in answers for c in a["counts"]), opening.sampled_counts())

    def test_expired_member_cannot_pin_the_next_two_publications(self):
        # The gateway cleans up another member at E after the miner signed.
        old = self.fixture.old
        self.f.g.window = sorted([old.range, *GAPS])
        self.f.stage(old)
        self.f.now = old.deadline - 1
        self.f.service.window()
        self.check_recovery(old.deadline)

    def test_expired_winner_cannot_pin_a_later_gold(self):
        # Temporary outage while this winner is alive, then E passes at the same tip.
        self.expire()
        self.check_recovery(self.f.now + exp.HOUR, outage=True)

    def check_recovery(self, deadline, *, outage=False):
        pending = self.p.root / "gold-pending-publication.json"
        attempts, refusals = [], []

        def send(*args, **fields):
            intent = json.loads(pending.read_bytes())
            self.assertEqual(args[1:3], (intent["request_id"], intent["commitment"]))
            attempts.append(args[1:3])
            if len(attempts) == 1:
                if outage:
                    raise h440.WorkServiceUnavailable("transport interrupted")
                self.f.now = deadline
                self.f.service.window()
            try:
                return self.submit(*args, **fields)
            except exp.InvalidScope as error:
                raise h440.WorkConnectionError(str(error)).at(
                    ("offline", 0, None), "/v1/planned-gold-submit", 400) from error

        self.p.client.submit_planned_gold.side_effect = send
        try:
            self.produce(1478)
        except h440.WorkConnectionError as error:
            refusals.append(str(error))
        self.assertTrue(attempts)
        if outage:
            self.f.now = deadline
            self.f.service.window()
        if self.core.height == 440:
            try:
                self.fixture.publish()
            except h440.WorkConnectionError as error:
                refusals.append(str(error))
        try:
            self.produce(1353)
        except h440.WorkConnectionError as error:
            refusals.append(str(error))
        self.assertIn(1353, self.core.claims, (len(attempts), len(set(attempts)), refusals))
        if not outage:
            self.assertIn(1478, self.core.claims, "the first winner remained valid")

    def test_reassigned_included_before_settlement_cannot_veto_unrelated_gold(self):
        self.expire()
        f = self.f
        new = f.stage(exp.reservation(1466, exp.BOB, f.now))
        root = f.batch(new)
        self.core.blocks.append(exp.BLOCK)
        f.g.tip = exp.BLOCK
        f.g.roots[exp.BLOCK] = root
        with f.db:
            self.fixture.batch.accept(f.db, (exp.CHAIN, exp.PARENT, new.request), root, exp.BLOCK, 441)
        self.assertEqual(self.inclusion(new.request)["height"], 441)
        self.assertNotIn(new.request, self.core.settled)
        self.produce(1478)

    def test_reissued_range_after_interrupted_batch_can_publish(self):
        self.expire()
        client = self.p.client
        prepare = client.planned_gold_batch.side_effect
        client.planned_gold_batch.side_effect = h440.WorkServiceUnavailable("batch interrupted")
        with self.assertRaisesRegex(h440.WorkServiceUnavailable, "batch interrupted"):
            self.produce(1478)
        client.planned_gold_batch.side_effect = prepare
        self.f.now += exp.HOUR
        self.f.service.window()
        self.assertEqual(len(self.f.archive()), 3)
        self.produce(1478)

    def save_generation(self, piece):
        work = dict(request_id=piece.request, ticket=_tagged_hash("PGN/TICKET-LANE-TICKET/1", _id(piece.request)),
                    range=piece.range, assigned_ticket=piece.lease_wire())
        data = self.p.computed
        data["body"].update(ticket_id=work["ticket"], counts=list(map(str, COUNTS)))
        data["sha256"] = digest(data["body"])
        sealed = seal_report(data, dict(self.p.work, **work))
        folder = self.p.root / "tickets" / work["ticket"]
        folder.mkdir(parents=True, exist_ok=True)
        (folder / "network-report.json").write_bytes(canonical_bytes(sealed))
        _, body = self.p.miner._retained_report(work["ticket"], sealed["report_root"])
        return self.p.miner._owned_compact_report(
            exp.ANCHOR, work, sealed["report_root"], 0, None, body, {"details_root": "55" * 32})

    def test_delayed_stage_ack_cannot_overwrite_reissued_commitment(self):
        old = self.fixture.old
        self.f.now = old.deadline - 1
        new = exp.reservation(old.range, issued=old.deadline)
        path = self.fixture.old_path

        def delayed(*args):
            result = self.stage(*args)
            self.f.now = old.deadline
            self.f.service.window()
            self.save_generation(new)
            self.assertEqual(audit.read_state(path)["assigned_ticket"], new.lease_wire())
            return result

        self.p.client.stage_compact_report.side_effect = delayed
        list(self.fixture.handoff._inspect(exp.PARENT, rebind=True))
        self.p.client.stage_compact_report.assert_called_once()
        self.assertTrue(audit.read_state(path)["assigned_ticket"] == new.lease_wire(),
                        "Late acknowledgement resurrected the expired generation")

    def test_reissue_then_late_inclusion_rechecks_previous_generation_on_restart(self):
        old = self.fixture.old
        self.fixture.old_path.unlink()
        report, path, _ = self.save_generation(old)
        self.stage(exp.ANCHOR, exp.PARENT, report, exp.sign(exp.ALICE, report.challenge(exp.PARENT)))
        root = self.f.batch(old)
        self.f.now = old.deadline
        self.f.service.window()
        # The second commitment has a fresh blinding factor, hence a new identity.
        self.proof = CountProof()
        self.proof.count_root = "c1" * 32
        new_report, _, _ = self.save_generation(exp.reservation(old.range, issued=old.deadline))
        self.assertNotEqual(report.identity, new_report.identity)
        archived, = path.parent.glob(path.name + ".expired-*")
        self.assertEqual(audit.read_state(archived)["assigned_ticket"], old.lease_wire())
        self.f.g.roots[exp.BLOCK] = root
        self.f.g.tip = exp.BLOCK
        self.core.blocks.append(exp.BLOCK)
        self.core.claims[old.range] = (report, 441)
        self.f.service.window()
        self.assertIn(old.range, self.f.store.spent(None))
        # On restart, a miner must present the very lease carried by the late block.
        self.core.blocks.append(exp.FORK)
        self.f.g.tip = exp.FORK
        draw = self.core.call("getpgngoldauditdraw", [old.range, exp.FORK])
        self.assertEqual(draw["report_id"], report.identity[::-1].hex())
        self.assertEqual(draw["beacon"], exp.FORK)
        notes = []
        worker = audit.CompactAuditHandoff(self.p.miner, None, self.verify, notes.append)
        observed = []

        def exchange(head, action, payload):
            if action == "work":
                observed.extend(item["ticket"] for item in payload["reports"])
            return self.exchange(head, action, payload)

        self.p.client.exchange_open_audit = exchange
        for _ in range(2):
            worker.open_audit_round(exp.FORK)
        self.assertTrue(old.lease_wire() in observed, "Archived generation missing from both audit rounds")
        self.assertIn(old.request, self.service.openings)
        self.assertEqual(self.service.openings[old.request][0].report, report)
        self.assertEqual(notes, ["Gold audit opened at its beacon"])

    def test_archive_reopens_after_settlement_reorg_without_rosettes_control(self):
        self.check_archive(rosettes=False)

    def test_archive_reopens_after_settlement_reorg_with_rosettes_enabled(self):
        self.check_archive(rosettes=True)

    def check_archive(self, *, rosettes):
        self.expire()
        first = self.produce(1478)
        detail = self.p.folder / "network-report.json"
        self.f.now += 300
        self.produce(1353)
        beacon = self.f.g.tip
        worker = self.fixture.handoff
        worker.rosette_builder = "offline" if rosettes else None
        # A temporarily settled branch then leaves the chain. This report
        # contains a Gold only, so publishing rosettes needs no native tool.
        paid = digest({"parent": beacon, "paid": first})
        self.core.blocks.append(paid)
        self.f.g.tip = paid
        self.p.client.exchange_open_audit = lambda *args: dict(settled=[first])
        worker.open_audit_round(paid)
        self.assertEqual(first in worker._rosettes_due, rosettes)
        self.assertTrue(detail.is_file())
        # A concurrent handover of the second report deliberately skips an ordinary offer.
        handover = worker._handover
        if handover is not None:
            handover.join(3)
            self.assertFalse(handover.is_alive())
        worker._offer_due_rosettes(lambda: False)
        self.assertNotIn(first, worker._rosettes_due)
        self.core.blocks.pop()
        self.f.g.tip = beacon
        self.p.client.exchange_open_audit = self.exchange
        notes = []
        restarted = audit.CompactAuditHandoff(self.p.miner, None, self.verify, notes.append)
        restarted.open_audit_round(beacon)
        self.assertIn(first, self.service.openings, (notes, detail.is_file()))
