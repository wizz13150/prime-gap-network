"""The payable gaps a report carries: one encoding, signed with the report, opened by its audits, read only under its rule.

The ten gaps are the real ones paid on testnet ticket 11662 (block 879, 23 December 2026). The same list, leaf and root
are checked by Core in native_autonomous_deposits_test.cpp. No node, network or wallet.
"""
from dataclasses import replace
from pathlib import Path
import sys
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parent))
import test_autonomous_audits as base
from test_framework import key
from autonomous_audits import AuditJob
from autonomous_deposit import DEPOSIT_TAG, Deposit, GAPS_DEPOSIT_TAG
from autonomous_opening_proto import DEPOSIT_SIZE, _public_nodes, compute_centile
from autonomous_witness_proto import centile_point
from horizon_gold_proof import push
from light_ticket_cycle import prepare_inclusion_report
from payable_gaps import decode_payable_gaps, encode_payable_gaps, payable_gaps_leaf, report_payable_gaps
from planned_gold_settlement import report_template
from self_reservations import SelfReservation, lane_request

START, END = 150915250000000000000, 150915500000000000000
GAPS = ((150915300833558143907, 1184), (150915364239601390109, 1220), (150915365675212373071, 1306),
        (150915411710821303153, 1146), (150915416870217232693, 1216), (150915418795945508041, 1188),
        (150915421148507121971, 1152), (150915439444739505863, 1218), (150915448783864945463, 1148),
        (150915461159033273893, 1158))
WIRE = bytes.fromhex("0aa3032d9c3b2e0050021d32dc7ae6670062024f5cf1bb3469008d0271630f3c1393003d0235910580c497006002c91c5fde8499"
                     "0052023389f89da89b004002c71e678a4cac006102373ba8f9cab4003e02255e2b4b0cc0004302")
CARRIED = replace(base.RULES, payable_gaps_from=base.ISSUED)


def submit(number, rules, gaps):
    lease = SelfReservation(base.CHAIN, base.OWNER, number, lane_request(base.CHAIN, base.PARENT, number),
                            base.ISSUED + 3600, "aa" * 16, "-")
    lease = replace(lease, signature=base.vectors.sign_text(base.OWNER, lease.challenge()))
    return prepare_inclusion_report(rules, base.HEIGHT, base.no_owner, curve=key, lease=lease,
                                    scientific_root=base.vectors.beacon(81 + number), gaps=gaps,
                                    completed_centiles=(compute_centile(*base.interval(number), i) for i in range(100)),
                                    sign=base.vectors.sign_text, parent=base.PARENT if number else None)


def under(rules):
    return patch("gold_chain_rules.RULE_TABLE", ((base.CHAIN, rules),))


