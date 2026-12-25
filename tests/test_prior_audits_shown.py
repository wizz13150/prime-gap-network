"""The audits of finished tickets show before any block holds them, the same on every node (Alex, 16-17 Dec 2026).

Testnet 551f12d3, block 31, WIZZ: a single miner, no block for 30 minutes, seven finished tickets. The node held their
answers and sent them with each page, but without `issued`: Horizon refused the whole page ("Audit slot or issue height
invalid") and kept the last one it had accepted, all orange. On ALEX they were orange too: no node sent its neighbours
the audits taken or answered before a block, and a restart lost them. Real miner, real node services, the real relay
between them over a simulated Core transport, Horizon's own page check.
"""
from contextlib import closing
from dataclasses import replace
from pathlib import Path
import json
import sqlite3
from tempfile import TemporaryDirectory
from types import SimpleNamespace
import unittest
from unittest.mock import patch

import test_m20_autonomous as m20  # Sets up the engine import paths.
import autonomous_rounds
from autonomous_audits import AuditJob, Placed
from autonomous_rounds import PRIOR_ANSWER, TAKEN, PriorAnswerKind, TakenKind
from horizon_core_rpc import CoreRpcError
from incident_ticket_keys import probe
from light_work_client import LightWorkClient, WorkConnectionError
from neighbour_relay import NeighbourRelay
from planned_work_gateway import PlannedWorkGateway
from relay_open_audits import RECEIPT, OpenAuditService, add_open_audit_kinds
from test_work_relay import Clock, Net
from work_relay import STALE

m = m20.m
TICKETS = 3
FIRST = m.HEIGHT - 1  # the tip when the tickets are finished; the block of HEIGHT holds them in the last tests
OLDER = m.vectors.beacon(60)  # the block below FIRST
RULES = replace(m.RULES, autonomous_audits_from=FIRST - 1, claim_anchor_from=1, prior_anchor_from=1, prior_anchor_reach=6)


