"""R40. The WIZZ correctness check must tell identical, missing and incomplete results apart (fake programs, no GPU)."""
import contextlib
import io
import json
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / 'qualification/rtx40'), str(ROOT / 'src/engine/runtime_host')]
import verifier_justesse as check
from pgn_threshold_pointwise import pin_range

CARD = 'GPU-30303030-0000-0000-0000-000000000030'
FAKE = r'''
import json, os, sys
name, *rest = sys.argv[1:]
new, fault = 'sm89' in name, os.environ.get('FAULT')
value = lambda option: int(rest[rest.index(option) + 1])
if '--capabilities' in rest: print('{}')
elif '--device-info' in rest: print(json.dumps(dict(devices=[dict(uuid=os.environ['CUDA_VISIBLE_DEVICES'])])))
elif '--plan' in rest: print(json.dumps(dict(build_arch=86, free_device_bytes=1 + new)))
elif '--self-test' in rest: sys.exit(0)
else:
    start, length, gap = value('--start'), value('--length'), value('--gap-min')
    rows = [(start + 10**9 * i, gap + 2 * i) for i in range(5)]
    if new and fault == 'missing': rows.pop(2)
    if new and fault == 'other': rows[2] = rows[2][0] + 2, rows[2][1]
    for low, size in reversed(rows) if new else rows:
        print(f'[phase0-gpu] GAP merit=20.6 gap={size} lower={low} upper={low + size} verified=1 proof=X record=off table=unknown')
    print(f'[pgn-counters] time_ns=1 positions={length} gaps={len(rows)} tests=9 batches=1 processed_gaps=1 emitted_gaps=1')
    print(f'[pgn-gpu-service] lanes=2 descriptor_blocks=64 completed_positions={length} elapsed_ms=12.5 scope=X')
    if new and fault == 'stopped': sys.exit(6)
    print('[phase0-gpu] --- end ---')
'''


class Verdict(unittest.TestCase):
    def run_check(self, fault='', miners=(), load=0):
        with tempfile.TemporaryDirectory() as work:
            work = Path(work).resolve()
            (work / 'fake.py').write_text(FAKE)
            for kind, content in (('sm86', b'old'), ('sm89', b'new')):
                for k in (64, 32):
                    (work / f'prime-gap-worker-{kind}-k{k}.exe').write_bytes(content)
            command = lambda image: [sys.executable, '-I', str(work / 'fake.py'), image.name]
            with patch.multiple(check, BIN=work, ACTUELLE=check.empreinte(work / 'prime-gap-worker-sm86-k64.exe'),
                                commande=command, mineurs_en_marche=lambda: list(miners), occupation=lambda card: load,
                                ESSAIS=check.ESSAIS[:1] + check.ESSAIS[-2:]), \
                    patch.dict('os.environ', FAULT=fault), contextlib.redirect_stdout(io.StringIO()):
                code = check.main(['--carte', CARD, '--sortie', str(work / 'out')])
            return code, json.loads((work / 'out/resultat.json').read_text(encoding='utf-8'))

    def test_identical_results_in_any_order_are_right(self):
        code, result = self.run_check()
        self.assertEqual((code, result['juste'], len(result['essais'])), (0, True, 3))
        self.assertTrue(result['meme_plan'])

    def test_a_missing_or_moved_gap_is_wrong_and_listed(self):
        for fault, extra in (('missing', 0), ('other', 1)):
            with self.subTest(fault=fault):
                code, result = self.run_check(fault)
                self.assertEqual((code, result['juste']), (1, False))
                for row in result['essais']:
                    self.assertEqual((len(row['manquants']), len(row['en_trop'])), (1, extra))

    def test_an_unfinished_run_proves_nothing(self):
        code, result = self.run_check('stopped')
        self.assertEqual((code, result['juste'], result['essais']), (1, False, []))
        self.assertIn("n'a pas fini", result['erreur'])

    def test_a_busy_card_is_never_shared(self):
        for state in (dict(miners=['prime-gap-worker-sm86-k64.exe']), dict(load=99)):
            with self.subTest(**state), self.assertRaisesRegex(SystemExit, 'essai refuse'):
                self.run_check(**state)

    def test_ranges_are_the_production_ones(self):
        ticket = check.ESSAIS[-1]
        self.assertEqual((ticket[2] - 150 * 10**18) % (250 * 10**12), 0)
        self.assertEqual(ticket[3], 250 * 10**12)
        (segment,) = pin_range(ticket[2], ticket[2] + ticket[3])['segments']
        self.assertEqual(segment['effective_gap_min'], ticket[4])
        for bits, (_, _, start, length, _) in enumerate(check.ESSAIS[:29], 67):
            self.assertEqual({start.bit_length(), (start + length).bit_length()}, {bits})
            self.assertEqual(start >> 64, (start + length) >> 64)


if __name__ == '__main__':
    unittest.main()
