"""Three small Gold modules: issuer choice, native ticket input, and the count proof helper.

ticket_window_route.issuer_for_request picks the issuer for a ticket, the same one again after
a lost answer and never the owner. native_ticket_job.prepare_native_ticket turns an assignment
into engine input. early_gold_count_proof drives a native helper and must refuse any answer
that does not match the counts it holds: the helper here is a stand-in script that can answer
right or wrong.
(Code audit I13: none of the three had a direct test.)

Run against another copy of the engine: PGN_GOLD_SOURCE=<folder> python test_small_gold_modules.py
"""
from collections import Counter
from hashlib import sha256
import os
from pathlib import Path
import sys
import tempfile
import unittest

SOURCE = Path(os.environ.get("PGN_GOLD_SOURCE") or Path(__file__).resolve().parents[1] / "src/engine/gold")
sys.path[:0] = [str(SOURCE), str(SOURCE.parents[1] / "protocol"), str(SOURCE.parent / "runtime_host")]

from early_gold_count_proof import SCALAR_ORDER, EarlyGoldCountProof  # noqa: E402
from native_ticket_job import prepare_native_ticket  # noqa: E402
from ticket_window_route import issuer_for_request  # noqa: E402

G, ANCHOR = "11" * 32, "22" * 32
ISSUERS = ["0014" + byte * 20 for byte in ("aa", "bb", "cc")]
WALLET = "0014" + "dd" * 20


class IssuerChoice(unittest.TestCase):
    def choose(self, window, round_index=0, **options):
        return issuer_for_request(window, G, ANCHOR, WALLET, round_index, **options)

    def test_the_same_request_gets_the_same_issuer(self):
        window = {"issuers": ISSUERS, "width": 3}
        self.assertEqual(self.choose(window, 7), self.choose(window, 7))

    def test_every_issuer_is_reachable_and_the_owner_never(self):
        window = {"issuers": ISSUERS, "width": 3}
        seen = Counter(self.choose(window, index, exclude=ISSUERS[0]) for index in range(300))
        self.assertEqual(set(seen), set(ISSUERS[1:]))
        self.assertGreater(min(seen.values()), 100)

    def test_a_narrow_window_uses_only_its_first_issuers(self):
        window = {"issuers": ISSUERS, "width": 2}
        self.assertEqual({self.choose(window, index) for index in range(200)}, set(ISSUERS[:2]))

    def test_refusals(self):
        for window in ({"issuers": ISSUERS, "width": 0}, {"issuers": ISSUERS, "width": 2**32},
                       {"issuers": ISSUERS, "width": "3"}, {"issuers": [], "width": 1},
                       {"issuers": ISSUERS[::-1], "width": 3}, {"issuers": ISSUERS + ISSUERS[:1], "width": 3},
                       {"issuers": ["zz"], "width": 1}):
            with self.subTest(window=window), self.assertRaises(ValueError):
                self.choose(window)
        with self.assertRaises(ValueError):
            self.choose({"issuers": ISSUERS, "width": 1}, exclude=ISSUERS[0])


BASE = 2**66


def ticket(**changes):
    value = {"ticket": "33" * 32, "start": str(BASE), "end": str(BASE + 1000), "state": "assigned",
             "target_numerator": "21", "target_denominator": "1"}
    value.update(changes)
    return value


class NativeTicket(unittest.TestCase):
    def test_an_assigned_ticket(self):
        job = prepare_native_ticket(ticket())
        self.assertEqual((job["schema"], job["ticket_id"], job["start"], job["end"]),
                         ("PGN_HORIZON_ENGINE_TICKET_V1", "33" * 32, str(BASE), str(BASE + 1000)))
        self.assertEqual(job["gold_target"], {"numerator": "21", "denominator": "1"})

    def test_the_two_profiles_differ(self):
        five, four = prepare_native_ticket(ticket()), prepare_native_ticket(ticket(gold_audit_centiles=4))
        self.assertNotEqual(five["threshold_policy"], four["threshold_policy"])

    def test_refusals(self):
        for changes in ({"state": "expired"}, {"ticket": "0" * 64}, {"ticket": "x"}, {"end": str(BASE)},
                        {"start": "01"}, {"gold_audit_centiles": 6}, {"gold_audit_centiles": "5"},
                        {"gold_audit_centiles": True}):
            with self.subTest(changes=changes), self.assertRaises(ValueError):
                prepare_native_ticket(ticket(**changes))


