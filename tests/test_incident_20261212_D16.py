"""D16 / 04b. Keep the signed calendar duration visible to older readers."""
from pathlib import Path
import subprocess
from tempfile import TemporaryDirectory
import unittest
from unittest.mock import patch

from incident_native import CORE, build
from incident_ranges import Memory, exp
from incident_deadlines import ClockCase, E, NATIVE_DURATION_PROBE, cycle
from lease_epoch import PRIVATE_FRESH_GOLD_GENESIS
import planned_work_gateway
import test_issued_tickets_listed as listed
import test_settled_ticket_issue_time as calendar

DAY = 86400
RPC = CORE / "rpc/pgn_native.cpp"


class TicketAndCalendar(ClockCase):
    def test_D16_native_day_and_autonomous_hour_at_each_boundary(self):
        ticket = exp.reservation(26)
        self.assertEqual(ticket.deadline, E)
        self.assertEqual(int.from_bytes(bytes.fromhex(calendar.PROOF)[:8], "little"), exp.ISSUE + DAY)
        self.assertIsNone(cycle.signed_ticket_hour(PRIVATE_FRESH_GOLD_GENESIS, calendar.PROOF))
        for genesis, proof, deadline in ((exp.CHAIN, ticket.lease_wire(), E),
                                         (PRIVATE_FRESH_GOLD_GENESIS, calendar.PROOF, exp.ISSUE + DAY)):
            for now in (E - 1, E, E + 1, exp.ISSUE + DAY - 1, exp.ISSUE + DAY, exp.ISSUE + DAY + 1):
                with self.subTest(chain=genesis[:8], now=now):
                    # No shorter issuer timer for the calendar control. If present, it can also stop work.
                    work = dict(ticket=ticket.request, assigned_ticket=proof, work_lease_time=now,
                                ticket_lease_seconds=DAY)
                    if genesis == exp.CHAIN:
                        work.update(ticket_hour_left=DAY, work_lease_time=exp.ISSUE)
                    root = self.home / f"{genesis[:8]}-{now}"
                    if now < deadline:
                        _, stop = self.stream(genesis, work, now, 30, root)
                        self.assertEqual(stop, 30 + deadline - now if genesis == exp.CHAIN else None)
                    else:
                        with self.assertRaisesRegex(cycle.WorkServiceUnavailable, "lease expired"):
                            self.stream(genesis, work, now, 30, root)


class Inclusion(Memory):
    def test_D16_unplaced_expires_without_cancelling_a_batch_member(self):
        member = self.stage(exp.reservation(59))
        winner = self.stage(exp.reservation(61, exp.BOB))
        self.g.roots[exp.BLOCK] = self.batch(winner)
        self.stage(exp.reservation(26))
        self.g.tip = exp.BLOCK
        for now in (E - 1, E, E + 1, exp.ISSUE + DAY):
            with self.subTest(now=now):
                self.now = now
                pool = self.candidates()
                self.assertEqual(26 in pool, now >= E)
                self.assertNotIn(59, pool)
                self.assertEqual(len(self.archive()), int(now >= E))
                place = self.settlement.batches.report_place(member.request, member.owner, 22, strict=True)
                self.assertIsNotNone(place)
                self.assertEqual((place["block"], place["position"]), (exp.BLOCK, 1))


class Durations(unittest.TestCase):
    def test_getpgnstate_uses_the_chain_rule_and_the_calendar_independently(self):
        with TemporaryDirectory(prefix="d16-rpc-") as tmp:
            directory = Path(tmp)
            rules = (CORE / "pgn/gold_chain_rules.h").read_text(encoding="utf-8")
            (directory / "d16_rules.inc").write_text(
                '#include <consensus/consensus.h>\n' + rules[rules.index("namespace pgn::core {"):],
                encoding="utf-8",
            )
            lease = (CORE / "pgn/ticket_request.h").read_text(encoding="utf-8")
            line, = [s for s in lease.splitlines()
                     if s.startswith("inline constexpr uint32_t NativeTimedTicketLeaseSeconds")]
            (directory / "d16_lease.inc").write_text(line, encoding="utf-8")
            rpc = RPC.read_text(encoding="utf-8")
            start = rpc.index("\n", rpc.index('result.pushKV("range_origin"', rpc.index("RPCMethod getpgnstate()")))
            stop = rpc.index('result.pushKV("active_lease_count"', start)
            (directory / "d16_state.inc").write_text(rpc[start:stop], encoding="utf-8")
            probe = directory / "d16_duration.cpp"
            probe.write_text(NATIVE_DURATION_PROBE, encoding="utf-8")
            exe, env = build(probe, directory)
            for chain in (exp.CHAIN, PRIVATE_FRESH_GOLD_GENESIS):
                for timed in (True, False):
                    with self.subTest(chain=chain[:8], timed=timed):
                        rows = subprocess.check_output([exe, chain, "yes" if timed else "no"], text=True,
                                                       cwd=directory, env=env, timeout=15).splitlines()
                        fields = {k: int(v) for k, v in (row.split() for row in rows)}
                        expected = {"ticket_lease_seconds": 86400} if timed else {}
                        if chain == exp.CHAIN:
                            expected["self_reservation_seconds"] = 3600
                        self.assertEqual(fields, expected)
                        self.assertEqual(len(rows), len(fields))
            # RPCResult::MatchesType rejects an undocumented key in the getpgnstate object.
            schema = rpc[rpc.index("RPCMethod getpgnstate()"):start]
            for field in ("ticket_lease_seconds", "self_reservation_seconds"):
                self.assertTrue(f'RPCResult::Type::NUM,"{field}",true' in schema,
                                f"getpgnstate must document {field} as an optional number")

    def test_work_page_next_to_an_older_core_preserves_the_signed_deadline(self):
        fixture = listed.OwnReservation()
        home = self.enterContext(TemporaryDirectory())
        source = exp.Gateway(Path(home) / "owner.sqlite", lambda: exp.ISSUE)
        source.window = [177]
        ticket = source.service.reserve()
        for genesis in (exp.CHAIN, PRIVATE_FRESH_GOLD_GENESIS):
            gateway = fixture.gateway([])
            gateway.genesis = genesis
            if genesis == exp.CHAIN:
                gateway.ticket_assignments = source.ticket_assignments
            older = gateway._call

            def rpc(method, args):
                view = older(method, args)
                view["state"].update(genesis=genesis, ticket_lease_seconds=86400)
                return view

            gateway._call = rpc
            for delta in (-1, 0, 1):
                with self.subTest(chain=genesis[:8], offset=delta), \
                     patch.object(planned_work_gateway, "time", return_value=ticket.deadline + delta):
                    state = fixture.page(gateway)["view"]["state"]
                    self.assertEqual(state["ticket_lease_seconds"], 86400)
                    if genesis == exp.CHAIN:
                        expected = [ticket.deadline] if delta < 0 else []
                        self.assertEqual([row["deadline_time"] for row in state["leases"]], expected)
                        self.assertEqual(state.get("self_reservation_seconds"), 3600)
                    else:
                        self.assertNotIn("self_reservation_seconds", state)
            if genesis == exp.CHAIN:
                # A reader without a local assignment database still needs the two clock labels.
                gateway.ticket_assignments = None
                state = fixture.page(gateway)["view"]["state"]
                self.assertEqual(state["ticket_lease_seconds"], 86400)
                self.assertEqual(state.get("self_reservation_seconds"), 3600)
