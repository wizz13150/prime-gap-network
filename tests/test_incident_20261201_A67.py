"""A67. Actual hourly arithmetic, policy switch and historic parent selection.

The median index and authenticated receipts are fixtures. No Core or PGN
process is started. The legacy branch supplies a known 27.5 parent quote.
"""
from datetime import datetime, timezone
from pathlib import Path
import subprocess
import tempfile
import unittest

from incident_native import CORE, build

# Just the hash representation. The exact strings in the activation and the
# switch for early answers both come from the compiled production units.
HASH = """#pragma once
#include <optional>
#include <string>
struct uint256 {
    std::string hex;
    static std::optional<uint256> FromHex(std::string s) { return uint256{s}; }
    bool operator==(const uint256&) const = default;
};
"""

PROBE = r"""
#include <pgn/native_hourly_activation.cpp>
#include <pgn/hourly_consensus_quote.h>
#include <iostream>
#include <vector>
#include <numeric>
using namespace pgn::core;
using namespace pgn::discussion;
constexpr int64_t epoch = A67_EPOCH;
const auto chain=*uint256::FromHex("2a3185e952adac47d6b3859f89ebf5972bfa12ff62a5944f1d61659e2ae1d62b");
struct CBlockIndex {
    int nHeight;
    int64_t median;
    const CBlockIndex* pprev;
    const CBlockIndex* GetAncestor(int h) const {
        auto b=this;
        while(b && b->nHeight>h)b=b->pprev;
        return b && b->nHeight==h ? b : nullptr;
    }
    int64_t GetMedianTimePast() const { return median; }
};
bool IsPrivateDerivedV4Genesis(const uint256&){return false;}
A67_EARLY
struct Job {int issued;};
struct Audit {std::array<Job*,2> jobs;};
ReceiptId id(unsigned i){ReceiptId result{};result[31]=i;return result;}
void assess(const CBlockIndex* carrier, bool early, int issued, bool available) {
    Job job{issued}; Audit audit{{&job,&job}};
    A67_ANCHOR
    const auto& parent=*anchored;
    const auto hourly=ConfiguredNativeHourlyMerit(chain);
    A67_SWITCH
    struct {struct {uint32_t target_numerator,target_denominator;} evidence;} policy{};
    auto definition=&policy;
    if(hourly_active) {
        const auto hour=parent.GetMedianTimePast()/3600*3600;
        std::vector<AdmittedReturn> reports;
        for(unsigned i=0;i<6;++i)for(unsigned j=0;j<10;++j)
            reports.push_back({id(reports.size()+1),epoch-301-int64_t(i)*600,true,{}});
        const auto quote=PrepareCanonicalHourlyQuote(hour,id(1),id(2),reports,
            available?CanonicalHistory::Complete:CanonicalHistory::Unavailable,
            HourlyCalibration{24,10,1},UINT32_MAX);
        if(!quote.quote) {
            if(quote.verdict==HourlyConsensusVerdict::AwaitHistory) std::cout << "missing\n";
            return;
        }
        A67_ACTIVE
    } else {
        struct {uint32_t target_q16;} legacy{55U*32768U};
        const auto* quote=&legacy;
        A67_LEGACY
    }
    std::cout << parent.nHeight << ' ' << hourly_active << ' '
        << policy.evidence.target_numerator << '/' << policy.evidence.target_denominator << ' '
        << OpenEarlyGoldAuditAnswers(chain,parent) << '\n';
}
int main(){
    CBlockIndex before{292,epoch-1,nullptr};
    CBlockIndex switch_at{293,epoch,&before};
    CBlockIndex after{294,epoch+1,&switch_at};
    CBlockIndex later{295,epoch+7200,&after};
    assess(&later,true,293,true);
    assess(&later,true,294,true);
    assess(&later,true,295,true);
    assess(&later,false,293,true);
    assess(&later,true,294,false);
    assess(&later,true,293,true);
}
"""


def snippet(name,start,stop):
    text=(CORE/'pgn'/name).read_text(encoding="utf-8")
    a=text.index(start)
    return text[a:text.index(stop,a+len(start))]


class HourlyTransition(unittest.TestCase):
    def test_december_second_policy_and_claims_stay_with_each_ticket(self):
        epoch=int(datetime(2026,12,2,20,tzinfo=timezone.utc).timestamp())
        unit="chain_science_policy.cpp"
        source=PROBE.replace('A67_EPOCH',str(epoch))
        source=source.replace('A67_EARLY',snippet('native_compact_gold_early_scope.h',
            'inline bool OpenEarlyGoldAuditAnswers(', 'inline bool EarlyGoldAnswerAllowed('))
        source=source.replace('A67_ANCHOR',snippet('native_gold_rosette_claims.h',
            'const auto* anchored = early', 'if (!anchored'))
        source=source.replace('A67_SWITCH',snippet(unit,'const bool hourly_active=', 'std::optional<ScienceVerificationDefinition>'))
        source=source.replace('A67_ACTIVE',snippet(unit,'definition->evidence.target_numerator=quote.quote->',
            '}else if(const auto gold_rules='))
        source=source.replace('A67_LEGACY',snippet(unit,'const auto divisor=std::gcd(quote->target_q16','}'))
        with tempfile.TemporaryDirectory() as work:
            folder=Path(work)
            (folder/'uint256.h').write_text(HASH,encoding='utf-8')
            probe=folder/'historical.cpp'
            probe.write_text(source,encoding='utf-8')
            exe,env=build(probe,folder,includes=[folder])
            results=subprocess.check_output([exe],cwd=folder,env=env,timeout=30,text=True)
        self.assertEqual(results.splitlines(),[
            '292 0 55/2 0','293 1 141/5 1','294 1 141/5 1',
            '294 1 141/5 1','missing','292 0 55/2 0'])
