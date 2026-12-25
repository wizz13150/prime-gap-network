"""R03/R04. M10 tickets 27/60/71/92 and the H25 batch shape, on synthetic branch data."""
from pathlib import Path
from tempfile import TemporaryDirectory

from incident_ranges import Memory, exp
from incident_reserve_window import CURRENT, NativePlan


FRONTIER_WIDTH = 400
LEDGER_WIDTH = 1000
DRAW_POOL = 500


class Reserve(Memory):
    @classmethod
    def setUpClass(cls):
        super().setUpClass()
        folder = cls.enterClassContext(TemporaryDirectory(prefix="r03-native-"))
        cls.plan = NativePlan(Path(folder))

    def setUp(self):
        super().setUp()
        self.core()
        self.g._head = lambda: dict(ready=True, genesis=exp.CHAIN, head_hash=self.g.tip,
                                    head_height={exp.PARENT: 24, exp.BLOCK: 25}.get(self.g.tip, 487))
        call = self.g._call

        def rpc(method, args):
            if method == "getblockheader":
                self.assertEqual(args, [exp.PARENT])
                return dict(height=24, confirmations=self.g._head()["head_height"] - 23)
            if method == "getblockhash":
                self.assertEqual(args, [25])
                return exp.BLOCK
            state = call(method, args)
            if method == "getpgngoldticketplan" and len(args) == 4:
                self.assert_window(state["self_reservation_window"], list(map(str, self.g.window)))
                state["self_top"] = str(max(self.closed))
            return state

        self.g._call = rpc

    def assert_window(self, actual, expected):
        # Report the first wrong slot without formatting both full sequences.
        self.assertEqual(len(actual), len(expected))
        for i, (found, wanted) in enumerate(zip(actual, expected)):
            self.assertEqual(found, wanted, f"window slot {i}")

    def install(self, source, closed, settled, *, ledger=True, pending=()):
        self.closed, self.settled = set(closed), sorted(settled)
        entries = [(n, True) for n in self.settled] + [(n, False) for n in pending]
        mode, raw = self.plan(source, self.closed, entries if ledger else None)
        self.g.mode, self.g.window = mode, raw
        width = LEDGER_WIDTH if source == CURRENT and ledger else FRONTIER_WIDTH
        self.assertEqual(len(set(raw)), width)
        return raw