FAKE_HELPER = r'''
import sys
mode = open(sys.argv[1], encoding="ascii").read().strip()
command = sys.argv[2]
words = sys.stdin.readline().split()
commitment = b"\xab" * 48  # letters in hex, so an upper-case copy differs
if command == "commit":
    out = commitment.hex()
    if mode == "short":
        out = out[:-2]
    elif mode == "upper":
        out = out.upper()
    sys.stdout.write(out + "\n")
else:
    blind, values = words[0], [int(word) for word in words[1:101]]
    indices = [int(word) for word in words[101:]]
    counted = b"".join(values[index].to_bytes(8, "little") for index in indices)
    tag = 0x4B if mode != "tag" else 0x4C
    if mode == "counts":
        counted = bytes(64)
    sys.stdout.write((bytes([tag]) + b"\xab" * 48 + bytes(48) + counted).hex() + "\n")
'''


@unittest.skipUnless(os.name == "nt" or Path("/bin/sh").exists(), "needs a shell to start the stand-in helper")
class CountProof(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        root = Path(folder.name)
        (root / "helper.py").write_text(FAKE_HELPER, encoding="ascii")
        self.mode = root / "mode.txt"
        self.mode.write_text("good", encoding="ascii")
        if os.name == "nt":
            self.helper = root / "helper.cmd"
            self.helper.write_text(f'@"{sys.executable}" -I "{root / "helper.py"}" "{self.mode}" %*\r\n', encoding="ascii")
        else:
            self.helper = root / "helper.sh"
            self.helper.write_text(f'#!/bin/sh\nexec "{sys.executable}" -I "{root / "helper.py"}" "{self.mode}" "$@"\n',
                                   encoding="ascii")
            self.helper.chmod(0o755)
        self.counts = [str(index * 3) for index in range(100)]

    def test_commit_then_open(self):
        proof = EarlyGoldCountProof.create(self.helper, self.counts)
        self.assertEqual(proof.count_root, sha256(b"\xab" * 48).hexdigest())
        opening = proof.open([0, 5, 10, 20, 40, 60, 80, 99])
        self.assertEqual(len(opening), 161)
        state = proof.pending_state()
        self.assertTrue(0 < int(state["blind"], 16) < SCALAR_ORDER)
        again = EarlyGoldCountProof.create(self.helper, self.counts, retained=state)
        self.assertEqual(again.count_root, proof.count_root)

    def test_a_faulty_helper_is_refused(self):
        for mode in ("short", "upper"):
            self.mode.write_text(mode, encoding="ascii")
            with self.subTest(mode=mode), self.assertRaises(ValueError):
                EarlyGoldCountProof.create(self.helper, self.counts)
        self.mode.write_text("good", encoding="ascii")
        proof = EarlyGoldCountProof.create(self.helper, self.counts)
        for mode in ("tag", "counts"):
            self.mode.write_text(mode, encoding="ascii")
            with self.subTest(mode=mode), self.assertRaises(ValueError):
                proof.open([0, 5, 10, 20, 40, 60, 80, 99])

    def test_refusals_before_the_helper(self):
        missing = Path(self.helper.parent / "absent.cmd")
        for counts in (self.counts[:99], self.counts + ["1"], ["-1"] * 100, [str(1 << 64)] * 100):
            with self.subTest(count=len(counts)), self.assertRaises(ValueError):
                EarlyGoldCountProof.create(missing, counts)
        for retained in ({"blind": "00" * 32, "count_root": "11" * 32}, {"blind": f"{SCALAR_ORDER:064x}", "count_root": "11" * 32},
                         {"blind": "01" * 32}, [], {"blind": "01" * 32, "count_root": "11" * 32, "x": 1}):
            with self.subTest(retained=str(retained)[:30]), self.assertRaises(ValueError):
                EarlyGoldCountProof.create(missing, self.counts, retained=retained)
        proof = EarlyGoldCountProof.create(self.helper, self.counts)
        with self.assertRaises(ValueError):
            EarlyGoldCountProof.create(self.helper, self.counts,
                                       retained={**proof.pending_state(), "count_root": "11" * 32})
        for samples in ([0] * 8, list(range(7)), list(range(9)), [0, 1, 2, 3, 4, 5, 6, 100], [0, 1, 2, 3, 4, 5, 6, True]):
            with self.subTest(samples=samples), self.assertRaises(ValueError):
                proof.open(samples)


if __name__ == "__main__":
    unittest.main(verbosity=1)
