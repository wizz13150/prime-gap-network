"""Alex, 17 Dec 2026 02:15: « Si WIZZ demarre un ticket, on lui affecte 2 audits du meme rapport, plus un audit d'un autre
rapport. Ca fait 3 points violets. Et le 4e point, il doit rester orange. » The table showed 4 violet dots: the chain's
draw (an identity that never answers) was painted as an assignment. Violet = an audit a miner took; orange otherwise."""
from pathlib import Path
from threading import RLock
from types import SimpleNamespace
import sys
import unittest

SOURCE = Path(__file__).resolve().parent.parent
sys.path[:0] = [str(SOURCE / "src/engine/gold"), str(SOURCE / "src/engine/runtime_host"), str(SOURCE / "src/protocol")]
from autonomous_rounds import AutonomousRounds, select_slots


GENESIS = "551f12d3bf09cd5a48522b80be1846b2df42713422ef93602ceaf86aaa7437bd"  # chain with the colour rule
MINER, GHOST = "0014" + "ee" * 20, "0014" + "78" * 20


def rounds_with(reports):
    rounds = AutonomousRounds.__new__(AutonomousRounds)
    rounds.lock, rounds.answers, rounds.disputes, rounds.offered, rounds.jobs = RLock(), {}, {}, {}, {}
    rounds.held, rounds.shown = {}, {}
    for subject, (request, root) in reports.items():
        report = SimpleNamespace(request=request, owner=MINER, identity=bytes.fromhex(root)[::-1], chain=GENESIS)
        job = SimpleNamespace(draw=SimpleNamespace(report=report, beacon="33" * 32),
                              placed=SimpleNamespace(height=4, deposit=SimpleNamespace(report=report)))
        rounds.jobs[subject] = (job, {})
    return rounds


class VioletOnlyWhenTaken(unittest.TestCase):
    def setUp(self):
        self.reports = {"s2": ("aa" * 32, "11" * 32), "s43": ("bb" * 32, "22" * 32)}
        self.rounds = rounds_with(self.reports)
        self.drawn = [{"slot": 0, "actor": GHOST, "state": "assigned"}, {"slot": 1, "actor": GHOST, "state": "assigned"}]

    def states(self, subject):
        request, root = self.reports[subject]
        return [(job["slot"], job["state"]) for job in self.rounds.audit_jobs(request, MINER, root, self.drawn)]

    def test_nobody_took_them_all_four_orange(self):
        self.assertEqual(self.states("s2"), [])
        self.assertEqual(self.states("s43"), [])

    def test_ticket_start_takes_three_the_fourth_stays_orange(self):
        chosen = select_slots({"s43": [0, 1], "s2": [0, 1]})
        self.assertEqual(sum(len(slots) for _, slots in chosen), 3)
        for subject, slots in chosen:
            for slot in slots:
                self.rounds.offered.setdefault(subject, {})[slot] = MINER
        self.assertEqual(self.states("s43") + self.states("s2"), [])  # handed out, not taken yet
        for subject, slots in chosen:
            for slot in slots:
                self.rounds._hold(self.rounds.jobs[subject][0], slot, MINER, "44" * 32)
        violet = self.states("s43") + self.states("s2")
        self.assertEqual(len(violet), 3)
        self.assertTrue(all(state == "assigned" for _, state in violet))

    def test_gateway_drops_the_draw_when_this_node_handed_nothing(self):
        from planned_work_gateway import PlannedWorkGateway
        gateway = PlannedWorkGateway.__new__(PlannedWorkGateway)
        gateway.open_audits = SimpleNamespace(autonomous=SimpleNamespace(audit_jobs=lambda *a: None))
        view = {"state": {"leases": [{"request": "cc" * 32, "state": "submitted_pending_audits",
                                       "miner_script": MINER, "report_root": "33" * 32}]},
                "reports": [],
                "audits": [{"request_id": "cc" * 32, "audited": False,
                            "jobs": self.drawn + [{"slot": 1, "actor": MINER, "state": "committed"}]}]}
        gateway._show_autonomous_audits(view)
        self.assertEqual([job["state"] for job in view["audits"][0]["jobs"]], ["committed"])

    def test_a_ticket_without_gold_finds_its_audit_and_turns_blue(self):
        """17 Dec 2026 03:09, WIZZ on Beta 122: tickets 5, 13 and 14 (no Gold) were audited, yet their dots stayed on the
        chain's draw. Their audit has a key of its own, which the row only takes after the colours were applied."""
        from planned_work_gateway import PlannedWorkGateway
        ticket, key, root = "dd" * 32, "ee" * 32, "44" * 32
        asked = []

        def audit_jobs(request, owner, report_id, drawn):
            asked.append(request)
            return [{"slot": 0, "actor": MINER, "state": "committed"}, {"slot": 1, "actor": MINER, "state": "committed"}]
        gateway = PlannedWorkGateway.__new__(PlannedWorkGateway)
        gateway.open_audits = SimpleNamespace(autonomous=SimpleNamespace(audit_jobs=audit_jobs))
        view = {"state": {"leases": [{"request": ticket, "state": "submitted_pending_audits", "miner_script": MINER,
                                       "report_root": root}]},
                "reports": [{"request_id": key, "ticket_request": ticket, "miner_script": MINER, "report_root": root}],
                "audits": [{"request_id": key, "audited": False, "jobs": self.drawn}]}
        gateway._show_autonomous_audits(view)
        self.assertEqual(asked, [ticket])
        self.assertEqual([job["state"] for job in view["audits"][0]["jobs"]], ["committed", "committed"])


if __name__ == "__main__":
    unittest.main()
