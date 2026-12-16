"""A27. Fresh range versus a published archive, and interruption before either network write."""
import gzip
from hashlib import sha256
import json
from types import SimpleNamespace
import unittest
from unittest.mock import patch

from incident_catalogue_nuit import candidates, flow, prepare, restart
import test_unreported_ticket_hour as hour


class ArchivedRange(hour.IssuerBase):
    def draw_beside_archive(self, *, published):
        self.at(hour.HOUR)
        self.assertEqual(self.rows("SELECT replacement_proof FROM expired_gold_reports"), [(None,)])
        if published:
            self.write("""INSERT INTO compact_gold_batch_members
                       (genesis,parent,winner,request_id,position,path,signature)
                       VALUES (?,?,?,?,0,'[]','s')""", (hour.GENESIS, "9"*64, hour.REQUEST, hour.REQUEST))
        store = object.__new__(hour.EpochIssuance)
        store.path, store.issuer = self.database, hour.ISSUER
        store.epoch = SimpleNamespace(identity=hour.EPOCH, genesis=hour.GENESIS)
        active = object.__new__(hour.NativeActiveWork)
        active._released_proofs = frozenset()
        active.scope = SimpleNamespace(genesis=hour.GENESIS, epoch=hour.EPOCH, head=hour.TIP, mtp=hour.MTP)
        active.authority = SimpleNamespace(script=hour.ISSUER)
        active.require_head = lambda: None

        def window(db):
            active._release_expired_reports(db)
            return {77: "5000", 78: "5001"}

        active.window = window
        observed = []
        choose = hour.epoch_issuance.choisir

        def inspect(pool, ranges, mode, randbelow):
            observed.append(set(pool))
            return choose(pool, ranges, mode, randbelow)

        with patch.object(hour.epoch_issuance, "choisir", side_effect=inspect), \
                patch.object(hour.epoch_issuance, "time", lambda: self.now):
            ordinal, proof = store._reserve(hour.OTHER, 9,
                lambda n, physical: hour.lease_proof(hour.MTP + 24 * hour.HOUR, n, 1),
                record=None, reuse_at=hour.MTP, active=active)
        self.assertEqual(self.lease(ordinal)[:3], (hour.OTHER, 9, proof))
        return observed, ordinal

    def test_published_archive_cannot_take_the_fresh_range_turn(self):
        self.assertEqual(self.draw_beside_archive(published=True), ([{78}], 78))
        self.assertEqual(self.lease()[:3], (hour.OWNER, -78, hour.PROOF))
        self.assertEqual(self.rows("SELECT replacement_proof FROM expired_gold_reports"), [(None,)])

    def test_expired_unreported_lease_returns_to_draw_beside_fresh_range(self):
        # Today a returned unreported ticket is eligible again at E, even when a fresh one exists.
        pool, picked = self.draw_beside_archive(published=False)
        self.assertEqual(pool, [{77, 78}])
        self.assertIn(picked, pool[0])


class CatalogueRecovery(unittest.TestCase):
    def setUp(self):
        c, piece, pairs = prepare(self)
        self.c, self.piece = c, piece
        p = c.p
        self.manifest = p.folder / "report.json"
        report = json.loads(self.manifest.read_bytes())
        archive = report["complete_gap_source"]["archive"]
        self.archive = p.folder / archive["path"]
        # Add a lower merit record outside 'best'. A recovery from 'best' alone must fail.
        with gzip.open(self.archive, "rb") as stream:
            rows = [json.loads(row) for row in stream]
        lower, gap = pairs[-1][0] + 8000, 1000
        self.pairs = pairs + [(lower, gap)]
        rows[-1:] = [[str(lower), str(lower + gap), gap, len(pairs), 0, 1, 1, 1], dict(records=len(self.pairs))]
        with gzip.open(self.archive, "wb") as stream:
            for row in rows:
                stream.write(flow.canonical_bytes(row) + b"\n")
        archive.update(records=len(self.pairs), bytes=self.archive.stat().st_size,
                       sha256=sha256(self.archive.read_bytes()).hexdigest())
        self.manifest.write_bytes(flow.canonical_bytes(report))
        self.before = {path: path.read_bytes() for path in (self.archive, self.manifest, p.source)}
        self.assertFalse(p.journal.exists())
        self.count = len(self.pairs)
        self.paths = self.read_all()

    def read_all(self):
        report = json.loads(self.manifest.read_bytes())
        self.assertLess(len(report["body"]["best"]), self.count)
        paths = candidates.prove_gold_candidates(self.c.p.folder, report, [n for n, _ in self.pairs])
        self.assertEqual(sorted((n, item["gap"]) for n, item in paths.items()), self.pairs)
        self.assertEqual(sorted(item["index"] for item in paths.values()), list(range(self.count)))
        self.assertEqual({item["count"] for item in paths.values()}, {self.count})
        return paths

    def interrupted(self, stage):
        c, p = self.c, self.c.p
        stop = p.client.stage_compact_report if stage else p.client.submit_planned_gold
        original = stop.side_effect
        journal = []

        def before_send(*args, **kwargs):
            journal.append(p.journal.read_bytes())
            raise InterruptedError("power loss before transport")

        stop.side_effect = before_send
        with self.assertRaisesRegex(InterruptedError, "power loss"):
            c.fixture.publish()
        stop.side_effect = original
        self.assertEqual(c.core.height, 440)
        self.assertEqual(len(journal), 1)
        self.assertEqual(len(c.core.reports), 0 if stage else 1)
        self.assertEqual(p.journal.read_bytes(), journal[0])
        intent = json.loads(journal[0])
        self.assertEqual(intent["sealed"], p.sealed)
        self.assertEqual(intent["retained_manifest"], sha256(self.before[self.manifest]).hexdigest())
        self.assertEqual({path["root"] for path in self.paths.values()}, {intent["membership_root"]})
        self.assertEqual(intent["commitment"], candidates.combined_scientific_root(
            intent["rosette_root"], intent["membership_root"]))
        self.assertEqual(intent["request"], self.piece.request)
        restart(c)
        self.assertEqual(self.paths, self.read_all())
        self.assertTrue(c.fixture.publish()["accepted"])
        self.assertEqual(c.inclusion(self.piece.request)["height"], 441)
        self.assertEqual(c.core.reports[self.piece.request].scientific_root, intent["commitment"])
        self.assertEqual(c.core.height, 441)
        self.assertEqual(p.journal.read_bytes(), journal[0])
        for path, before in self.before.items():
            self.assertEqual(path.read_bytes(), before)
        self.assertEqual(self.paths, self.read_all())
        self.assertEqual(p.client.stage_compact_report.call_count, 2 if stage else 1)
        self.assertEqual(p.client.submit_planned_gold.call_count, 1 if stage else 2)

    def test_interruption_before_first_signed_report_send(self):
        self.interrupted(stage=True)

    def test_interruption_before_first_signed_gold_send(self):
        self.interrupted(stage=False)
