"""GP. A temporary proof failure must not hand a Gold to another miner's ordinary batch."""
import gzip
import json
from pathlib import Path
from subprocess import TimeoutExpired
import sys
import tempfile
from types import SimpleNamespace
import unittest
from unittest.mock import Mock, patch

ROOT = Path(__file__).resolve().parents[1]
for folder in ("src/engine/gold", "src/engine/runtime_host", "src/engine/cpu_auditor/shared_service", "src/protocol"):
    sys.path.insert(0, str(ROOT / folder))

import gold_publication
import horizon_gold_candidates as candidates
import horizon_scientific_gaps as gaps
import light_ticket_cycle as cycle
from light_work_client import WorkConnectionError, WorkServiceUnavailable
from report_commitment import canonical_bytes, seal_report


class GoldBeforeStage(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.root = Path(temporary.name)
        fixtures = ROOT / "tests" / "fixtures" / "network"
        work = json.loads((fixtures / "issued-work.json").read_bytes())
        self.work = dict(work, range=2, target_numerator="26", target_denominator="1")
        self.computed = json.loads((fixtures / "computed-report.json").read_bytes())
        self.sealed = seal_report(self.computed, self.work, nonce="11" * 32)
        self.folder = self.root / "tickets" / work["ticket"]
        self.folder.mkdir(parents=True)
        self.source = self.folder / "network-report.json"
        self.source.write_bytes(canonical_bytes(self.sealed))
        self.journal = self.root / "gold-followups" / (work["request_id"] + ".json")
        self.parent = "aa" * 32
        self.client = SimpleNamespace(
            genesis=work["genesis"], gold_followup_head=self.parent,
            status=Mock(return_value=dict(ready=True, head_hash=self.parent)),
            stage_compact_report=Mock(return_value=dict(report_staged=True)),
            planned_gold_batch=Mock(return_value=dict(commitment="dd" * 32, position=0, path=[])),
            planned_gold_work=Mock(return_value=dict(work=dict(height=1, target_numerator="26", target_denominator="1", report_root="33" * 32))),
            submit_planned_gold=Mock(return_value=dict(accepted=True, request_id=work["request_id"])))
        self.miner = cycle.LightTicketCycle(self.client, actor="miner", actor_script=work["miner_script"],
                                            sign=lambda challenge: "AQ==", state=self.root)
        self.best = self.computed["body"]["best"][0]
        self.evidence = dict(lower_prime=self.best["lower_prime"], details_root="33" * 32, verified=True)
        self.builder = Mock()
        self.sign = Mock(wraps=gold_publication.sign_publication)
        for name, value in (("build", self.builder), ("verified_challenge", Mock(return_value="challenge")),
                            ("assemble", Mock(return_value="00"))):
            context = patch.object(gold_publication, name, value)
            context.start()
            self.addCleanup(context.stop)
        for name, value in (("build", self.builder), ("sign_publication", self.sign),
                            ("scientific_commitment", Mock(return_value="33" * 32))):
            context = patch.object(cycle, name, value)
            context.start()
            self.addCleanup(context.stop)

    def catalogue(self):
        (self.folder / "report.json").write_bytes(canonical_bytes(dict(self.computed, complete_gap_source={})))
        self.candidate = dict(lower_prime=self.best["lower_prime"], gap=str(self.best["gap"]))
        self.membership = dict(root="44" * 32, count=2, index=0, siblings=["66" * 32])
        # Feed the same scripted candidate sequence to both selector interfaces.
        self.select = Mock(side_effect=lambda *a, start=0: (self.candidate, self.membership)
                           if not start else (None, None))

        def rows(*args):
            start = 0
            while True:
                row, path = self.select(*args, start=start)
                if row is None:
                    return
                yield row, path
                start = path["index"] + 1
                if start == path["count"]:
                    return

        for name, value in (("first_qualified_gold", self.select), ("qualified_gold_frontier", rows)):
            context = patch.object(cycle, name, value, create=True)
            context.start()
            self.addCleanup(context.stop)
        self.client.planned_gold_work.return_value["work"]["report_root"] = cycle.combined_scientific_root(
            "33" * 32, self.membership["root"])

    def publish(self):
        return self.miner.publish_compact(self.client.genesis, 2, self.work, self.sealed["report_root"], builder="native")

    def retry(self, error):
        self.builder.side_effect = [error, self.evidence]
        with self.assertRaises(WorkServiceUnavailable):
            self.publish()
        self.client.stage_compact_report.assert_not_called()
        self.client.submit_planned_gold.assert_not_called()
        self.assertEqual(self.source.read_bytes(), canonical_bytes(self.sealed))
        self.assertTrue(self.publish()["accepted"])
        first, second = self.builder.call_args_list
        self.assertEqual(first, second)
        self.assertEqual(self.sign.call_args.kwargs["evidence"], self.evidence)
        self.client.stage_compact_report.assert_called_once()
        self.client.submit_planned_gold.assert_called_once()

    def test_legacy_retries_without_ordinary_stage(self):
        self.retry(RuntimeError("busy"))

    def test_catalogue_retries_before_stage(self):
        self.catalogue()
        self.retry(TimeoutExpired(["native"], 40))
        self.assertEqual(self.builder.call_args.args[2]["best"], [self.best])
        self.assertEqual(self.sign.call_args.kwargs["gold_candidate"], self.candidate)

    def test_catalogue_admission_reselects_and_discards_the_first_certificate(self):
        self.catalogue()
        other = dict(lower_prime=str(int(self.best["lower_prime"]) + 3000), gap="1500")
        self.builder.side_effect = lambda builder, work, computed, lower: dict(self.evidence, lower_prime=lower)
        self.select.side_effect = [(self.candidate, self.membership), (other, dict(self.membership, index=1))]
        self.client.planned_gold_work.return_value["work"]["target_numerator"] = "27"
        self.assertTrue(self.publish()["accepted"])
        self.assertEqual(self.builder.call_count, 2)
        self.assertEqual(self.sign.call_args.kwargs["gold_candidate"], other)
        self.assertEqual(self.sign.call_args.kwargs["evidence"]["lower_prime"], other["lower_prime"])

    def archive(self):
        # A real, verified gzip catalogue built from the network fixture. The
        # complete selector, path builder and exact threshold run unmodified.
        body = self.computed["body"]
        config = {k: body[k] for k in ("ticket_id", "start", "end")}
        config["threshold_policy"] = dict(sha256=body["policy_sha256"], policy_id="POINTWISE_RETAINED_MERIT_20_5")
        header = gaps.header(config)
        ordered = sorted(body["best"], key=lambda row: int(row["lower_prime"]))
        rows = [[r["lower_prime"], r["upper_prime"], r["gap"], i, 0, 1, 1, 1]
                for i, r in enumerate(ordered)]
        path = self.folder / gaps.NAME
        with gzip.open(path, "wb") as stream:
            for row in [header, *rows, dict(records=len(rows))]:
                stream.write(gaps.canonical(row) + b"\n")
        archive = dict(schema=gaps.SCHEMA, path=gaps.NAME, records=len(rows),
                       configuration_sha256=header["configuration_sha256"],
                       sha256=gaps.digest(path), bytes=path.stat().st_size)
        report = dict(self.computed, complete_gap_source=dict(configuration=config, archive=archive))
        (self.folder / "report.json").write_bytes(canonical_bytes(report))
        return report

    def test_replacement_failure_retries_before_any_stage_with_verified_archive(self):
        self.work.update(target_numerator="25")
        self.sealed = seal_report(self.computed, self.work, nonce="11" * 32)
        self.source.write_bytes(canonical_bytes(self.sealed))
        report = self.archive()
        first, _ = candidates.first_qualified_gold(self.folder, report, dict(numerator="25", denominator="1"))
        second, path = candidates.first_qualified_gold(self.folder, report, dict(numerator="26", denominator="1"))
        self.assertEqual((first["gap"], second["gap"]), ("1176", "1220"))
        contract = self.client.planned_gold_work.return_value["work"]
        contract["report_root"] = cycle.combined_scientific_root("33" * 32, path["root"])
        proof1 = dict(self.evidence, lower_prime=first["lower_prime"])
        self.builder.side_effect = [proof1, RuntimeError("replacement busy"), proof1, self.evidence]
        try:
            self.publish()
        except WorkServiceUnavailable:
            retry = True
        else:
            retry = False
        self.assertEqual([call.args[-1] for call in self.builder.call_args_list],
                         [first["lower_prime"], second["lower_prime"]])
        self.client.stage_compact_report.assert_not_called()
        self.assertTrue(retry)
        self.client.planned_gold_work.assert_not_called()
        self.client.submit_planned_gold.assert_not_called()
        self.assertEqual(self.source.read_bytes(), canonical_bytes(self.sealed))
        journal = self.journal.read_bytes()
        self.assertTrue(self.publish()["accepted"])
        self.assertEqual(self.journal.read_bytes(), journal)
        self.assertEqual(self.builder.call_count, 4)
        self.client.stage_compact_report.assert_called_once()
        self.client.submit_planned_gold.assert_called_once()
        self.assertEqual(self.sign.call_args.kwargs["gold_candidate"], second)
        self.assertEqual(self.sign.call_args.kwargs["evidence"], self.evidence)
        self.assertEqual(self.sign.call_args.kwargs["membership"], dict(path, legacy_root="33" * 32))

    def test_frontier_matches_first_qualified_for_raised_fractional_targets(self):
        self.work.update(target_numerator="21")
        self.sealed = seal_report(self.computed, self.work, nonce="11" * 32)
        self.source.write_bytes(canonical_bytes(self.sealed))
        report = self.archive()
        issued = dict(numerator="21", denominator="1")
        _, tree = candidates.first_qualified_gold(self.folder, report, issued)
        root = cycle.combined_scientific_root("33" * 32, tree["root"])
        covered = list(candidates.iter_gold_candidates(self.folder, report, issued))
        records = []
        for row in covered:
            if not records or row["gap"] > records[-1]["gap"]:
                records.append(row)
        self.assertLess(len(records), len(covered))
        self.builder.side_effect = lambda builder, work, computed, lower: dict(self.evidence, lower_prime=lower)
        for numerator in (210, 221, 229, 230, 235, 248, 250, 254, 260, 263, 264, 275, 640):
            target = dict(numerator=str(numerator), denominator="10")
            expected, path = candidates.first_qualified_gold(self.folder, report, target)
            self.client.planned_gold_work.return_value["work"].update(
                target_numerator=str(numerator), target_denominator="10", report_root=root)
            self.builder.reset_mock()
            self.sign.reset_mock()
            self.client.submit_planned_gold.reset_mock()
            result = self.publish()
            self.assertEqual([call.args[-1] for call in self.builder.call_args_list],
                             [row["lower_prime"] for row in records])
            if expected is None:
                self.assertTrue(result["report_staged"])
                self.sign.assert_not_called()
                self.client.submit_planned_gold.assert_not_called()
            else:
                self.assertTrue(result["accepted"])
                self.client.submit_planned_gold.assert_called_once()
                self.assertEqual(self.sign.call_args.kwargs["gold_candidate"], expected)
                self.assertEqual(self.sign.call_args.kwargs["evidence"]["lower_prime"], expected["lower_prime"])
                self.assertEqual(self.sign.call_args.kwargs["membership"], dict(path, legacy_root="33" * 32))

    def test_second_target_increase_keeps_the_earliest_eligible_pair(self):
        self.work.update(target_numerator="24")
        self.sealed = seal_report(self.computed, self.work, nonce="11" * 32)
        self.source.write_bytes(canonical_bytes(self.sealed))
        report = self.archive()
        _, tree = candidates.first_qualified_gold(self.folder, report, dict(numerator="24", denominator="1"))
        root = cycle.combined_scientific_root("33" * 32, tree["root"])
        self.builder.side_effect = lambda builder, work, computed, lower: dict(self.evidence, lower_prime=lower)
        self.client.planned_gold_work.side_effect = [
            dict(work=dict(height=1, target_numerator=str(n), target_denominator="1", report_root=root))
            for n in (25, 26, 26)]
        self.assertTrue(self.publish()["accepted"])
        self.assertEqual([call.kwargs["gold_candidate"]["gap"] for call in self.client.planned_gold_work.call_args_list],
                         ["1140", "1176", "1220"])
        self.assertEqual(self.sign.call_args.kwargs["evidence"]["lower_prime"], self.best["lower_prime"])
        self.client.stage_compact_report.assert_called_once()
        self.client.submit_planned_gold.assert_called_once()

    def test_last_attempt_can_still_publish_the_first_prepared_gold(self):
        self.work.update(target_numerator="25")
        self.sealed = seal_report(self.computed, self.work, nonce="11" * 32)
        self.source.write_bytes(canonical_bytes(self.sealed))
        report = self.archive()
        first, tree = candidates.first_qualified_gold(self.folder, report, dict(numerator="25", denominator="1"))
        self.client.planned_gold_work.return_value["work"].update(
            target_numerator="25", report_root=cycle.combined_scientific_root("33" * 32, tree["root"]))
        self.builder.side_effect = [dict(self.evidence, lower_prime=first["lower_prime"]), RuntimeError("busy")]
        self.miner._hour_ends.value = cycle.monotonic() + 0.1
        self.miner._hour_ends.next_wait = 1.0
        self.assertTrue(self.publish()["accepted"])
        self.assertEqual(self.builder.call_count, 2)
        self.assertEqual(self.sign.call_args.kwargs["gold_candidate"], first)
        self.client.stage_compact_report.assert_called_once()
        self.client.submit_planned_gold.assert_called_once()

    def test_last_attempt_preserves_one_legacy_intent_and_the_ticket_audit(self):
        self.builder.side_effect = RuntimeError("native budget exhausted")
        self.miner._hour_ends.value = cycle.monotonic() + 0.1
        self.miner._hour_ends.next_wait = 1.0
        self.assertEqual(len(self.miner._legacy_gold_candidates(self.sealed["body"])), 1)
        receipt = self.publish()
        self.assertTrue(receipt["report_staged"])
        self.assertEqual(receipt["gold_proof_error"], "native budget exhausted")
        self.assertEqual(json.loads(self.journal.read_bytes())["sealed"], self.sealed)
        self.client.submit_planned_gold.assert_not_called()

    def test_last_attempt_preserves_catalogue_and_the_ticket_audit(self):
        self.catalogue()
        self.builder.side_effect = OSError("native helper unavailable")
        self.miner._hour_ends.value = cycle.monotonic() + 0.1
        self.miner._hour_ends.next_wait = 1.0
        self.assertTrue(self.publish()["gold_proof_needs_attention"])
        self.client.stage_compact_report.assert_called_once()
        self.assertEqual(json.loads(self.journal.read_bytes())["membership_root"], self.membership["root"])
        self.client.submit_planned_gold.assert_not_called()

    def test_catalogue_commitment_failure_before_journal_retains_original(self):
        self.catalogue()
        cycle.scientific_commitment.side_effect = [RuntimeError("busy"), "33" * 32]
        self.builder.return_value = self.evidence
        with self.assertRaises(WorkServiceUnavailable):
            self.publish()
        self.assertFalse(self.journal.exists())
        self.assertEqual(self.source.read_bytes(), canonical_bytes(self.sealed))
        self.client.stage_compact_report.assert_not_called()
        self.assertTrue(self.publish()["accepted"])
        self.assertEqual(json.loads(self.journal.read_bytes())["sealed"], self.sealed)

    def test_queue_retries_the_same_seal_before_advancing_cursor(self):
        self.builder.side_effect = [RuntimeError("temporarily busy"), self.evidence]
        self.client.observe_planned_work = Mock(return_value=(self.parent, dict(self.work, ticket_hour_left=300)))
        self.miner.compute_planned = Mock(return_value=(self.work, self.sealed["report_root"]))
        self.miner.on_publication_wait = Mock()
        self.miner.stream_planned(self.client.genesis, 2, None, lambda: False, follow_gold_plan=True,
                                  round_limit=3, publish_report=lambda *a, **k: self.miner.publish_compact(
                                      *a, builder="native", **k))
        self.client.submit_planned_gold.assert_called_once()
        self.client.stage_compact_report.assert_called_once()
        self.miner.compute_planned.assert_called_once()
        self.assertEqual(self.builder.call_count, 2)
        self.assertIn("temporarily busy", self.miner.on_publication_wait.call_args.args[0])
        self.assertEqual(json.loads((self.root / "planned-work-cursor.json").read_bytes())["round"], 3)

    def test_a_failed_followup_does_not_starve_the_next_ticket(self):
        later = dict(self.work, request_id="ee" * 32)
        for work in (self.work, later):
            sealed = seal_report(self.computed, work, nonce="11" * 32)
            self.miner._retain_gold_followups(work, sealed, dict(numerator="26", denominator="1"),
                                              "33" * 32, "33" * 32, None, None)
        self.builder.side_effect = [RuntimeError("busy"), self.evidence]
        self.client.settled_compact_report = Mock(return_value=dict(details_root="33" * 32))
        self.miner.publish_audited_gold_followup("native")
        self.assertEqual(self.client.submit_planned_gold.call_args.args[1], later["request_id"])

    def raised(self, blocks, *answers, one_payment=True, settled=None):
        """A Gold found at 26, its ticket audited, the target now 35. Returns the rosettes sent, one look per block."""
        self.miner._retain_gold_followups(self.work, self.sealed, dict(numerator="26", denominator="1"),
                                          "33" * 32, "33" * 32, None, None)
        self.builder.return_value = dict(self.evidence, network_accepted=False, segment_index=0, record_index=0, siblings=[],
                                         segment_bytes="01", scientific_bytes="02")
        self.client.settled_compact_report = settled or Mock(return_value=dict(details_root="33" * 32))
        work = self.client.planned_gold_work.return_value["work"]
        work["target_numerator"] = "35"
        if one_payment:
            work["one_payment_per_gap"] = True
        self.client.stage_rosette_claims = Mock(side_effect=answers or None)
        for number in range(blocks):
            head = f"{number + 1:064x}"
            self.client.gold_followup_head = head
            self.client.status.return_value = dict(ready=True, head_hash=head)
            self.miner.publish_audited_gold_followup("native")
        self.client.submit_planned_gold.assert_not_called()
        return self.client.stage_rosette_claims.call_args_list

    def test_a_gold_below_the_raised_target_is_offered_once_as_a_rosette(self):
        sent, = self.raised(3)
        self.assertEqual(sent.args[0], f"{1:064x}")
        self.assertIn(bytes.fromhex(self.work["request_id"])[::-1].hex(), sent.args[1])

    def test_one_whose_report_a_block_took_without_a_gold_is_offered_too(self):
        """Bench zero-doublon72, 22 Dec 2026: ranges 100, 135 and 148, raised before their report left, never paid."""
        def settled(head, request, owner):
            self.client.settled_tickets = {request: (head, dict(owner=self.miner.script, details_root="33" * 32))}

        sent, = self.raised(3, settled=settled)
        self.assertIn(bytes.fromhex(self.work["request_id"])[::-1].hex(), sent.args[1])
        self.client.planned_gold_work.assert_not_called()

    def test_one_whose_ticket_belongs_to_another_miner_is_not(self):
        def settled(head, request, owner):
            self.client.settled_tickets = {request: (head, dict(owner="0014" + "99" * 20, details_root="33" * 32))}

        self.assertEqual(self.raised(2, settled=settled), [])

    def test_a_chain_that_could_pay_it_twice_never_receives_it(self):
        self.assertEqual(self.raised(2, one_payment=False), [])

    def test_a_refused_one_is_not_sent_again_and_an_outage_is(self):
        self.assertEqual(len(self.raised(3, WorkConnectionError("no").at(("node", 1, None), "/", 400))), 1)
        self.setUp()
        self.assertEqual(len(self.raised(3, WorkServiceUnavailable("down"), 1)), 2)

    def test_bad_reply_does_not_authorize_a_downgrade(self):
        self.builder.side_effect = ValueError("invalid input")
        with self.assertRaisesRegex(ValueError, "invalid input"):
            self.publish()
        self.client.stage_compact_report.assert_not_called()

    def test_unqualified_ticket_still_stages(self):
        self.work.update(target_numerator="35")
        self.assertTrue(self.publish()["report_staged"])
        self.builder.assert_not_called()
        self.client.submit_planned_gold.assert_not_called()


if __name__ == "__main__":
    unittest.main()
