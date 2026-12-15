"""H318. Compile the exact RPC rating predicate and production selection template."""
from pathlib import Path
import subprocess
import tempfile
import unittest

from incident_native import CORE, build


class AuditActivity(unittest.TestCase):
    def test_settled_active_watched_and_recent_at_h318(self):
        rpc = (CORE / 'rpc/pgn_native.cpp').read_text(encoding="utf-8")
        start = rpc.index("const bool rebase=", rpc.index("RPCMethod getpgnauditactivity("))
        end = rpc.index("UniValue rows", start)
        # Core is a frozen ledger. Jobs have no expired assignment in this sample.
        source = r"""
#include <pgn/audit_activity_selection.h>
#include <cassert>
#include <map>
#include <optional>
using namespace pgn::core;
struct NativeAuditJob {
    enum Stage {Assigned, Committed, Passed} stage;
    int issued, passed_height;
};
struct NativeReportAudit { std::vector<std::optional<NativeAuditJob>> jobs; };
struct Tip { int nHeight=318; int GetMedianTimePast() const { return 0; } };
bool NativeAuditAssignmentExpired(const NativeAuditJob&, int, int) { return false; }
int main() {
    std::map<int,NativeReportAudit> state;
    NativeAuditJob passed{NativeAuditJob::Passed, 316, 318};
    for (int n=1;n<=1021;n++) state[n].jobs={passed,passed};
    const auto* ledger=&state;
    Tip tip;
    const int limit=100;
    auto read = [&](int after, const std::vector<int>& watched){
""" + rpc[start:end] + r"""
        return std::pair{selected,passed_since};
    };
    for (int after: {0,318}) {
        auto [visible,increment]=read(after,{});
        assert(visible.requests.empty() && !visible.active_jobs && !increment);
    }
    auto [before,count]=read(317,{});
    assert(before.recent_reports==1021 && before.requests.size()==100 && count==2042);
    state[1022].jobs={NativeAuditJob{NativeAuditJob::Committed,318,0},
                      NativeAuditJob{NativeAuditJob::Assigned,318,0}};
    for (int after: {0,318}) {
        auto [visible,increment]=read(after,{1009,1023});
        assert(visible.requests==std::vector<int>({1009,1022}));
        assert(visible.absent==std::vector<int>({1023}));
        assert(visible.active_reports==1 && visible.active_jobs==2);
        assert(!visible.recent_reports && !increment);
        assert(ledger->at(1009).jobs.front()->stage==NativeAuditJob::Passed);
    }
}
"""
        with tempfile.TemporaryDirectory() as folder:
            unit = Path(folder) / "activity.cpp"
            unit.write_text(source, encoding="utf-8")
            exe, env = build(unit, Path(folder))
            subprocess.run([exe], cwd=folder, env=env, check=True, timeout=20)
