"""What became of each Gold of this PC: found, sent, accepted or refused and why (Alex, 24 Dec 2026)."""
import json
from pathlib import Path
import sys
import tempfile
from types import SimpleNamespace
import unittest
from unittest.mock import MagicMock, Mock, patch

ROOT = Path(__file__).resolve().parents[1]
for path in ("src/engine/gold", "src/engine/runtime_host",
             "src/engine/cpu_auditor/shared_service", "src/protocol", "tests"):
    sys.path.insert(0, str(ROOT / path))

from gold_publication import GoldJournal
from light_ticket_cycle import LightTicketCycle
from light_work_client import WorkConnectionError, WorkHeadChanged, WorkServiceUnavailable
import planned_gold_settlement as gold
from report_commitment import canonical_bytes, seal_report
import test_incident_20261207_AQ1 as native


def refused_folder():
    path = MagicMock()
    path.is_file.return_value = False
    path.open.side_effect = PermissionError(13, "Access is denied")
    return path


def full_disk():
    path = MagicMock()
    path.is_file.return_value = False
    path.open.return_value.__enter__.return_value.write.side_effect = OSError(28, "No space left on device")
    path.open.return_value.__exit__.return_value = False
    return path


def lines(folder):
    path = Path(folder) / GoldJournal.FILE
    return [json.loads(line) for line in path.read_text("ascii").splitlines()] if path.is_file() else []


