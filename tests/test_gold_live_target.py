"""The live Gold target: the same random histories as Core (gold_live_target_test.cpp), and the simulated rule."""
import math
import random
import re
import unittest
from pathlib import Path

import gold_live_target as live

CORE = Path(__file__).parents[1] / "wallet/riecoin-core-upstream-v2606/src/pgn/gold_live_target_test.cpp"
MINIMUM, MAXIMUM, MASK = 55 * 32768, 64 * 65536, 2 ** 64 - 1


def q16(hundredths):
    return (hundredths * 65536 + 99) // 100


def simulated(steps, waited, newest):
    """etude4.py, rule "filet 1 ferme", in floating point (minutes, tickets a minute)."""
    end, base = steps[0][1] // 600 * 600, math.log(3.05)
    s = k = golds = 0.0
    for since, until, count, target in steps:
        since = min(since, until - 1)
        for i, weight in enumerate((32, 16, 8, 4, 2, 1)):
            part = min(until, end - i * 600) - max(since, end - (i + 1) * 600)
            if part > 0:
                s += weight * count * part / (until - since)
                k += weight * part / 60
        if end - 3600 < until <= end:
            golds += 2557 / 15400 * math.exp((round(target * 100 / 65536) / 100 - 25) * base)
    force = max(s / k if k else 0, golds / 60 / 2)
    merit = 25 + math.log(max(force, 1e-12) * 10 * 15400 / 2557) / base
    tenths = max(275, min(640, math.floor(merit * 10 + .5)))
    near = abs(merit * 10 + .5 - round(merit * 10 + .5)) < 1e-6  # on the edge of two tenths: either one
    if newest and waited > 1800:
        tenths = max(275, tenths - (waited - 1800) // 60)
    return tenths, near


class LiveTarget(unittest.TestCase):
    def test_the_same_answers_as_core(self):
        state, digest = 20261223, 14695981039346656037

        def draw():
            nonlocal state
            state = (state * 6364136223846793005 + 1442695040888963407) & MASK
            return state >> 33

        for _ in range(4000):
            time = 1797000000 + draw() % 600
            count, spread, size = 1 + draw() % 80, 1 + draw() % 2400, draw() % 14
            steps = []
            for _ in range(count):
                gap, tickets = draw() % spread - 15, draw() % (1 << size)
                steps.insert(0, (time, time + gap, tickets, q16(2750 + draw() % 1500)))
                time += gap
            kept = [steps[0]]
            for step in steps[1:]:  # what Core reads: until the first block an hour before the grid
                if step[1] <= time // 600 * 600 - 3600:
                    break
                kept.append(step)
            waited = draw() % 12000 - 1000
            for byte in live.quote(kept, time + waited, draw() % 2 == 0, MINIMUM, MAXIMUM).to_bytes(4, "little"):
                digest = (digest ^ byte) * 1099511628211 & MASK
        expected, = re.findall(r"digest != (\d+)U", CORE.read_text(encoding="utf-8"))
        self.assertEqual(digest, int(expected))

    def test_the_simulated_rule(self):
        source, checked = random.Random(144), 0
        for _ in range(3000):
            time, steps = 1797000000 + source.randrange(600), []
            network, pace = 10 ** source.uniform(-1.5, 2.5), source.uniform(20, 1500)
            for _ in range(source.randrange(1, 90)):
                gap = max(10, int(source.expovariate(1 / pace)))
                force = network * source.choice((1, 1, 1, 10, 100, 0))
                steps.insert(0, (time, time + gap, int(force * gap / 60), q16(source.randrange(2750, 3400))))
                time += gap
            waited, newest = source.randrange(-7200, 9000), source.random() < .7
            expected, near = simulated(steps, waited, newest)
            found = live.quote(steps, time + waited, newest, MINIMUM, MAXIMUM) * 10 // 65536
            self.assertTrue(found == expected or near and abs(found - expected) <= 1, (found, expected, steps[:3]))
            checked += found > 275
        self.assertGreater(checked, 1000)  # not only the minimum


if __name__ == "__main__":
    unittest.main()
