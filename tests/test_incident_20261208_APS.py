"""APS. Unmocked descriptor admission and independent arithmetic controls, no executables."""
from functools import lru_cache
from hashlib import sha256
import json
from math import gcd, isqrt, prod
from pathlib import Path
from tempfile import TemporaryDirectory
import unittest

from aps_prequalification import inspect_source, bundle
from horizon_complement_feed import prepare, ComplementFeedBank
from horizon_preparation_provider import PreparedSourcePlan
from horizon_preparation_scopes import PreparationPlan, PlannedWork
from horizon_residual_bundle import ResidualBundle
from pgn_native_contract import MODULE_SCHEMA, PROTOCOL
from pgn_threshold_pointwise import pin_range, POLICY_ID, MERIT_21_POLICY_ID
from psp_batch import euler_jacobi
from test_report_gap_repair import configuration, indexed_report


LEFT = 160696461657079905863
RIGHT = LEFT + 956
FIRST = (160696461657079906273, 2142738313, 74995840921)
SECOND = (160696544472198139681, 8963719777, 17927439553)

# Lucas certificates. Each generator has order n-1, with every prime divisor
# of n-1 verified recursively. The small leaves are checked by trial division.
CERTIFICATES = {
    LEFT: (5, (2, 89, 28564751, 31605005429)),
    31605005429: (2, (2, 2, 47, 56737, 2963)),
    RIGHT: (3, (2, 3, 13, 4021, 512362856723611)),
    512362856723611: (10, (2, 3, 5, 641, 2903, 9178069)),
}


