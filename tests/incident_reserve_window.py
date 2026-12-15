"""Build the actual native drawing window in isolation. No node, wallet or network."""
from pathlib import Path
import re
import subprocess

from incident_native import CORE, build


PGN = CORE / "pgn"
LEGACY, CURRENT = "legacy", "current"


def body(filename, start, end):
    source = (PGN / filename).read_text(encoding="utf-8")
    first = source.index(start)
    return source[first:source.index(end, first)]


class NativePlan:
    def __init__(self, folder):
        rules = (PGN / "gold_chain_rules.h").read_text(encoding="utf-8")
        constants = re.findall(r"inline constexpr uint32_t GoldSelfReservation(?:Window|Reach)\{\d+\};", rules)
        if len(constants) != 2:
            raise ValueError("Expected the native window and reach definitions")
        parts = {
            "limits": "\n".join(constants),
            "frontier": body("native_gold_self_reservation.h", "struct GoldSelfFrontier {",
                             "inline uint256 EncodeGoldSelfFrontier("),
            "qualified": body("native_report_audit.h", "inline bool NativeAuditReportQualified(",
                              "inline const char* NativeAuditOperatorAssurance("),
            "window": body("native_compact_gold_rpc.inc", "if (wants_window) {",
                           "if (!request.params[5].isNull())"),
        }
        for name, source in parts.items():
            (folder / f"r03_{name}.inc").write_text(source, encoding="utf-8")
        self.exe, self.env = build(Path(__file__).with_suffix(".cpp"), folder, includes=(folder,))

    def __call__(self, version, closed, ledger):
        # The input carries branch facts, not a pre-selected list of reservation candidates.
        lines = [f"{len(closed)}", *map(str, sorted(closed)), str(-1 if ledger is None else len(ledger))]
        lines.extend(f"{n} {int(qualified)}" for n, qualified in ledger or ())
        result = subprocess.run([self.exe, version], input="\n".join(lines) + "\n", text=True,
                                capture_output=True, check=True, timeout=15, cwd=self.exe.parent, env=self.env)
        mode, *ranges = result.stdout.split()
        return None if mode == "absent" else mode, list(map(int, ranges))
