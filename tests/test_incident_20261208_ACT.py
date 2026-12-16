"""ACT. Configure only. Exercise the real isolated CTest commands for eleven CPU suites."""
from copy import deepcopy
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
import unittest
import venv
from xml.etree import ElementTree

from incident_native import ROOT, qt_prefix


EXPECTED = (
    "check-first-contacts", "draw-journal", "relay-gold", "relay-reports",
    "update-kept-download", "update-resume", "update-rollback",
    "audit-network-handoff", "assigned-audit-recovery", "audit-cycle-reassignment", "audit-seal-flow",
)
PATTERN = "^(" + "|".join(EXPECTED) + ")$"


def check_manifest(tests, python):
    names = [entry["name"] for entry in tests]
    if sorted(names) != sorted(EXPECTED):
        raise AssertionError(f"Missing, duplicate or unexpected suites: {names}")
    for entry in tests:
        name, command = entry["name"], entry.get("command", [])
        props = {p["name"]: p["value"] for p in entry.get("properties", [])}
        if props.get("DISABLED") or "SKIP_RETURN_CODE" in props or "SKIP_REGULAR_EXPRESSION" in props:
            raise AssertionError(f"{name} can be skipped")
        script = ROOT / "tests" / ("test_" + name.replace("-", "_") + ".py")
        if (len(command) != 6 or not Path(command[0]).samefile(python)
                or command[1:5] != ["-B", "-I", "-X", "utf8"] or not Path(command[5]).samefile(script)):
            raise AssertionError(f"{name} wrong isolated invocation: {command}")


def check_junit(suite):
    rows = suite.findall("testcase")
    if sorted(row.get("name") for row in rows) != sorted(EXPECTED):
        raise AssertionError("Unexpected CTest run membership")
    count = 0
    for row in rows:
        result = row.findtext("system-out", "")
        match = re.search(r"(?m)^Ran ([1-9][0-9]*) tests? in ", result)
        if (row.get("status") != "run" or any(row.find(tag) is not None for tag in ("skipped", "failure", "error"))
                or not match or "skipped=" in result or not re.search(r"(?m)^OK\s*$", result)):
            raise AssertionError(f"Missing, skipped, empty or failed suite: {row.get('name')}")
        count += int(match.group(1))
    return count


class CTestCoverage(unittest.TestCase):
    def test_registered_and_executed_without_skips(self):
        prefix = qt_prefix()
        python = Path(os.environ.get("PGN_ACT_PYTHON", sys.executable)).absolute()
        with tempfile.TemporaryDirectory() as tmp:
            directory = Path(tmp).resolve()
            # CTest correctly uses -I. Give only the bank's offline dependencies
            # to a temporary interpreter, never the PYTHONPATH of the test parent.
            if "PGN_ACT_PYTHON" not in os.environ and os.environ.get("PGN_ACT_DEPS"):
                deps = Path(os.environ["PGN_ACT_DEPS"]).resolve(strict=True)
                root = directory / "venv"
                venv.EnvBuilder(with_pip=False).create(root)
                python = root / ("Scripts/python.exe" if os.name == "nt" else "bin/python")
                lib = Path(subprocess.check_output(
                    [python, "-B", "-I", "-X", "utf8", "-c",
                     "import sysconfig;print(sysconfig.get_path('purelib'))"], encoding="utf-8").strip())
                self.assertTrue(lib.resolve().is_relative_to(root))
                (lib / "pgn-test-dependencies.pth").write_text(str(deps) + "\n", encoding="utf-8")
            env = dict(os.environ, PATH=str(prefix/"bin") + os.pathsep + os.environ["PATH"],
                       TEMP=str(directory), TMP=str(directory), TMPDIR=str(directory),
                       CMAKE_BUILD_PARALLEL_LEVEL="1", CTEST_PARALLEL_LEVEL="1")
            def run(args, timeout=300):
                if args[0] in ("cmake", "ctest"):
                    executable = shutil.which(args[0], path=env["PATH"])
                    self.assertTrue(executable, f"Missing required tool: {args[0]}")
                    args = [executable, *args[1:]]
                result = subprocess.run(args, cwd=directory, env=env, stdout=subprocess.PIPE,
                                        stderr=subprocess.STDOUT, text=True, encoding="utf-8",
                                        errors="replace", timeout=timeout)
                self.assertEqual(result.returncode, 0, result.stdout[-3000:])
                return result.stdout
            # A missing optional dependency must not turn a partial campaign green.
            run([python, "-B", "-I", "-X", "utf8", "-c", "import tuf, securesystemslib, cryptography"])
            configure = ["cmake", "-S", ROOT, "-B", directory, f"-DPython3_EXECUTABLE={python}"]
            if os.environ.get("PGN_QT_PREFIX"):
                configure.append(f"-DCMAKE_PREFIX_PATH={prefix}")
            if shutil.which("ninja", path=env["PATH"]):
                configure += ["-G", "Ninja"]
            run(configure)
            command = ["ctest", "--test-dir", directory, "-R", PATTERN]
            tests = json.loads(run(command + ["--show-only=json-v1"]))["tests"]
            check_manifest(tests, python)
            damaged = deepcopy(tests)
            del damaged[0]["command"][2]
            disabled = deepcopy(tests)
            disabled[0].setdefault("properties", []).append({"name": "DISABLED", "value": True})
            for bad in (tests[:-1], damaged, disabled):
                with self.assertRaises(AssertionError):
                    check_manifest(bad, python)
            junit = directory / "selected.xml"
            extra = ["--test-output-size-passed", "524288"] if "--test-output-size-passed" in run(["ctest", "--help"]) else []
            if not extra:
                (directory / "CTestCustom.cmake").write_text(
                    "set(CTEST_CUSTOM_MAXIMUM_PASSED_TEST_OUTPUT_SIZE 524288)\n", encoding="utf-8")
            output = run(command + ["-j", "1", "--output-on-failure", "--output-junit", junit, *extra], timeout=600)
            self.assertLess(junit.stat().st_size, 8_000_000)
            suite = ElementTree.parse(junit).getroot()
            count = check_junit(suite)
            suite.find("testcase").set("status", "notrun")
            with self.assertRaises(AssertionError):
                check_junit(suite)
            print(f"ACT OK {len(tests)} CTest suites, {count} unittest cases, no skips", flush=True)


if __name__ == "__main__":
    unittest.main()