@lru_cache(maxsize=64)
def certified_prime(n):
    if n not in CERTIFICATES and n < 10**11:
        return n > 1 and all(n % d for d in range(2, isqrt(n) + 1))
    generator, factors = CERTIFICATES[n]
    return (prod(factors) == n - 1 and pow(generator, n-1, n) == 1
            and all(certified_prime(q) and gcd(pow(generator, (n-1)//q, n) - 1, n) == 1
                    for q in set(factors)))


def exact(n):
    if n in (LEFT, RIGHT):
        return certified_prime(n)
    if any(n == number == p*q and p > 1 and q > 1 for number, p, q in (FIRST, SECOND)):
        return False
    # A failed Euler criterion suffices to prove compositeness. Never infer
    # primality by passing that test, even when the corpus is changed.
    if n >= 3 and (n % 2 == 0 or pow(2, (n-1)//2, n) != (1 if n % 8 in (1, 7) else n-1)):
        return False
    raise AssertionError(f"Uncertified survivor {n}")


def prepared(a, b, records):
    # Typed arithmetic input only. No producer or execution receipt is claimed.
    scope = (a - a % 30, b + 1)
    data = ResidualBundle(10**7, (scope,), (records,), "a"*64, "b"*64, ("c"*64,))
    return data, prepare(data, 0, exact)


def repair(policy, records):
    data, feed = prepared(LEFT, RIGHT, records)
    key = "a"*64
    work = PlannedWork(key, LEFT, RIGHT, LEFT, RIGHT)
    plan = PreparationPlan((work,), (), data.scopes)
    source = PreparedSourcePlan(plan, data, ComplementFeedBank((feed,)), exact)
    pin = pin_range(LEFT, RIGHT, policy_id=policy)
    cfg = configuration(LEFT, RIGHT, pin)
    cfg.update(preseal_required=True, complement_feed_sha256=feed.fingerprint)
    floor = pin["segments"][0]["count_gap"]
    # Conditional primary geometry only. Nothing here comes from a worker.
    surviving = [n for n in range(LEFT, RIGHT + 1, 2) if euler_jacobi(n)]
    pairs = [(x, y) for x, y in zip(surviving, surviving[1:]) if y - x >= floor]
    return floor, source.refine(indexed_report(cfg, pairs), cfg, pairs)


class ArithmeticControls(unittest.TestCase):
    def test_two_factored_survivors_and_certified_prime_endpoints(self):
        self.assertEqual([x for x in range(LEFT, RIGHT+1) if exact(x)], [LEFT, RIGHT])
        self.assertEqual([x for x in range(LEFT, RIGHT+1) if euler_jacobi(x)],
                         [LEFT, FIRST[0], RIGHT])
        for n, p, q in (FIRST, SECOND):
            self.assertEqual(p*q, n)
            self.assertTrue(certified_prime(p) and certified_prime(q))
            self.assertTrue(euler_jacobi(n))
            self.assertFalse(exact(n))
            _, feed = prepared(n, n+1, ((n, p, q),))
            self.assertEqual(feed.batch.pseudoprime_count, 1)
            self.assertFalse(feed.complete_psp_coverage)
        for prime in (LEFT, RIGHT):
            with self.assertRaisesRegex(ValueError, "product/ownership"):
                prepared(LEFT, RIGHT, ((prime, FIRST[1], FIRST[2]),))

    def test_automatic_policy_decides_if_recovering_the_separator_changes_the_report(self):
        for policy, expected_floor, recovered in ((POLICY_ID, 954, True),
                                                   (MERIT_21_POLICY_ID, 978, False)):
            with self.subTest(policy=policy):
                floor, corrected = repair(policy, (FIRST,))
                _, omitted = repair(policy, ())
                self.assertEqual(floor, expected_floor)
                self.assertGreater(corrected.oracle_calls, omitted.oracle_calls)
                self.assertEqual(corrected.added, ((LEFT, RIGHT),) if recovered else ())
                self.assertEqual(omitted.added, ())
                body = corrected.report["body"]
                self.assertEqual(body["counts"], [str(int(recovered))] + ["0"]*99)
                self.assertEqual([row["gap"] for row in body["best"]], [956] if recovered else [])
                self.assertEqual(corrected.report == omitted.report, not recovered)
                self.assertFalse(corrected.complete_psp_coverage)
                self.assertFalse(corrected.report["network_accepted"])


class LoaderControls(unittest.TestCase):
    def test_absence_invalid_catalogue_and_unsupported_arch_have_distinct_verdicts(self):
        root = Path(self.enterContext(TemporaryDirectory()))
        self.assertEqual(inspect_source(root / "missing", 86)["loader"], "root_missing")
        self.assertEqual(inspect_source(root, 86)["loader"], "descriptor_absent")
        descriptor = root / bundle.DESCRIPTOR
        descriptor.parent.mkdir()
        descriptor.write_text("{}", encoding="utf-8")
        self.assertEqual(inspect_source(root, 86)["loader"], "rejected")

        # Consistent local hashes of inert ASCII, deliberately outside the qualified set.
        def component(name):
            path = root / "bin" / name
            path.parent.mkdir(exist_ok=True)
            data = ("APS inert control " + name).encode("ascii")
            path.write_bytes(data)
            return dict(path="bin/" + name, sha256=sha256(data).hexdigest().upper())

        worker = component("prime-gap-worker-sm86-k64.exe")
        doc = dict(schema="PGN_SCOPED_SCIENTIFIC_SOURCE_V2", workers={"86": worker},
                   table=component("canonical-orders.bin"), producer=component("pgn-psp-tail-producer.exe"),
                   domain_end_exclusive=str(10**21),
                   preparation=dict(threads=1, priority="idle", memory_mib=256, timeout_seconds=120))
        descriptor.write_text(json.dumps(doc), encoding="utf-8")
        self.assertEqual(inspect_source(root, 120)["loader"], "unsupported_architecture")
        self.assertIn("module metadata", inspect_source(root, 86)["reason"])
        metadata = dict(schema=MODULE_SCHEMA, gap_runtime_schema=PROTOCOL, profile_k=64,
                        build_arch=86, resident_job_schema="SCOUT_RESIDENT_JOB_V1",
                        image_sha256=worker["sha256"],
                        source_manifest_sha256=sha256(b"APS inert source").hexdigest().upper())
        (root / (worker["path"] + ".module.json")).write_text(json.dumps(metadata), encoding="utf-8")
        result = inspect_source(root, 86)
        self.assertEqual(result["loader"], "rejected")
        self.assertIn("qualified contract", result["reason"])
        self.assertFalse(result["worker_executed"] or result["effective_rejection_tested"])


if __name__ == "__main__":
    unittest.main()
