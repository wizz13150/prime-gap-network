"""R110a. Six public ranks at H112 and synthetic neighbours. Only Work transport doubled."""
from pathlib import Path
import tempfile
from types import SimpleNamespace
import unittest
import json
import sys

SOURCE = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(SOURCE / d) for d in ("src/engine/gold", "src/engine/runtime_host", "src/protocol")]
import compact_audit_worker as worker
from self_reservations import lane_request

CHAIN = "61589578f155ffb8dd337592e76a11519a726e7154845296afd6a4e18180b37c"
OWNER = "5120" + "11"*32
# file-11.txt. Display numbers start at one, chain range numbers start at zero.
RANKS = {90:407, 106:418, 134:384, 145:324, 163:386, 182:422}


def queue():
    # Keep the six public requests at their observed ranks, fill the other positions
    # deterministically with distinct lane IDs. These are not historic files.
    requests = sorted((lane_request(CHAIN, CHAIN, n),n) for n in range(1200))
    targets = {rank:(lane_request(CHAIN, CHAIN, t-1),t-1) for rank,t in RANKS.items()}
    result = []
    pos = 0
    for rank, target in targets.items():
        right = requests.index(target)
        missing = rank-1-len(result)
        if not 0 <= missing <= right - pos:
            raise ValueError("Invalid rank for the recorded request")
        result.extend(requests[pos:pos+missing])
        result.append(target)
        pos = right+1
    result.extend(requests[pos:pos+201-len(result)])
    return result


class InterruptedPages(unittest.TestCase):
    def test_restart_after_every_failed_second_page(self):
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        home = Path(directory.name)
        folder = home/"compact-audits"
        folder.mkdir()
        reports = queue()
        self.assertEqual(len(reports), 201)
        self.assertEqual({rank: reports[rank-1][1]+1 for rank in RANKS}, RANKS)
        for request,n in reports:
            row=dict(genesis=CHAIN, owner=OWNER, request=request, range=n, round=0,
                     count_root="33"*32, scientific_root="44"*32, assigned_ticket="ab", early_proof=True)
            worker.compact_report_path(home, request).write_text(json.dumps(row), encoding="ascii")
        offered = []
        seen = {}
        for turn in range(1,27):
            cycle = SimpleNamespace(client=SimpleNamespace(genesis=CHAIN), script=OWNER,
                                    outbox=SimpleNamespace(root=home), _report_state_lock=None)
            engine = worker.CompactAuditHandoff(cycle,None,None,self.fail)
            pages = []

            def exchange(head, action, body):
                self.assertEqual(action,"work")
                page = [r["range"] + 1 for r in body["reports"]]
                self.assertEqual(len(page), 8)
                pages.append(page)
                if len(pages)==2:
                    raise worker.WorkServiceUnavailable("second page refused")
                return {}

            engine._open_audit_exchange = exchange
            self.assertEqual(engine.open_audit_round("head"), ())
            self.assertFalse(engine._round_reached)
            self.assertEqual(len(pages), 2)
            offered.extend(pages[0])
            for n in pages[0]:
                if n in RANKS.values():
                    seen.setdefault(n,turn)
        print("201 records, 26 restarts, distinct accepted on first page", len(set(offered)),
              "first successful exchanges", seen, flush=True)
        self.assertEqual(len(set(offered)), 201)
        self.assertEqual(seen, {ticket:(rank+7)//8 for rank,ticket in RANKS.items()})
        self.assertEqual(offered[:201], [n+1 for _,n in reports])
        self.assertEqual(len(list(folder.glob("*.json"))), 201)


if __name__ == "__main__":
    unittest.main()
