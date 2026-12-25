"""C19. Compile the audit draw's parent selection and real hourly controller against a local index."""
from datetime import datetime, timezone
from pathlib import Path
import re
import subprocess
import tempfile
import unittest

from incident_native import build, CORE

CHAIN = """#pragma once
#include <cstdint>
struct CBlockIndex {int nHeight; const CBlockIndex* pprev;
    int64_t time; int64_t GetBlockTime() const {return time;} };
"""

PROBE = """
#include <pgn/gold_hourly_target.h>
#include <array>
#include <iostream>

namespace hg=pgn::core::hourly_gold;
enum class ReplayCacheStorage { MemoryOnly };
struct { int archive; struct {int archive;} schedule; int policy,signature; } budget;
struct { int archive; } history;
int64_t view;
template<class... T>
auto ReadChainSciencePolicy(int64_t localClock, const CBlockIndex& index, T&&...) {
    return hg::Quote(index,275U*65536U/10U,64U*65536U,[](const CBlockIndex& b) {
        return b.nHeight>120 ? 3U : 0U;
    }, false).value();
}
int main() {
    // At 18:59 the target comes from a quiet hour. At 19:00 it reflects the active hour.
    std::array<CBlockIndex,185> index{};
    for(int h=0;h<185;h++) index[h]={h,h?&index[h-1]:nullptr,1797004800+h*60};
    const auto* claimed_at=&index[180];
    const auto& tip=index[184];
    for(auto offset:{-120,120}) {
        view=index[180].time+offset;
        SELECT_TARGET
        std::cout << science.target_tenths << " " << science.proof_numerator << " "
            << science.proof_denominator << " " << ReadChainSciencePolicy(view,tip).target_tenths << "\\n";
    }
}
"""


def audit_at_boundary(source):
    draw,rpc=source.split("RPCMethod getpgngoldauditdraw()",1)
    draw=draw.split("static UniValue PgnAuditDrawOf(",1)[1]
    callback="const auto science_of="+rpc.split("const auto science_of=",1)[1]
    callback_end=callback.index("return PgnAuditDrawOf(manager,history,ranges,science_of,")
    parent="const auto* claim_parent="+draw.split("const auto* claim_parent=",1)[1]
    parent_end=parent.index("if(ranges.policy&&science.policy)")
    selection=callback[:callback_end]+parent[:parent_end]
    with tempfile.TemporaryDirectory() as work:
        folder=Path(work)
        (folder/'chain.h').write_text(CHAIN, encoding='utf-8')
        probe=folder/'date.cpp'
        probe.write_text(PROBE.replace("SELECT_TARGET",selection), encoding='utf-8')
        exe,env=build(probe,folder,includes=[folder])
        values=subprocess.check_output([exe],cwd=folder,env=env,timeout=30,text=True)
    return [list(map(int,l.split())) for l in values.splitlines()]


class ClaimTime(unittest.TestCase):
    def test_december_genesis_utc_not_future(self):
        definition=(CORE/'pgn/testnet_definition.h').read_text(encoding="utf-8")
        stamp=int(re.search(r'genesis\.nTime=(\d+);',definition)[1])
        # Beta 116 reset the active genesis to 23:00 UTC.
        self.assertEqual(datetime.fromtimestamp(stamp,timezone.utc),
                         datetime(2026, 12, 16, 23,tzinfo=timezone.utc))
        self.assertLess(stamp, datetime.now(timezone.utc).timestamp())  # a UTC hour, never a local one

    def test_audit_draw_uses_parent_even_when_hour_changes(self):
        results=audit_at_boundary((CORE/'rpc/pgn_native.cpp').read_text(encoding='utf-8'))
        self.assertEqual(len(results),2)
        self.assertEqual(results[0],results[1])
        self.assertGreater(results[0][3],275)
        self.assertEqual(results[0][:3],[275,55,2])
