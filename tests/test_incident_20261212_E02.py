"""H87. D11 records the winning pairs and headers, not miner liveness.

The eleven negative reports, progress samples and interruptions are synthetic.
The selector consumes a real verified local gap archive for each trial.
"""
from contextlib import closing
from hashlib import sha256
import json
from pathlib import Path
import sqlite3
import tempfile
import unittest
from unittest.mock import patch

import horizon_gold_candidates as tree
from horizon_engine_capabilities import IMAGES
from horizon_range_awards import RANGE_SIZE
import horizon_status_stream as stream
from incident_gold_d11 import BLOCKS, DATA, HEADERS, stamp
from pgn_threshold_policy import pin_range


class QuietHead(unittest.TestCase):
    def run_ticket(self, root, n, lower, gap, *, threshold=(55, 2), check_stall=False):
        merit=threshold[0]/threshold[1]
        start = 150_000_000_000_000_000_000 + (n-1)*RANGE_SIZE
        end = start+RANGE_SIZE
        self.assertTrue(start <= lower < end)
        ticket = f"{n:064x}"
        folder = root/"tickets"/ticket
        folder.mkdir(parents=True)
        cfg = dict(ticket_id=ticket, start=str(start), end=str(end), target_merit=merit,
                   threshold_policy=pin_range(start, end, policy_id="POINTWISE_RETAINED_MERIT_21"))
        identity = dict(worker_sha256=next(iter(IMAGES.values())))
        session = dict(configuration=cfg, state="RUNNING", current_chunk=dict(identity=identity))
        (folder/"session.json").write_bytes(tree.canonical(session))
        values = dict(binding=dict(configuration_hash=sha256(tree.canonical(cfg)).hexdigest()),
                      progress=dict(positions="0", tests="0"),
                      projection=dict(prefix=str(start), count_top=[], recent=[], count_total=0,
                                      threshold_counts={}, merit_band_counts={}, at_or_above_target=0,
                                      statistics_target=merit))
        with closing(sqlite3.connect(folder/"session-index.sqlite3")) as db, db:
            db.execute("CREATE TABLE meta(k TEXT PRIMARY KEY, v TEXT NOT NULL)")
            db.executemany("INSERT INTO meta VALUES (?,?)", [(k,json.dumps(v)) for k,v in values.items()])
            db.execute("CREATE TABLE gaps(lo BLOB, hi BLOB, gap INTEGER, seq INTEGER, bin INTEGER, visible INTEGER)")

        def sample(phase, p, lag=0):
            live = dict(ticket_id=ticket, phase=phase, positions=str(p), speed_rate="1000",
                        sample_monotonic_ns=str(10_000_000_000-lag))
            (folder/"engine-status.json").write_bytes(tree.canonical(live))
            with patch.object(stream.time, "monotonic_ns", return_value=10_000_000_000):
                frame = stream.ticket_frame(folder, ticket_number=n)
            return frame["phase"], frame["positions"], frame["speed_rate"]

        for p in (1, RANGE_SIZE//2):
            self.assertEqual(sample("SEARCHING",p), ("Searching",str(p),"1000"))
        if n == 6006 or check_stall:
            # Neither a pause nor a lost sample may extrapolate uncommitted work.
            self.assertEqual(sample("PAUSED",RANGE_SIZE), ("Paused","0",None))
            self.assertEqual(sample("SEARCHING",RANGE_SIZE,6_000_000_000), ("Connection lost","0",None))
        self.assertEqual(sample("SEARCHING",RANGE_SIZE), ("Searching",str(RANGE_SIZE),"1000"))
        with closing(sqlite3.connect(folder/"session-index.sqlite3")) as db, db:
            db.execute("INSERT INTO gaps VALUES(?,?,?,1,?,1)",
                       (lower.to_bytes(16,"big"), (lower+gap).to_bytes(16,"big"), gap,
                        100*(lower-start)//RANGE_SIZE))
            values["progress"]["positions"] = str(RANGE_SIZE)
            values["projection"]["prefix"] = str(end)
            db.executemany("UPDATE meta SET v=? WHERE k=?", [(json.dumps(v),k) for k,v in values.items()])
        session["state"] = "COMPLETE"
        (folder/"session.json").write_bytes(tree.canonical(session))
        self.assertEqual(sample("COMPUTED",RANGE_SIZE), ("Report ready",str(RANGE_SIZE),None))
        body = dict(schema="PGN_HORIZON_COMPUTED_REPORT_V1", ticket_id=ticket,
                    start=str(start), end=str(end), positions=str(RANGE_SIZE),
                    policy_sha256=cfg["threshold_policy"]["sha256"])
        report = tree.attach_complete_source(folder, cfg, dict(body=body, network_accepted=False,
                                                    sha256=sha256(tree.canonical(body)).hexdigest()))
        candidate, _ = tree.first_qualified_gold(folder, report, dict(numerator=str(threshold[0]), denominator=str(threshold[1])))
        return candidate

    def test_eleven_below_threshold_pause_resume_then_two_winners(self):
        for h in (87,88,89):
            self.assertEqual(int.from_bytes(HEADERS[h][76:80],"little"), 55*65536//2)
            self.assertEqual(HEADERS[h][4:36][::-1].hex(), BLOCKS[h-1])
        self.assertEqual(stamp(88)-stamp(87), 9434)
        with tempfile.TemporaryDirectory() as d:
            for n in range(6001,6012):
                lower = 150_000_000_000_000_000_001+(n-1)*RANGE_SIZE
                gap = tree.minimum_gap_ratio(lower,55,2)-2
                self.assertIsNone(self.run_ticket(Path(d), n, lower, gap))
            for h, number, expected in ((88,452,1312),(89,420,1282)):
                n,lower,gap = DATA["winners"][str(h)]
                self.assertEqual((n,gap), (number,expected))
                self.assertEqual(self.run_ticket(Path(d), n, lower, gap),
                                 {"lower_prime":str(lower),"gap":str(gap)})
