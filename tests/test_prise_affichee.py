"""Violet = an audit a miner took and still owes. It turns orange again when the miner stops, the neighbours learn who
took it over, a restart neither ends nor prolongs the two minutes, and a Core that does not answer erases nothing.
From the cases of Astra's review of 93ef19f0 (17 Dec 2026)."""
from pathlib import Path
from types import SimpleNamespace
from unittest.mock import patch
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parent))
import test_incident_17dec_unsigned_offer as offered
import autonomous_rounds as ar

m, shown = offered.m, offered.other.shown


class TakeShown(shown.Bench):
    node, violet = offered.BackgroundOffer.node, offered.BackgroundOffer.shown

    def setUp(self):
        super().setUp()
        self.enterContext(patch("gold_chain_rules.RULE_TABLE", ((m.CHAIN, offered.other.RULES),)))
        self.enterContext(patch.object(shown, "RULES", offered.other.RULES))
        self.enterContext(patch.object(ar, "ANSWER_RETRY_SECONDS", 0))
        self.enterContext(patch.object(ar, "HEAD_WAIT_SECONDS", 0))

    def at(self, seconds):
        start, wall = self.start
        return patch.object(ar, "time", SimpleNamespace(time=lambda: wall + seconds, sleep=ar.time.sleep,
                                                        monotonic=lambda: start + seconds))

    def names(self, node):
        return [actor for actor, _ in self.violet(node)]

    def include(self, *nodes):
        self.blocks[m.HEIGHT] = m.BLOCK
        for node in nodes:
            node.height = m.HEIGHT

    def turnover(self, in_block):
        """A stopped after its take; B takes over on the other node. Old copies of A's take change nothing."""
        self.net.link(1, 2)
        left, right = [self.node(i, finished=not in_block) for i in (1, 2)]
        if in_block:
            self.include(left, right)
        for node in (left, right):
            node.service.step()
        self.start, tip = (ar.time.monotonic(), ar.time.time()), left.head()["head_hash"]
        with self.at(0):
            self.assertEqual(len(left.miner(m.A).open_audit_round(tip)), 3)
            old = ar.TakenKind(left.service.autonomous).pieces()
            self.assertEqual(len(old), 3)
            self.talk(left, right)
            self.assertEqual([self.names(n) for n in (left, right)], [[m.A] * 3] * 2)
        with self.at(ar.TAKE_HOLD_SECONDS + 1):
            self.assertEqual([self.names(n) for n in (left, right)], [[], []])
            self.assertEqual(ar.TakenKind(left.service.autonomous).pieces(), [])  # never announced again
            self.assertEqual(len(right.miner(m.B).open_audit_round(tip)), 3)
            self.talk(right, left)
            for node in (left, right):
                for piece in old:
                    node.relay.on_piece(None, ar.TAKEN, piece)
                self.assertEqual(self.names(node), [m.B] * 3)
        with self.at(2 * ar.TAKE_HOLD_SECONDS + 2):
            self.assertEqual([self.names(n) for n in (left, right)], [[], []])

    def test_turnover_before_inclusion(self):
        self.turnover(False)

    def test_turnover_after_inclusion(self):
        self.turnover(True)

    def test_restart_keeps_the_two_minutes(self):
        node = self.node(1)
        node.service.step()
        self.start, tip = (ar.time.monotonic(), ar.time.time()), node.head()["head_hash"]
        with self.at(0):
            mine = {(t.job.draw.report.request, t.slot) for t in node.miner(m.A).open_audit_round(tip)}
            node.service.step()

        def free():
            return {(o["draw"]["request_id"], slot) for o in node.service.autonomous.offers(m.B, tip)
                    for slot in o["slots"]} & mine
        for seconds, names in ((50, [m.A] * 3), (100, [m.A] * 3), (ar.TAKE_HOLD_SECONDS + 2, [])):
            with self.at(seconds):
                node.restart()
                node.service.step()
                self.assertEqual(self.names(node), names)
                self.assertEqual(bool(free()), not names)

    def test_a_state_saved_by_beta_130_is_read(self):
        import json
        import sqlite3
        node = self.node(1)
        node.service.step()
        worker = node.miner(m.A)
        for task in worker.open_audit_round(node.head()["head_hash"]):
            self.assertTrue(worker.compute(task), self.events)
        node.service.step()
        with sqlite3.connect(node.service.autonomous.store) as db:
            for request, state in db.execute("SELECT request,state FROM prior_audits").fetchall():
                state = json.loads(state)
                del state["holds"]
                db.execute("UPDATE prior_audits SET state=? WHERE request=?", (json.dumps(state), request))
        db.close()
        answered = sum(map(len, node.service.autonomous.answers.values()))
        self.assertEqual(answered, 3)
        node.restart()
        node.service.step()
        self.assertEqual(sum(map(len, node.service.autonomous.answers.values())), answered)

    def holds_as(self, node, change):
        import json
        import sqlite3
        with sqlite3.connect(node.service.autonomous.store) as db:
            for request, state in db.execute("SELECT request,state FROM prior_audits").fetchall():
                state = json.loads(state)
                change(state)
                db.execute("UPDATE prior_audits SET state=? WHERE request=?", (json.dumps(state), request))
        db.close()

    def one_answered(self):
        node = self.node(1)
        node.service.step()
        worker = node.miner(m.A)
        tasks = worker.open_audit_round(node.head()["head_hash"])
        self.assertTrue(worker.compute(tasks[0]), self.events)
        node.service.step()
        return node

    def test_takes_saved_by_762d54a6_are_read(self):
        """Three fields per take then: [slot, miner, end]. The whole report used to be dropped, its answers too."""
        node = self.one_answered()
        self.holds_as(node, lambda state: state.update(holds=[hold[:3] for hold in state["holds"]]))
        node.restart()
        node.service.step()
        self.assertEqual(sum(map(len, node.service.autonomous.answers.values())), 1)
        self.assertEqual(self.names(node), [m.A] * 2)

    def test_takes_saved_here_are_read_by_66007aa1(self):
        """Its loop: `for slot, actor, end, signature in saved`, nothing else of a take."""
        node, read = self.one_answered(), []
        self.holds_as(node, lambda state: read.extend(
            (slot, actor, end, signature) for slot, actor, end, signature in state["holds"]))
        self.assertTrue(read)
        self.assertTrue(all(type(signature) is str for *_, signature in read))


class SilentCore(shown.Bench):
    """One getblockhash without an answer used to erase both answers of a report: audited again for nothing."""
    def interrupted(self, in_block):
        node = self.node(1)
        self.work(node)
        before, rpc, missed = list(self.calls), node.rpc, []
        self.blocks[m.HEIGHT] = m.BLOCK if in_block else m.vectors.beacon(69)
        node.height = m.HEIGHT
        if not in_block:
            node.service.step()
        drawn = not in_block

        def call(method, args):
            nonlocal drawn
            drawn |= method == "getpgngoldauditdraw"
            if drawn and method == "getblockhash" and args[0] == shown.FIRST and not missed:
                missed.append(args[0])
                raise shown.CoreRpcError(-28, "Core warming up")
            return rpc(method, args)
        with patch.object(node.gateway.rpc, "call", call):
            node.service.step()
        self.assertEqual(missed, [shown.FIRST])
        self.work(node)
        self.assertEqual(self.calls, before)

    def test_before_inclusion(self):
        self.interrupted(False)

    def test_at_inclusion(self):
        self.interrupted(True)


if __name__ == "__main__":
    unittest.main()