class MinerJournal(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.root = Path(temporary.name)
        fixtures = ROOT / "tests/fixtures/network"
        self.work = json.loads((fixtures / "issued-work.json").read_bytes())
        self.signed = seal_report(json.loads((fixtures / "computed-report.json").read_bytes()), self.work, nonce="11" * 32)

        self.pending = self.root / "gold-pending-publication.json"
        folder = self.root / "tickets" / self.work["ticket"]
        folder.mkdir(parents=True)
        (folder / "network-report.json").write_bytes(canonical_bytes(self.signed))
        self.intent = dict(genesis=self.work["genesis"], actor="owner", parent="aa" * 32,
                           request_id=self.work["request_id"], ticket=self.work["ticket"],
                           report_root=self.signed["report_root"], commitment="bb" * 32, proof="cc" * 40, height=42,
                           sealed_report=self.signed)
        self.submit = Mock()
        self.cycle = self.restarted()

    def restarted(self):
        client = SimpleNamespace(genesis=self.work["genesis"], submit_planned_gold=self.submit,
                                 status=Mock(side_effect=WorkServiceUnavailable("starting")))
        return LightTicketCycle(client, actor="owner", actor_script="owner", sign=None, state=self.root)

    def recover(self):
        self.pending.write_bytes(canonical_bytes(self.intent))
        return self.cycle._recover_genesis_publication(self.pending)

    def events(self):
        return [line["event"] for line in lines(self.root)]

    def test_a_gold_is_followed_to_its_block_and_each_step_is_written_once(self):
        outage = WorkConnectionError("The connection timed out")
        self.cycle._ready_head = lambda: self.intent["parent"]
        self.submit.side_effect = [outage, outage, outage, {"accepted": True, "block": "dd" * 32}]
        for _ in range(3):  # the miner tries again every second
            with self.assertRaises(WorkConnectionError):
                self.recover()
        self.recover()
        self.assertEqual(self.events(), ["sent", "no_answer", "accepted"])
        sent, silent, accepted = lines(self.root)
        self.assertEqual((sent["by"], sent["request"], sent["ticket"]), ("miner", self.work["request_id"], self.work["ticket"]))
        self.assertEqual(silent["reason"], "The connection timed out")
        self.assertEqual((accepted["block"], accepted["height"]), ("dd" * 32, 42))
        best = max(self.signed["body"]["computed"]["best"], key=lambda row: int(row["gap"]))
        self.assertGreater(accepted["merit"], 0)
        text = (self.root / GoldJournal.FILE).read_text("ascii")
        self.assertNotIn(str(best["lower_prime"]), text)  # its place is the miner's until the block is out
        self.assertNotIn(self.intent["proof"], text)

    def test_a_refusal_and_a_moved_chain_are_written(self):
        self.submit.side_effect = WorkConnectionError("Work service returned HTTP 400").at(
            ("127.0.0.1", 1, "00"), "/v1/planned-gold-submit", 400)
        self.cycle._ready_head = lambda: "ee" * 32  # another block took the parent
        self.assertIsNone(self.recover())
        self.assertEqual(self.events(), ["sent", "refused", "not_sent"])
        self.assertIn("HTTP 400", lines(self.root)[1]["reason"])

    def test_a_gold_found_is_written_before_anything_can_fail_and_once_across_restarts(self):
        best = self.signed["body"]["computed"]["best"][:1]  # the gap of this fixture is below its target
        for _ in range(2):
            self.cycle = self.restarted()
            self.cycle._ready_head = self.cycle.client.status
            with patch.object(LightTicketCycle, "_legacy_gold_candidates", return_value=best), \
                    self.assertRaises(WorkServiceUnavailable):
                self.cycle.publish_compact("00" * 32, 1, self.work, self.signed["report_root"], builder=None)
        found, = lines(self.root)
        self.assertEqual((found["event"], found["gap"]), ("found", int(best[0]["gap"])))

    def test_a_journal_that_cannot_be_written_never_stops_a_gold(self):
        (self.root / GoldJournal.FILE).mkdir()
        self.submit.return_value = {"accepted": True}
        self.assertEqual(self.recover(), {"accepted": True})


    def test_the_journal_fails_just_after_the_gold_is_accepted(self):
        receipt = {"accepted": True, "block": "dd" * 32, "height": 42}
        for broken in (refused_folder, full_disk):
            with self.subTest(broken.__name__):
                self.cycle = self.restarted()
                path = broken()
                def accept(*_, **__):
                    self.cycle._gold_journal.path = path  # "sent" was written, "accepted" cannot be
                    return dict(receipt)
                self.submit.side_effect = accept
                self.assertEqual(self.recover(), receipt)
                path.open.assert_called_once()
                self.assertFalse(self.pending.exists())  # the Gold is settled: it is not sent again
                kept = self.root / "tickets" / self.work["ticket"] / "gold-network-acceptance.json"
                self.assertEqual(json.loads(kept.read_bytes()), receipt)
        self.assertEqual(self.events(), ["sent"])


class NodeJournal(unittest.TestCase):
    """The real settlement of a node, with the in-memory Core of the AQ1 incident."""
    def setUp(self):
        self.node = native.AutomaticPayment("test_first_publisher_then_both_restart")
        self.node.enterContext = self.enterContext
        self.node.setUp()
        self.node.ready = True
        self.node.boot()
        self.actor = native.ACTORS[0]
        self.settlement = self.node.nodes[self.actor].gold_settlement
        self.folder = self.node.root / "0"

    def test_accepted_then_refused_with_the_word_of_core(self):
        body = self.node.payload(self.actor, 96)
        receipt = self.settlement.submit(body)
        self.settlement.submit(body)
        line, = lines(self.folder)
        self.assertEqual((line["by"], line["event"], line["request"], line["height"], line["block"]),
                         ("node", "accepted", body["request_id"], 96, receipt["block"]))
        core = self.node.rpc
        self.node.rpc = lambda actor, method, args: (
            "bad-gold " + "ab" * 64 if method == "submitblock" else core(actor, method, args))
        refused = self.node.payload(self.actor, 97)
        for _ in range(3):
            with self.assertRaisesRegex(gold.InvalidScope, "Core refused the signed Gold candidate"):
                self.settlement.submit(refused)
        _, line = lines(self.folder)
        self.assertEqual((line["event"], line["reason"]),
                         ("refused", "Core refused the signed Gold candidate: bad-gold abababab..."))
        self.assertNotIn(refused["proof"], (self.folder / GoldJournal.FILE).read_text("ascii"))

    def test_a_core_without_an_answer_did_not_refuse(self):
        core = self.node.rpc
        self.node.rpc = lambda actor, method, args: None if method == "submitblock" else core(actor, method, args)
        with self.assertRaises(gold.CoreObservationError):
            self.settlement.submit(self.node.payload(self.actor, 96))
        line, = lines(self.folder)
        self.assertEqual((line["event"], line["reason"]), ("not_confirmed", "Gold inclusion is still unconfirmed"))

    def test_the_journal_fails_just_after_the_block_is_accepted(self):
        for height, broken in ((96, refused_folder), (97, full_disk)):
            with self.subTest(broken.__name__):
                body = self.node.payload(self.actor, height)
                journal = self.settlement._gold_journal = GoldJournal(self.folder, "node")
                journal.path = broken()
                receipt = self.settlement.submit(body)
                journal.path.open.assert_called_once()
                self.assertEqual((receipt["accepted"], receipt["height"], receipt["request_id"]),
                                 (True, height, body["request_id"]))
                self.assertEqual(receipt["block"], self.node.blocks[height])
                self.assertEqual(self.settlement.submit(body), receipt)  # asked again: the same receipt
        self.assertEqual(len(self.node.submissions), 2)

    def test_what_this_node_never_prepared_is_not_written(self):
        body = dict(self.node.payload(self.actor, 96), request_id="ff" * 32)
        with self.assertRaises(ValueError):
            self.settlement.submit(body)
        self.assertEqual(lines(self.folder), [])


class JournalFile(unittest.TestCase):
    def test_size_is_bounded_and_the_last_lines_are_kept(self):
        with tempfile.TemporaryDirectory() as folder:
            journal = GoldJournal(folder, "miner")
            journal.MAX_BYTES = 4000
            for number in range(300):
                journal.note("sent", f"{number:064x}", gap=number)
            files = sorted(Path(folder).iterdir())
            self.assertEqual([path.name for path in files], sorted((GoldJournal.FILE, GoldJournal.PREVIOUS)))
            self.assertTrue(all(path.stat().st_size <= 4000 for path in files))
            self.assertEqual(lines(folder)[-1]["gap"], 299)

    def test_a_reason_is_one_short_line_without_a_user_name(self):
        error = OSError("C:\\Users\\Somebody\\PGN\\x is\nlocked " + "1234567890" * 8 + "é " + "z " * 300)
        text = GoldJournal.reason(error)
        self.assertTrue(text.startswith("C:\\Users\\~\\PGN\\x is locked 12345678..."), text)
        self.assertLessEqual(len(text), 200)


if __name__ == "__main__":
    unittest.main()