class Node(unittest.TestCase):
    """One full node: its Core, its store of finished reports, its audit service, its relay."""
    miner = m20.BlockAuditTests.miner

    def runTest(self):
        pass

    def open(self, case, name):
        self.case, self.name = case, name
        self.height, self.calls, self.events = FIRST, case.calls, case.events
        self.database = Path(case.folder) / f"{name}.sqlite"
        with closing(sqlite3.connect(self.database)) as db, db:
            db.execute("""CREATE TABLE compact_gold_deposits (genesis TEXT, request_id TEXT, report_id TEXT,
                          proof TEXT, deadline INTEGER, script BLOB)""")
        case.addCleanup(self.doCleanups)
        self.restart()
        return self

    def restart(self):
        def ready(tip, why):
            self.assertEqual(self.head()["head_hash"], tip)
            return self.head()

        signer = SimpleNamespace(script=m.B, verify=m.verify, sign=m.no_owner)
        self.gateway = SimpleNamespace(genesis=m.CHAIN, work_signer=signer, light_door=object(), _head=self.head,
                                       rpc=SimpleNamespace(call=self.rpc), _ready_head=ready,
                                       gold_settlement=SimpleNamespace(database=str(self.database)))
        self.relay = NeighbourRelay(None, None, lambda: None, relay_options=dict(clock=self.case.clock))
        self.relay.relay.transport = self.case.net.core(self.name)
        with patch.object(OpenAuditService, "start"):
            self.service = add_open_audit_kinds(
                self.relay, self.gateway, handoff=True, autonomous_curve=m.key,
                autonomous_admits=lambda parent, height, report, lease: m.admitted(report, lease))
        self.addCleanup(self.service.stop)

    def finish(self, *numbers):
        """These finished reports reach this node, as the report relay brings them."""
        with closing(sqlite3.connect(self.database)) as db, db:
            for number in numbers:
                r = self.case.placed[number].deposit.report
                db.execute("INSERT INTO compact_gold_deposits VALUES(?,?,?,?,?,?)",
                           (m.CHAIN, r.request, r.identity[::-1].hex(), "", 1 << 40,
                            self.case.placed[number].deposit.script()))

    def head(self):
        return dict(ready=True, head_hash=self.case.blocks[self.height], head_height=self.height)

    def draw(self, placed, beacon):
        """Core's draw of this report on that block: a single miner worked so far, it audits its own."""
        r = placed.deposit.report
        identity = r.identity[::-1].hex()
        lo, hi = m.interval(r.range_number)
        return dict(autonomous=True, audited=False, owner=r.owner, request_id=r.request, report_id=identity,
                    start=str(lo), end=str(hi), beacon=beacon, solo=True, bootstrap=True, ranked=[],
                    seed=m.open_audit_seed(r.chain, beacon, r.request, identity), window=RULES.draw.window(0))

    def rpc(self, method, args):
        blocks = self.case.blocks
        if method == "getblockhash":
            if args[0] > self.height:
                raise CoreRpcError(-8, "Block height out of range")
            return blocks[args[0]]
        known = {block: h for h, block in blocks.items() if h <= self.height}
        if method == "getblockheader":
            if args[0] not in known:
                raise CoreRpcError(-5, "Block not found")
            return dict(height=known[args[0]], hash=args[0], confirmations=self.height - known[args[0]] + 1)
        if method == "getblock":
            if args[0] == m.BLOCK:
                return self.case.block
            return dict(height=known[args[0]], hash=args[0], previousblockhash=blocks.get(known[args[0]] - 1, "00" * 32),
                        tx=[dict(vout=[])])
        if method == "pgnpreviewearlyaudit":
            return self.preview(args[7])
        self.assertEqual(args[1], self.head()["head_hash"], "Core draws on its own tip only")
        placed = self.case.placed[args[0]]
        if method == "getpgngoldauditdraw":
            return self.claim_draw(placed)
        self.assertEqual(method, "getpgngoldpriordraw")
        return dict(self.draw(placed, args[1]), prior=True)

    def claim_draw(self, placed):
        return dict(self.draw(placed, m.BLOCK), claim_block=m.BLOCK, window=RULES.draw.window(self.height - m.HEIGHT))

    def preview(self, receipt):
        for placed in self.case.placed.values():
            for height, beacon in self.case.blocks.items():
                if beacon in self.case.refused:
                    continue
                if beacon == m.BLOCK:
                    job = AuditJob.from_draw(RULES, placed, self.height, self.claim_draw(placed))
                elif RULES.prior_anchor_allowed(m.HEIGHT, height):
                    job = AuditJob.from_prior_draw(RULES, Placed(placed.deposit, None, None, 0, ()), height,
                                                   dict(self.draw(placed, beacon), prior=True)).placed_in(placed)
                else:
                    continue
                try:
                    job.verify(m.key, bytes.fromhex(receipt), m.verify)
                except ValueError:
                    continue
                r = placed.deposit.report
                return dict(answers_verified=True, autonomous_opening_verified=True, request_id=r.request,
                            report_id=r.identity[::-1].hex(), challenge_anchor=beacon, receipt_hex=receipt)
        raise CoreRpcError(-25, "Early audit author outside the draw")

    def page(self):
        """The ticket page this node sends: one row per finished ticket, in no block yet."""
        self.service.step()
        self.assertEqual(self.service.stats["errors"], 0)
        leases, reports = [], []
        for number, placed in sorted(self.case.placed.items()):
            r = placed.deposit.report
            key, root = f"{number + 1:064x}", r.identity[::-1].hex()
            leases.append(dict(request=key, ticket_request=r.request, miner_script=r.owner, report_root=root,
                               ticket_number=str(number + 1), state="report_submitted", source="gateway_pending",
                               report_staged=True))
            reports.append(dict(request_id=key, report_root=root, miner_script=r.owner, scientific_accepted=False,
                                source="gateway_pending"))
        head = self.head()
        view = dict(schema="PGN_WORK_VIEW_V1", kind="tickets", offset=0, limit=100, reports=reports, audits=[],
                    state=dict(genesis=m.CHAIN, height=head["head_height"], bestblockhash=head["head_hash"],
                               leases=leases, lease_offset=0, active_lease_count=len(leases)))
        PlannedWorkGateway._show_autonomous_audits(SimpleNamespace(open_audits=self.service), view)
        return view

    def placed_rows(self):
        """The same audits once a block holds the reports."""
        self.service.step()
        found = []
        for _, placed in sorted(self.case.placed.items()):
            r = placed.deposit.report
            found.append([(j["slot"], j["actor"], j["state"]) for j in self.service.autonomous.audit_jobs(
                r.request, r.owner, r.identity[::-1].hex(), []) or ()])
        return found


