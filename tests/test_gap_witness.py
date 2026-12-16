"""Audits without the owner: the witness read from the retained gaps, and its curve operations."""
import csv
import sqlite3
import tempfile
import unittest
from contextlib import closing
from pathlib import Path

import gap_witness as g
import witness_curve as curve

ROOT = Path(__file__).resolve().parents[1]
VECTORS = ROOT / "wallet/riecoin-core-upstream-v2606/test/functional/test_framework/bip340_test_vectors.csv"


class Curve(unittest.TestCase):
    def test_official_bip340_vectors(self):
        checked = signed = 0
        with VECTORS.open(newline="", encoding="utf-8") as stream:
            for row in csv.DictReader(stream):
                public, message = bytes.fromhex(row["public key"]), bytes.fromhex(row["message"])
                signature = bytes.fromhex(row["signature"])
                self.assertEqual(curve.verify_schnorr(public, signature, message),
                                 row["verification result"] == "TRUE", row["index"])
                checked += 1
                if row["secret key"]:
                    secret = bytes.fromhex(row["secret key"])
                    self.assertEqual(curve.compute_xonly_pubkey(secret)[0], public)
                    self.assertEqual(curve.sign_schnorr(secret, message, bytes.fromhex(row["aux_rand"])), signature)
                    signed += 1
        self.assertGreaterEqual(checked, 15)
        self.assertGreaterEqual(signed, 4)

    def test_malformed_values_are_refused(self):
        secret = (7).to_bytes(32, "big")
        public, _ = curve.compute_xonly_pubkey(secret)
        signature = curve.sign_schnorr(secret, b"m" * 32)
        self.assertTrue(curve.verify_schnorr(public, signature, b"m" * 32))
        self.assertFalse(curve.verify_schnorr(public, signature, b"n" * 32))
        self.assertFalse(curve.verify_schnorr(public[:31], signature, b"m" * 32))
        self.assertFalse(curve.verify_schnorr(public, signature[:63], b"m" * 32))
        for bad in (bytes(32), curve.ORDER.to_bytes(32, "big"), b"\xff" * 32, b"", None):
            with self.assertRaises(ValueError):
                curve.compute_xonly_pubkey(bad)