class PayableGaps(unittest.TestCase):
    def test_one_encoding(self):
        wire = encode_payable_gaps(START, END, reversed(GAPS))
        self.assertEqual(wire, WIRE)
        self.assertEqual(len(wire), 91)
        self.assertEqual(decode_payable_gaps(wire), tuple((lower - START, gap) for lower, gap in GAPS))
        self.assertEqual(encode_payable_gaps(START, END, ()), b"\0")
        swapped = wire[:1] + wire[10:19] + wire[1:10] + wire[19:]
        for wrong in (b"", wire[:-1], wire + b"\0", swapped, wire[:10] + wire[1:10] + wire[19:], wire[:8] + b"\0\0" + wire[10:],
                      bytes([101]) + bytes(909)):
            with self.assertRaises(ValueError):
                decode_payable_gaps(wrong)
        for wrong in (((START - 2, 1200),), ((END, 1200),), ((START, 1201),), ((START, 1 << 17),), ((START, 0),),
                      ((START, 1200),) * 2, [(START + 2 * i, 1200) for i in range(101)]):
            with self.assertRaises(ValueError):
                encode_payable_gaps(START, END, wrong)

    def test_every_gap_a_target_may_pay_is_listed(self):
        # Merit 24.46 is under every target there can be: 27.5 less three.
        best = [dict(lower_prime=str(lower), gap=gap) for lower, gap in (*GAPS, (START + 1, 1136))]
        self.assertEqual(report_payable_gaps(dict(start=str(START), end=str(END), best=best), (55, 2)), WIRE)
        # Core takes a hundred of them, all in the ticket: the largest ones go, the report never stops.
        many = [dict(lower_prime=str(START + 2 * i), gap=1300 + 2 * i) for i in range(120)]
        outside = [dict(lower_prime=str(lower), gap=1400) for lower in (START - 2, END)]
        listed = decode_payable_gaps(report_payable_gaps(dict(start=str(START), end=str(END), best=many + outside), (55, 2)))
        self.assertEqual(listed, tuple((2 * i, 1300 + 2 * i) for i in range(20, 120)))

    def test_the_owner_signs_the_list_and_a_changed_one_is_refused(self):
        wire = encode_payable_gaps(*base.interval(0), ((base.interval(0)[0] + 1, 2),))
        with under(CARRIED):
            script = submit(0, CARRIED, wire).script
            self.assertTrue(script.startswith(b"\x6a" + push(GAPS_DEPOSIT_TAG)))
            read = Deposit.read(base.CHAIN, script, key, base.verify)
            self.assertEqual(read.data[DEPOSIT_SIZE:], wire)
            self.assertEqual(read.script(), script)
            changed = replace(read, data=read.data[:-2] + b"\2\0").script()
            for wrong in (changed, script.replace(GAPS_DEPOSIT_TAG, DEPOSIT_TAG), submit(0, CARRIED, b"").script):
                with self.assertRaises(ValueError):
                    Deposit.read(base.CHAIN, wrong, key, base.verify)

    def test_before_the_rule_nothing_changes(self):
        for rules in (base.RULES, replace(base.RULES, payable_gaps_from=base.ISSUED + 1)):
            with under(rules):
                old = submit(0, rules, b"").script
                self.assertTrue(old.startswith(b"\x6a" + push(DEPOSIT_TAG)))
                self.assertEqual(len(Deposit.read(base.CHAIN, old, key, base.verify).data), DEPOSIT_SIZE)
                with self.assertRaises(ValueError):
                    Deposit.read(base.CHAIN, submit(0, rules, b"\0").script, key, base.verify)

    def test_two_reports_with_lists_are_placed_and_audited(self):
        with under(CARRIED):
            sent = [submit(n, CARRIED, encode_payable_gaps(*base.interval(n), ((base.interval(n)[0] + 3, 2),)[:n]))
                    for n in (0, 1)]
            params = report_template(["proof"], CARRIED, base.HEIGHT, base.CHAIN, base.PARENT, sent, key, base.verify,
                                     base.admitted)
            block = base.coinbase(*params[4:6], tuple(bytes.fromhex(item) for item in params[14]))
            block["time"] = base.ISSUED + 600
            placed = base.reports_in_block(CARRIED, block, base.CHAIN, key, base.verify, base.admitted, base.no_owner)
            self.assertEqual([p.deposit.data[DEPOSIT_SIZE:][0] for p in sorted(
                placed, key=lambda p: p.deposit.report.range_number)], [0, 1])
            for one in placed:
                job = AuditJob.from_draw(CARRIED, one, base.HEIGHT + 1, base.draw_for(one))
                answers = tuple(base.answer_placed_report(CARRIED, one, base.HEIGHT + 1, base.draw_for(one), key, actor, slot,
                                                          compute_centile, base.sign)
                                for slot, actor in enumerate((base.A, base.B)))
                wire = job.assemble(key, answers, base.verify)
                self.assertTrue(job.verify(key, wire, base.verify))
            # Before the rule is near, its mark means nothing: a block of then is read as Core reads it.
            block["time"] = base.ISSUED - 7201
            with self.assertRaises(ValueError):
                base.reports_in_block(CARRIED, block, base.CHAIN, key, base.verify, base.admitted, base.no_owner)

    def test_the_points_of_a_miner_are_worth_nothing_to_another(self):
        samples = tuple(compute_centile(*base.interval(1), i) for i in range(100))
        gaps = encode_payable_gaps(*base.interval(1), ((base.interval(1)[0] + 3, 2),))
        with under(CARRIED):
            mine = Deposit.read(base.CHAIN, submit(1, CARRIED, gaps).script, key, base.verify)
            honest = b"".join(centile_point(key, mine.report, i, sample) for i, sample in enumerate(samples))
            self.assertEqual(mine.data[:DEPOSIT_SIZE], honest)
            other = replace(mine.report, owner=base.A if mine.report.owner != base.A else base.B)
            for i, sample in enumerate(samples):
                self.assertNotEqual(centile_point(key, other, i, sample), honest[32 * i:32 * i + 32])
        # Before the rule the points name nobody, as today.
        with under(base.RULES):
            old = Deposit.read(base.CHAIN, submit(1, base.RULES, b"").script, key, base.verify)
            self.assertEqual(centile_point(key, replace(old.report, owner=other.owner), 0, samples[0]), old.data[:32])

    def test_core_vectors(self):
        points = b"".join(key.compute_xonly_pubkey(bytes(31) + bytes([1 + i % 2]))[0] for i in range(100))
        self.assertEqual(_public_nodes(points)[1].hex(), OLD_ROOT)
        self.assertEqual(payable_gaps_leaf(WIRE).hex(), LEAF)
        self.assertEqual(_public_nodes(points + WIRE)[1].hex(), ROOT)


OLD_ROOT = "d8b1a88b094afd11052edbe7caaeec1d6dc9df864b1c1314c041770b1df6bb8f"
LEAF = "c71c33c58ac21d2a2668b5da1d0fc82fa2047a9aa12400fa59dbdf9f5834756b"
ROOT = "5e7d0e0580c8c4aaeeb8bbca5940d1088bdc22bf4723eb48c48518da16a4156b"

if __name__ == "__main__":
    unittest.main()