def states(view):
    audits = {row["request_id"]: row for row in view["audits"]}
    return [[job["state"] for job in audits.get(lease["request"], {}).get("jobs", ())]
            for lease in view["state"]["leases"]]


BLUE = [["committed"] * 2] * TICKETS


class Bench(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        m20.BlockAuditTests.setUpClass.__func__(cls)

    def setUp(self):
        self.enterContext(patch("gold_chain_rules.RULE_TABLE", ((m.CHAIN, RULES),)))
        self.enterContext(patch.object(autonomous_rounds, "LISTEN_SECONDS", 0))  # test_audit_jamais_double has it
        self.folder = self.enterContext(TemporaryDirectory(ignore_cleanup_errors=True))
        self.calls, self.events, self.refused = [], [], set()
        self.blocks = {FIRST - 1: OLDER, FIRST: m.PARENT}
        self.clock = Clock()
        self.net = Net(self.clock)

    def node(self, name, finished=True):
        node = Node().open(self, name)
        if finished:
            node.finish(*self.placed)
        return node

    def talk(self, *nodes, turns=60):
        """The relay's own exchanges, over the simulated Core transport."""
        for _ in range(turns):
            for node in nodes:
                node.relay.publish_kinds()
                node.relay.relay.step()
            self.net.deliver()
            self.clock.t += .5
        for node in nodes:
            self.assertEqual([len(p.strikes) for p in node.relay.relay._peers.values()], [0] * (len(nodes) - 1),
                             "an honest neighbour is never struck")

    def work(self, node, worker=None, rounds=20):
        worker = worker or node.miner(m.OWNER)
        for _ in range(rounds):
            node.service.step()
            tasks = worker.open_audit_round(node.head()["head_hash"])
            if not tasks:
                return
            for task in tasks:
                self.assertTrue(worker.compute(task), self.events)


class PriorAuditsShown(Bench):
    def run_the_miner(self, node):
        """Its audits before each ticket, three at most, until none is left. Every page it meets on the way."""
        worker, pages = node.miner(m.OWNER), [node.page()]
        while tasks := worker.open_audit_round(node.head()["head_hash"]):
            pages.append(node.page())
            for task in tasks:
                self.assertTrue(worker.compute(task), self.events)
            pages.append(node.page())
            self.assertLess(len(pages), 20)
        return pages

    def test_a_single_miner_and_no_block(self):
        pages = self.run_the_miner(self.node(1))
        self.assertEqual(states(pages[0]), [[]] * TICKETS, "orange until a miner takes an audit")
        self.assertEqual(sum(s.count("assigned") for s in states(pages[1])), 3, "violet, three at most")
        self.assertEqual(states(pages[-1]), BLUE, "blue, without any block")
        self.assertEqual(len(self.calls), 8 * TICKETS, "each audit is computed once")
        # Horizon's own check, compiled from its source, on each of these pages.
        for page, shown in zip(pages, probe([dict(mode="page", page=page) for page in pages]), strict=True):
            self.assertEqual(shown["error"], "")
            self.assertEqual([[job["state"] for audit in row["audits"] for job in audit["jobs"]]
                              for row in shown["rows"]], states(page))

    def test_the_issue_block_stays_the_one_that_drew_them(self):
        node = self.node(1)
        self.run_the_miner(node)
        self.blocks[m.HEIGHT] = m.vectors.beacon(69)
        node.height = m.HEIGHT
        page = node.page()
        self.assertEqual(states(page), BLUE, "a new block loses no answer")
        self.assertEqual({job["issued"] for audit in page["audits"] for job in audit["jobs"]}, {FIRST})


class SameTableOnEveryNode(Bench):
    def test_two_nodes_one_miner_no_block(self):
        self.net.link(1, 2)
        wizz, alex = self.node(1), self.node(2)
        worker, seen = wizz.miner(m.OWNER), []
        while True:
            tasks = worker.open_audit_round(wizz.page()["state"]["bestblockhash"])
            alex.page()
            self.talk(wizz, alex)
            ours, theirs = wizz.page(), alex.page()
            self.assertEqual(ours["audits"], theirs["audits"], "the same colours, auditors and dates")
            seen.append(states(theirs))
            if not tasks:
                break
            for task in tasks:
                self.assertTrue(worker.compute(task), self.events)
            self.talk(wizz, alex)
            self.assertEqual(wizz.page()["audits"], alex.page()["audits"])
        self.assertEqual(sum(s.count("assigned") for s in seen[0]), 3, "violet on the node that does not mine")
        self.assertEqual(seen[-1], BLUE)
        self.assertEqual(len(self.calls), 8 * TICKETS)
        shown, = probe([dict(mode="page", page=alex.page())])
        self.assertEqual(shown["error"], "", "Horizon accepts the page of the other node")
        # The other node's miner has nothing left to compute.
        self.work(alex)
        self.assertEqual(len(self.calls), 8 * TICKETS)

    def test_a_third_node_hears_it_through_the_second(self):
        self.net.link(1, 2), self.net.link(2, 3)
        nodes = [self.node(name) for name in (1, 2, 3)]
        self.work(nodes[0])
        for node in nodes:
            node.service.step()
        for _ in range(60):
            for node in nodes:
                node.relay.publish_kinds()
                node.relay.relay.step()
            self.net.deliver()
            self.clock.t += .5
        self.assertEqual([states(node.page()) for node in nodes], [BLUE] * 3)

    def test_a_node_that_learns_the_tickets_later_takes_their_draw(self):
        """The tip moved before the reports reached it: it drew their audits on another block."""
        self.net.link(1, 2)
        wizz, alex = self.node(1), self.node(2)
        wizz.service.step()
        self.blocks[m.HEIGHT] = m.vectors.beacon(69)
        alex.height = m.HEIGHT
        alex.service.step()
        wizz.height = m.HEIGHT
        worker = wizz.miner(m.OWNER)
        wizz.service.step()
        tasks = worker.open_audit_round(wizz.head()["head_hash"])
        self.talk(wizz, alex)
        self.assertEqual(states(wizz.page()), states(alex.page()), "violet, whatever the block of the draw")
        for task in tasks:
            self.assertTrue(worker.compute(task), self.events)
        self.work(wizz, worker)
        self.talk(wizz, alex)
        self.assertEqual(states(alex.page()), BLUE)
        self.assertEqual(wizz.page()["audits"], alex.page()["audits"])

    def test_two_draws_both_answered_become_one(self):
        wizz, alex = self.node(1), self.node(2)
        wizz.service.step()
        self.blocks[m.HEIGHT] = m.vectors.beacon(69)
        alex.height = m.HEIGHT
        self.work(wizz, rounds=1)  # 2 + 1 answers on the older block
        wizz.height = m.HEIGHT
        self.work(alex, rounds=1)  # 2 + 1 answers on the newer one
        self.net.link(1, 2)
        self.talk(wizz, alex)
        self.assertEqual(wizz.page()["audits"], alex.page()["audits"])
        self.work(alex)
        self.talk(wizz, alex)
        self.assertEqual(wizz.page()["audits"], alex.page()["audits"])
        self.assertEqual(states(alex.page()), BLUE)

    def test_the_block_then_the_receipt(self):
        """The colours stay when a block holds the reports, and the neighbour takes the receipts without a strike."""
        self.net.link(1, 2)
        wizz, alex = self.node(1), self.node(2, finished=False)  # it never saw the reports before their block
        self.work(wizz)
        self.blocks[m.HEIGHT] = m.BLOCK
        wizz.height = alex.height = m.HEIGHT
        wizz.service.step(), alex.service.step()
        self.talk(wizz, alex)
        self.assertEqual(wizz.placed_rows(), alex.placed_rows())
        self.assertEqual(wizz.placed_rows(), [[(slot, m.OWNER, "committed") for slot in (0, 1)]] * TICKETS)
        self.assertEqual(len(wizz.service.receipt_pieces), TICKETS)
        self.assertEqual(wizz.service.receipt_pieces.keys(), alex.service.receipt_pieces.keys())
        self.assertTrue(alex.service.collect(), "any miner's block can carry them")
        self.assertEqual(len(self.calls), 8 * TICKETS)

    def test_a_receipt_alone_is_accepted(self):
        wizz, alex = self.node(1), self.node(2, finished=False)
        self.work(wizz)
        self.blocks[m.HEIGHT] = m.BLOCK
        wizz.height = alex.height = m.HEIGHT
        wizz.service.step(), alex.service.step()
        self.assertEqual(len(wizz.service.receipt_pieces), TICKETS)
        for piece in wizz.service.receipt_pieces.values():
            self.assertIs(alex.relay.kinds[RECEIPT].verify(piece), True)

    def test_core_refusing_a_neighbours_draw_brings_the_node_back_to_its_own(self):
        wizz, alex = self.node(1), self.node(2, finished=False)
        self.work(wizz)
        self.blocks[m.HEIGHT] = m.BLOCK
        wizz.height = alex.height = m.HEIGHT
        alex.service.step()
        pieces = PriorAnswerKind(wizz.service.autonomous).pieces()
        kind = PriorAnswerKind(alex.service.autonomous)
        self.refused.add(m.PARENT)
        for piece in pieces:
            if kind.verify(piece) is True:
                kind.deliver(piece)
        alex.service.step()
        self.assertFalse(alex.service.receipt_pieces)
        self.assertEqual({job.draw.beacon for job, _ in alex.service.autonomous.jobs.values()}, {m.BLOCK})
        self.assertEqual(len(alex.service.autonomous.jobs), TICKETS, "every audit is offered again")
        self.assertNotIn(True, [kind.verify(piece) for piece in pieces])

    def refuse_the_neighbours_draw(self, prepare):
        """wizz answered everything on the older block; alex answered on its own draw, then took wizz's. Core says
        no to the older block once the reports are placed."""
        wizz, alex = self.node(1), self.node(2, finished=False)
        wizz.height = FIRST - 1
        self.work(wizz)
        wizz.height = FIRST
        prepare(alex)
        mine = len(self.calls)
        kind = PriorAnswerKind(alex.service.autonomous)
        for piece in PriorAnswerKind(wizz.service.autonomous).pieces():
            self.assertIs(kind.verify(piece), True)
            kind.deliver(piece)
        rounds = alex.service.autonomous
        self.assertEqual({job.draw.beacon for job, *_ in (*rounds.prior.values(), *rounds.jobs.values())}, {OLDER})
        self.refused.add(OLDER)
        alex.service.receipt_pieces.clear()
        self.blocks[m.HEIGHT] = m.BLOCK
        alex.height = m.HEIGHT
        for _ in range(3):
            alex.service.step()
        return alex, mine

    def test_after_a_refusal_the_answers_of_its_own_draw_come_back(self):
        def everything(alex):
            alex.finish(*self.placed)
            self.work(alex)

        alex, mine = self.refuse_the_neighbours_draw(everything)
        self.assertEqual(len(alex.service.receipt_pieces), TICKETS, "their receipts are made at once")
        self.assertEqual(alex.placed_rows(), [[(slot, m.OWNER, "committed") for slot in (0, 1)]] * TICKETS)
        self.work(alex)
        self.assertEqual(len(self.calls), mine, "nothing is computed again")

    def test_after_a_refusal_only_the_missing_answers_are_computed(self):
        def first_round(alex):
            alex.finish(*self.placed)
            self.work(alex, rounds=1)

        alex, mine = self.refuse_the_neighbours_draw(first_round)
        self.work(alex)
        self.assertEqual(len(self.calls) - mine, 4 * (2 * TICKETS - 3))
        self.assertEqual(len(alex.service.receipt_pieces), TICKETS)

    def test_after_a_refusal_the_answers_of_the_blocks_own_draw_come_back(self):
        """alex learnt the reports from their block: its answers are on the draw of that block."""
        wizz, alex = self.node(1), self.node(2, finished=False)
        self.work(wizz)
        self.blocks[m.HEIGHT] = m.BLOCK
        alex.height = m.HEIGHT
        self.work(alex, rounds=1)
        alex.service.receipt_pieces.clear()
        mine = len(self.calls)
        self.refused.add(m.PARENT)
        kind = PriorAnswerKind(alex.service.autonomous)
        for piece in PriorAnswerKind(wizz.service.autonomous).pieces():
            if kind.verify(piece) is True:
                kind.deliver(piece)
        self.work(alex)
        self.assertEqual({job.draw.beacon for job, _ in alex.service.autonomous.jobs.values()}, {m.BLOCK})
        self.assertEqual(len(self.calls) - mine, 4 * (2 * TICKETS - 3))
        self.assertEqual(len(alex.service.receipt_pieces), TICKETS)

    def test_a_signature_paints_only_the_audits_it_names(self):
        """Fable, 17 Dec 2026: the signed request for work named no audit, and could paint any ticket violet."""
        wizz, alex = self.node(1), self.node(2)
        wizz.service.step(), alex.service.step()
        worker = wizz.miner(m.OWNER)
        tasks = worker.open_audit_round(wizz.head()["head_hash"])
        kind, pieces = alex.relay.kinds[TAKEN], TakenKind(wizz.service.autonomous).pieces()
        self.assertEqual(len(pieces), len(tasks))
        named = {(t.job.draw.report.request, t.slot) for t in tasks}
        other = next((r, slot) for r in (p.deposit.report for p in self.placed.values()) for slot in (0, 1)
                     if (r.request, slot) not in named)
        for piece in pieces:
            for change in (lambda i: i["taken"].__setitem__(i["item"], [other[0].request, other[0].identity[::-1].hex(),
                                                                         m.PARENT, other[1]]),
                           lambda i: i["taken"][i["item"]].__setitem__(2, OLDER),
                           lambda i: i["taken"][i["item"]].__setitem__(3, 1 - i["taken"][i["item"]][3]),
                           lambda i: i["taken"].append([other[0].request, other[0].identity[::-1].hex(), m.PARENT,
                                                        other[1]]),
                           lambda i: i.__setitem__("item", len(i["taken"])),
                           lambda i: i.__setitem__("head", OLDER)):
                item = json.loads(piece)
                change(item)
                self.assertIs(kind.verify(json.dumps(item, sort_keys=True, separators=(",", ":")).encode()), False)
        self.assertEqual(states(alex.page()), [[]] * TICKETS)
        for piece in pieces:
            self.assertIs(kind.verify(piece), True)
            kind.deliver(piece)
        self.assertEqual(alex.page()["audits"], wizz.page()["audits"])
        # The piece of Beta 127, whose signature named nothing, is no longer carried; nobody is struck for it.
        self.assertIs(alex.relay.verify("audit-taken", b"{}"), STALE)

    def test_a_miner_names_only_what_its_node_gave_it(self):
        node = self.node(1)
        node.service.step()
        r = self.placed[0].deposit.report
        worker = node.miner(m.OWNER)
        worker._open_audit_exchange(node.head()["head_hash"], "answer", dict(
            request=r.request, answers={"taken": [[r.request, r.identity[::-1].hex(), m.PARENT, 0]]}))
        self.assertEqual(TakenKind(node.service.autonomous).pieces(), [])
        self.assertEqual(states(node.page()), [[]] * TICKETS)

    def test_a_node_that_cannot_tell_its_neighbours_still_gives_the_work(self):
        node = self.node(1)
        node.service.step()
        worker, exchange = node.miner(m.OWNER), LightWorkClient.exchange_open_audit

        def refused(client, head, action, body):
            if action == "answer" and "taken" in body["answers"]:
                raise WorkConnectionError("Unknown open audit answer")
            return exchange(client, head, action, body)

        worker.client.exchange_open_audit = refused.__get__(worker.client)
        self.assertEqual(len(worker.open_audit_round(node.head()["head_hash"])), 3)

    def test_answers_that_arrive_while_a_new_block_is_read(self):
        """Among many nodes a message always comes meanwhile: the block is read once, and no answer is lost."""
        wizz, alex = self.node(1), self.node(2)
        self.work(wizz)
        alex.service.step()
        kind, pieces = PriorAnswerKind(alex.service.autonomous), PriorAnswerKind(wizz.service.autonomous).pieces()
        self.blocks[m.HEIGHT] = m.BLOCK
        wizz.height = alex.height = m.HEIGHT
        keep = alex.service.autonomous.index.keep

        def meanwhile():
            keep()
            while pieces:
                piece = pieces.pop()
                self.assertIs(kind.verify(piece), True)
                kind.deliver(piece)

        with patch.object(alex.service.autonomous.index, "keep", meanwhile):
            alex.service.step()
        self.assertEqual(alex.service.autonomous.head, m.BLOCK)
        self.assertEqual(alex.placed_rows(), [[(slot, m.OWNER, "committed") for slot in (0, 1)]] * TICKETS)
        self.assertEqual(len(alex.service.receipt_pieces), TICKETS)

    def test_nothing_forged_enters(self):
        self.blocks[m.HEIGHT] = m.vectors.beacon(69)
        wizz, alex = self.node(1), self.node(2)
        self.work(wizz, rounds=1)
        alex.service.step()
        for kind, sender in ((kind(alex.service.autonomous), kind(wizz.service.autonomous))
                             for kind in (PriorAnswerKind, TakenKind)):
            for piece in sender.pieces():
                self.assertIs(kind.verify(piece), True)
                self.assertIs(kind.verify(piece.replace(m.OWNER.encode(), m.A.encode())), False, "another author")
                if kind.name == PRIOR_ANSWER:
                    item = json.loads(piece)
                    item["answer"]["slot"] = 1 - item["answer"]["slot"]
                    self.assertIs(kind.verify(json.dumps(item, sort_keys=True, separators=(",", ":")).encode()), False)
        self.assertEqual(states(alex.page()), [[]] * TICKETS)


class RestartKeepsTheAudits(Bench):
    def test_before_the_block(self):
        node = self.node(1)
        self.work(node, rounds=1)
        before = node.page()
        node.restart()
        self.assertEqual(node.page()["audits"], before["audits"])
        self.work(node)
        self.assertEqual(states(node.page()), BLUE)
        node.restart()
        self.work(node)
        self.assertEqual(len(self.calls), 8 * TICKETS, "no audit is computed twice")

    def test_two_audits_done_outlive_the_hour(self):
        """Alex, 7 Dec 2026: both audits passed, the ticket waits for its block. One audit is not enough."""
        node = self.node(1)
        node.service.step()
        self.assertEqual(node.service.autonomous.audited_reports(), frozenset())
        self.work(node)
        with closing(sqlite3.connect(node.database)) as db, db:
            db.execute("UPDATE compact_gold_deposits SET deadline=1")
        requests = {self.placed[number].deposit.report.request for number in self.placed}
        for _ in range(2):
            node.service.step()
            self.assertEqual(node.service.autonomous.audited_reports(), requests)
            self.assertEqual(states(node.page()), BLUE)
            node.restart()
            self.assertIsNone(node.service.autonomous.audited_reports(), "not read back yet")
        self.assertEqual(len(self.calls), 8 * TICKETS, "no audit is computed twice")

    def test_a_block_came_while_it_was_closed(self):
        node = self.node(1)
        self.work(node)
        self.blocks[m.HEIGHT] = m.BLOCK
        node.height = m.HEIGHT
        for _ in range(2):  # closed before the block, then again once it was read
            node.restart()
            self.assertEqual(node.placed_rows(), [[(slot, m.OWNER, "committed") for slot in (0, 1)]] * TICKETS)
            self.assertTrue(node.service.collect())
        self.work(node)
        self.assertEqual(len(self.calls), 8 * TICKETS)

    def test_a_busy_store_loses_nothing(self):
        node = self.node(1)
        self.work(node)
        with patch.object(node.service.autonomous, "_staged", return_value=None):
            self.assertEqual(states(node.page()), BLUE)
        self.assertEqual(states(node.page()), BLUE)


if __name__ == "__main__":
    unittest.main()


class AnswerSentAfterTheBlock(Bench):
    def test_an_answer_held_through_a_block_is_kept(self):
        """Alex, 17 Dec: violet for the whole ticket. The answer leaves when the miner's ticket ends, often
        after the block that placed the report: the node keeps it under the report's place (Fable's reserve)."""
        node = self.node(1)
        worker = node.miner(m.OWNER)
        node.service.step()
        tasks = worker.open_audit_round(node.head()["head_hash"])
        self.assertEqual(len(tasks), 3)
        held = []
        for task in tasks:
            self.assertTrue(worker.compute(task, submit=held.append), self.events)
        self.blocks[m.HEIGHT] = m.BLOCK
        node.height = m.HEIGHT
        node.service.step()
        with patch("autonomous_rounds.ANSWER_ATTEMPTS", 1):
            self.assertEqual([send() for send in held], [True] * 3, self.events)
        answered = sum(row.count((slot, m.OWNER, "committed")) for row in node.placed_rows() for slot in (0, 1))
        self.assertEqual(answered, 3)
