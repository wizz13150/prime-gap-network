"""D40. Gold and CPU planning on the same public draw. No hardware answers or mining."""
from contextlib import nullcontext
from decimal import Decimal, ROUND_CEILING, localcontext
import sys
import unittest

from incident_native import ROOT
import test_opening_place as public
from compact_audit_worker import calculate_audit_slot
from horizon_cpu_source import CpuOnlyNormalSource, CpuScientificSourcePending
from horizon_engine_host import ticket_configuration
from pgn_threshold_policy import at_position

sys.path.insert(0, str(ROOT / "src/engine/cpu_auditor/shared_service"))
try:
    import contracts as cpu_contract
    import cycle_work as cpu_cycle
    import merit_policy as cpu_merit
finally:
    sys.path.pop(0)


WIDTH = 250_000_000_000_000
START = 150_000_000_000_000_000_000 + public.TICKET.range_number * WIDTH
WORK = dict(ticket="1"*64, start=str(START), end=str(START + WIDTH),
            target_numerator="29", target_denominator="1")
DRAW = ((1, 26, 48, 89), (57, 90, 92, 94))


def reference_gap(position, merit):
    with localcontext() as ctx:
        ctx.prec = 70
        half = Decimal(merit) * Decimal(position).ln() / 2
        return 2 * int(half.to_integral_value(rounding=ROUND_CEILING))


class CpuGoldContract(unittest.TestCase):
    def plans(self):
        audit = public.signed_opening(public.TICKET, None).audit
        self.assertEqual(audit.partitions, DRAW)
        seen = []

        def observe(assignment, jobs):
            seen.append((assignment, jobs))
            return nullcontext()

        def no_results(jobs):
            self.assertEqual(jobs, seen[-1][1])
            return ()

        for slot in range(2):
            with self.assertRaisesRegex(ValueError, "do not cover all partitions"):
                calculate_audit_slot(audit, WORK, slot, public.OTHER, None, no_results,
                                     lambda *_: self.fail("An empty result must never be signed"),
                                     observe=observe)
        self.assertEqual(len(seen), 2)
        self.assertEqual(len({j["ticket_id"] for _, jobs in seen for j in jobs}), 8)
        return seen

    def test_gold_partitions_and_cpu_bins_cover_the_same_ranges(self):
        for slot, (assignment, jobs) in enumerate(self.plans()):
            self.assertEqual(assignment["slot"], slot)
            for index, job in zip(DRAW[slot], jobs, strict=True):
                lo = START + index * (WIDTH // 100)
                hi = lo + WIDTH // 100
                self.assertEqual((job["start"], job["end"]), (str(lo), str(hi)))
                request = dict(schema=cpu_cycle.SCHEMA, work_cycle="2"*64,
                               normal_ticket=WORK["ticket"], ticket_id=job["ticket_id"],
                               stage=f"audit{slot+1}", start=job["start"], end=job["end"])
                bins = cpu_cycle.partitions(request)
                self.assertEqual(len(bins), 100)
                for i, part in enumerate(bins):
                    self.assertEqual(part, dict(index=i, start=str(lo + i*25_000_000_000),
                                                end=str(lo + (i+1)*25_000_000_000)))

    def test_compare_planned_thresholds_at_both_ends_of_each_gold_partition(self):
        for _, jobs in self.plans():
            for job in jobs:
                policy = ticket_configuration(job)["threshold_policy"]
                self.assertEqual(policy["sha256"], job["threshold_policy"]["sha256"])
                self.assertEqual(policy["policy_id"], "POINTWISE_RETAINED_MERIT_21")
                for x in (int(job["start"]), int(job["end"]) - 1):
                    issued = at_position(policy, str(x))["count_gap"]
                    self.assertEqual(issued, reference_gap(x, "21"))
                    self.assertEqual(issued, 976)
                    raw = cpu_merit.next_piece(x, job["end"], 10**8)
                    self.assertLessEqual(raw.minimum_gap, issued)
                    pinned = cpu_merit.next_piece(x, job["end"], 10**8, merit="21")
                    self.assertEqual(pinned.minimum_gap, issued)
                    self.assertEqual(cpu_merit.minimum_gap(x, "20.5"), reference_gap(x, "20.5"))
                    self.assertEqual(reference_gap(x, "20.5"), 954)

    def test_december_12_observations_do_not_discriminate_the_two_policies(self):
        # T:76 records only the gap lengths, not the exact prime endpoints.
        start = 150_078_730_000_000_000_000
        for index, length in ((27, 1026), (42, 1032)):
            lo = start + index * 25_000_000_000
            for x in (lo, lo + 25_000_000_000 - 1):
                old, gold = (reference_gap(x, merit) for merit in ("20.5", "21"))
                self.assertEqual((old, gold), (954, 976))
                self.assertEqual(len(range(old, gold, 2)), 11)
                self.assertGreaterEqual(length, gold)

    def test_legacy_explicit_request_does_not_authorize_gold_work(self):
        for assignment, _ in self.plans():
            request = dict(schema=cpu_contract.SCHEMA, ticket_id=WORK["ticket"],
                           ticket_start=WORK["start"], ticket_end=WORK["end"],
                           partitions=assignment["ranges"])
            with self.assertRaisesRegex(ValueError, "span2e14"):
                cpu_contract.validate(request)
            # Changing just the parent width still leaves the wrong partition count.
            with self.assertRaisesRegex(ValueError, "Five full assigned partitions"):
                cpu_contract.validate(dict(request, ticket_end=str(START + 200_000_000_000_000)))

    def test_pending_cpu_report_never_reaches_an_audit_signature(self):
        from unittest.mock import Mock
        from report_commitment import digest

        audit = public.signed_opening(public.TICKET, None).audit

        def results(jobs):
            reports = []
            for job in jobs:
                body = dict(schema='PGN_HORIZON_COMPUTED_REPORT_V1', ticket_id=job["ticket_id"],
                            start=job["start"], end=job["end"], counts=["0"] * 100, best=[],
                            positions=str(int(job["end"]) - int(job["start"])),
                            policy_sha256=job["threshold_policy"]["sha256"])
                reports.append(dict(body=body, sha256=digest(body), network_accepted=False))
            return reports

        for slot in (0, 1):
            # Same shape and commitment. The last partition still awaits finalization.
            def mixed(jobs):
                reports = results(jobs)
                reports[-1]["scientific_finalization_pending"] = True
                return reports

            sign = Mock(return_value=b"fixture")
            with self.assertRaisesRegex(ValueError, "finalization"):
                calculate_audit_slot(audit, WORK, slot, public.OTHER, None, mixed, sign)
            sign.assert_not_called()
            counts, _ = calculate_audit_slot(audit, WORK, slot, public.OTHER, None, results, sign)
            self.assertEqual(counts, (0, 0, 0, 0))
            sign.assert_called_once()

    def test_cpu_without_scientific_finalizer_cannot_seal_a_report(self):
        source = CpuOnlyNormalSource()
        self.addCleanup(source.close)
        self.assertTrue(source.require_report_finalization())
        with self.assertRaises(CpuScientificSourcePending):
            source.finalize_report(WORK, None)


if __name__ == "__main__":
    unittest.main()