class Witness(unittest.TestCase):
    START, END = 150414500000000000000, 150414750000000000000

    def folder(self, rows):
        folder = Path(tempfile.mkdtemp())
        self.addCleanup(__import__("shutil").rmtree, folder, True)
        with closing(sqlite3.connect(folder / g.INDEX)) as db, db:
            db.execute("CREATE TABLE gaps(lo BLOB PRIMARY KEY,hi BLOB,gap INTEGER,seq INTEGER,bin INTEGER,"
                       "visible INTEGER,count_ok INTEGER,detail_ok INTEGER)")
            for lo, gap, *flags in rows:
                visible, counted = flags or (1, 1)
                db.execute("INSERT INTO gaps VALUES(?,?,?,0,0,?,?,1)",
                           (lo.to_bytes(16, "big"), (lo + gap).to_bytes(16, "big"), gap, visible, counted))
        return folder

    def rows(self, per_centile=3):
        width = (self.END - self.START) // 100
        return [(self.START + i * width + 1 + j * 1001, 1000 + 2 * i + j)
                for i in range(100) for j in range(per_centile)]

    def test_search_and_audit_give_the_same_witness(self):
        rows = self.rows()
        samples = g.ticket_witnesses(self.folder(rows), self.START, self.END, ["3"] * 100)
        self.assertEqual(len({digest for _, digest in samples}), 100)
        for index in (0, 17, 99):
            lower, upper = g.centile_bounds(self.START, self.END, index)
            alone = self.folder([row for row in rows if lower <= row[0] < upper])
            self.assertEqual(g.audit_witness(alone, lower, upper, "3"), samples[index])

    def test_the_seam_belongs_to_the_lower_prime(self):
        lower, upper = g.centile_bounds(self.START, self.END, 4)
        rows = [(upper - 1, 1500), (upper, 1600)]  # the first ends inside the next centile
        counts = ["0"] * 100
        counts[4] = counts[5] = "1"
        samples = g.ticket_witnesses(self.folder(rows), self.START, self.END, counts)
        self.assertEqual(g.audit_witness(self.folder(rows[:1]), lower, upper, 1), samples[4])
        with self.assertRaises(ValueError):
            g.audit_witness(self.folder(rows), lower, upper, 2)

    def test_gaps_outside_the_count_are_left_out(self):
        lower, upper = g.centile_bounds(self.START, self.END, 0)
        counted = [(lower + 1, 1500)]
        hidden = counted + [(lower + 5001, 1500, 0, 1), (lower + 9001, 1500, 1, 0)]
        self.assertEqual(g.audit_witness(self.folder(counted), lower, upper, 1),
                         g.audit_witness(self.folder(hidden), lower, upper, 1))

    def test_a_different_count_refuses_the_deposit(self):
        counts = ["3"] * 100
        counts[50] = "4"
        with self.assertRaises(ValueError):
            g.ticket_witnesses(self.folder(self.rows()), self.START, self.END, counts)
        with self.assertRaises(ValueError):
            g.ticket_witnesses(self.folder(self.rows() + [(self.END + 1, 1500)]), self.START, self.END, ["3"] * 100)
        with self.assertRaises(ValueError):
            g.ticket_witnesses(Path(tempfile.gettempdir()) / "no-such-ticket", self.START, self.END, ["0"] * 100)

    def test_an_archived_ticket_gives_the_same_witnesses(self):
        # 16 Dec, block 1 of 1b003fb5: Horizon archives a sealed ticket and deletes its index before the
        # report is deposited. The witnesses then come from the exact export the ticket keeps.
        import json
        from unittest import mock
        import horizon_scientific_gaps as exported
        import horizon_ticket_archive as archive

        ticket = "ab" * 32
        root = Path(tempfile.mkdtemp())
        self.addCleanup(__import__("shutil").rmtree, root, True)
        folder = root / "tickets" / ticket
        rows = self.rows() + [(self.START + 7, 1500, 0, 1), (self.START + 9, 1500, 1, 0)]
        rows.sort()
        __import__("shutil").copytree(self.folder(rows), folder)
        configuration = dict(ticket_id=ticket, start=str(self.START), end=str(self.END),
                             threshold_policy=dict(policy_id="test"))
        binding = json.dumps(dict(configuration_hash=exported.header(configuration)["configuration_sha256"]))
        with closing(sqlite3.connect(folder / g.INDEX)) as db, db:
            db.execute("CREATE TABLE meta(k TEXT PRIMARY KEY, v TEXT)")
            db.execute("INSERT INTO meta VALUES('binding', ?)", (binding,))
        live = g.ticket_witnesses(folder, self.START, self.END, ["3"] * 100)
        descriptor = exported.create(folder, configuration)
        (folder / g.INDEX).unlink()
        body = dict(scientific_gap_archive=descriptor, configuration=configuration)
        with mock.patch.object(archive, "load", return_value=body):
            self.assertEqual(g.ticket_witnesses(folder, self.START, self.END, ["3"] * 100), live)
            self.assertEqual(len(g.retained_gaps(folder)), 300)  # the two uncounted gaps stay out
            wrong = ["3"] * 100
            wrong[0] = "4"
            with self.assertRaises(ValueError):
                g.ticket_witnesses(folder, self.START, self.END, wrong)
            # The archive lane deletes the index between the check and the read (Astra B157).
            (folder / g.INDEX).write_bytes(b"")
            real_connect = sqlite3.connect

            def vanishing(*args, **kwargs):
                (folder / g.INDEX).unlink()
                return real_connect(*args, **kwargs)
            with mock.patch.object(g.sqlite3, "connect", vanishing):
                self.assertEqual(g.ticket_witnesses(folder, self.START, self.END, ["3"] * 100), live)
            (folder / g.INDEX).write_bytes(b"not a database")
            with self.assertRaises(ValueError):
                g.retained_gaps(folder)
            (folder / g.INDEX).unlink()
        with mock.patch.object(archive, "load", return_value=None), self.assertRaises(ValueError):
            g.ticket_witnesses(folder, self.START, self.END, ["3"] * 100)
        with (folder / exported.NAME).open("r+b") as stream:  # one altered byte: the export is refused
            stream.seek(40)
            byte = stream.read(1)
            stream.seek(40)
            stream.write(bytes([byte[0] ^ 1]))
        with mock.patch.object(archive, "load", return_value=body), self.assertRaises(ValueError):
            g.ticket_witnesses(folder, self.START, self.END, ["3"] * 100)

    def test_one_changed_gap_changes_the_witness(self):
        lower, upper = g.centile_bounds(self.START, self.END, 9)
        one = g.trace(lower, upper, [(lower + 1, 1500), (lower + 4001, 1600)])
        two = g.trace(lower, upper, [(lower + 1, 1500), (lower + 4003, 1600)])
        self.assertEqual(one[0], two[0])
        self.assertNotEqual(one[1], two[1])
        for wrong in ([(lower - 1, 1500)], [(upper, 1500)], [(lower + 4001, 1600), (lower + 1, 1500)]):
            with self.assertRaises(ValueError):
                g.trace(lower, upper, wrong)


if __name__ == "__main__":
    unittest.main()
