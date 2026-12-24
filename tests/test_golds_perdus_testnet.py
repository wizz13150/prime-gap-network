"""The 15 gaps of the testnet that earned nothing, 17-23 December 2026: each must be paid on an address.

From the reports a computer kept, its node's own database and the chain up to block 977. Per gap: the target its report
was judged with, then the one of the next block. An engine is judged with the Core of its own time: that Core takes a
Gold at the target it reads and a rosette below it, so a gap between the engine's target and Core's is lost.
"""
from math import log
from pathlib import Path
from tempfile import TemporaryDirectory
from types import SimpleNamespace
from unittest import mock
import unittest

from incident_gold_refus import assignment, engine
import light_ticket_cycle
from light_ticket_cycle import LightTicketCycle
import test_compact_gold_publication_recovery as recovery

try:
    from gold_chain_rules import ONE_HOUR, reserved_seconds_until
    from ticket_start_target import read_ticket_targets
except ImportError:  # an engine, and its Core, from before the target of the start judged a ticket
    read_ticket_targets = None

CHAIN, Q, START = "ab" * 32, 65536, 1_800_000_000
FELL, ROSE, BEATEN, UNKNOWN = "the target fell", "the target rose", "beaten by another block", "never offered, cause unknown"
LOST = (  # ticket, lower prime, gap, target of the ticket, target of the next block, cause
    (8375, 150093515730357714371, 1298, 27.5, 27.5, UNKNOWN),
    (8417, 150104056918180816349, 1340, 27.5, 27.5, UNKNOWN),
    (9064, 150265883837078525183, 1284, 27.8, 27.6, FELL),
    (9158, 150289306860870590173, 1356, 27.6, 27.6, UNKNOWN),
    (9158, 150289394094171354103, 1290, 27.6, 27.6, UNKNOWN),
    (9126, 150281313202711308679, 1348, 27.8, 27.8, UNKNOWN),
    (9285, 150321048083936873933, 1298, 28.0, 27.9, FELL),
    (9797, 150449053196923250461, 1290, 28.1, 27.7, FELL),
    (9986, 150496410578028014989, 1288, 27.6, 28.3, ROSE),
    (10445, 150611105331163317803, 1280, 27.6, 27.5, FELL),
    (11482, 150870476519234383027, 1302, 28.2, 27.8, FELL),
    (11587, 150896563891259698469, 1292, 27.6, 28.2, ROSE),
    (11632, 150907826855982719209, 1324, 27.6, 27.6, BEATEN),
    (11677, 150919216933864040639, 1302, 28.1, 28.0, FELL),
    (11919, 150979658693686828891, 1288, 28.1, 27.7, FELL),
)


def judged(start, now):
    """(target the engine seals, target Core reads), each /65536, for a ticket begun at `start`, its report placed at `now`."""
    told = [[START + 900, round(now * Q)], [START - 60, round(start * Q)]]
    ruled = read_ticket_targets is not None
    client = SimpleNamespace(genesis=CHAIN, gold_target_q16=round(now * Q),
                             ticket_targets=read_ticket_targets(told) if ruled else None)
    end = START + reserved_seconds_until(CHAIN, START + ONE_HOUR) if ruled else START + 3600
    job = dict(assignment(CHAIN, 7), assigned_ticket="signed", issued_round=0,
               target_numerator=str(round(start * 10)), target_denominator="10")
    with TemporaryDirectory() as root, mock.patch.object(light_ticket_cycle, "signed_ticket_hour", return_value=end):
        work, _ = LightTicketCycle(client, actor="owner", actor_script="owner", sign=None,
                                   state=Path(root)).compute_planned(job, engine)
    sealed = round(int(work["target_numerator"]) * Q / int(work["target_denominator"]))
    return sealed, round((start if ruled else now) * Q)


def paid(merit, sealed, core):
    if merit * Q >= sealed:
        # A Gold for the engine. One that Core reads below its target is a rosette, if the engine offers it as one.
        return "Gold" if merit * Q >= core else "rosette" if hasattr(LightTicketCycle, "_offer_raised_gold") else None
    return "rosette" if merit * Q < core else None  # Core refuses a rosette that reaches its Gold target


class Lost(unittest.TestCase):
    def test_every_gap_is_paid_by_this_engine(self):
        for ticket, lower, gap, start, now, cause in LOST:
            merit = gap / log(lower)
            with self.subTest(ticket=ticket, merit=round(merit, 3), cause=cause):
                self.assertIsNotNone(paid(merit, *judged(start, now)), "paid neither as a Gold nor as a rosette")

    def test_the_target_of_the_start_alone_says_what_each_one_is(self):
        self.assertIsNotNone(read_ticket_targets, "no rule of the start of a ticket")
        for ticket, lower, gap, start, now, cause in LOST:
            with self.subTest(ticket=ticket):
                self.assertEqual(paid(gap / log(lower), *judged(start, now)), "rosette" if cause == FELL else "Gold")


class Beaten(recovery.CompactGoldRecovery):
    """Ticket 11632: its Gold for block 879 met the one of 11662. It must let go of that block, to ask for the next."""


for _name in [name for name in dir(recovery.CompactGoldRecovery) if name.startswith("test")]:
    if _name != "test_a_gold_beaten_by_another_block_never_holds_the_next_reports":
        setattr(Beaten, _name, None)  # those run in test_compact_gold_publication_recovery


if __name__ == "__main__":
    unittest.main()
