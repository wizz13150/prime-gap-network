"""Replay the actual Core checks over simulated fact/ledger objects, never a daemon."""
from pathlib import Path
import subprocess
import tempfile
import incident_native as native
from incident_ranges import TICKETS, exp, observed_pairs


def part(file, first, beyond):
    text = (native.CORE/'pgn'/file).read_text(encoding="utf-8")
    a = text.index(first)
    return text[a:text.index(beyond, a)]


def probe():
    # Opaque keys stand in for the fact database, not for eligibility. The real
    # ticket_subject has already distinguished the two signed reports in Python.
    # No signature, hash value, or block validation claim is based on this adapter.
    src = r'''
#include <pgn/ticket_atlas_projection.h>
#include <pgn/hourly_gold_target.h>
#include <iostream>
#include <map>
#include <set>
#include <optional>
#include <string>
#include <vector>
#include <limits>
#include <compare>
using namespace pgn;
using namespace pgn::core;
struct uint256 { unsigned n{}; bool IsNull() const {return !n;}
 auto operator<=>(const uint256&) const = default; };
struct CScript : std::string { using std::string::string; bool IsUnspendable()const{return false;} };
using CAmount=int64_t;
constexpr auto PGN_MAX_SUPPLY_ATOMIC=std::numeric_limits<CAmount>::max();
struct HashWriter { const char *tag;
 template<class T> HashWriter& operator<<(const T&) {return *this;}
 uint256 GetHash() const {return {}; }};
const char* TaggedHash(const char *v){return v;}
struct EarlyGoldAuditFact {bool batch_member; uint64_t range; uint256 report,request,leaf;};
struct CCoinsView {std::set<uint256> paid;
 bool GetPgnFact(uint256 id)const{return paid.contains(id);} };
uint256 EarlyReportAuditKey(uint256,uint256 id){return id;}
uint256 EarlyGoldAuditRangeKey(uint256,uint64_t n){return {unsigned(n)+20000};}
uint256 EarlyGoldAuditRequestKey(uint256,uint256 id){return {id.n+30000};}
uint256 EarlyTicketRangeKey(uint256,uint64_t n){return {unsigned(n)+40000};}
uint256 GoldPhysicalClaimKey(uint256,uint64_t n){return {unsigned(n)+50000};}
struct NativeAuditJob { enum Stage {Passed}; Stage stage=Passed; int passed_height;
 int attempt=0; std::string reveal; CScript actor; };
struct Row { std::optional<int> details_root{1}; bool compact_gold_proof=true;
 struct {struct {uint256 root;} commitment;} report;
 std::array<std::optional<NativeAuditJob>,2> jobs; };
using NativeAuditLedger=std::map<uint256,Row>;
struct CTxOut {CAmount value; CScript actor;};
struct CBlockIndex {int64_t median; int64_t GetMedianTimePast()const{return median;}};
void RequireAudit(bool ok,const char* why){if(!ok)throw std::runtime_error(why);}
'''
    src += part("native_compact_gold_early_facts.h","inline bool TicketRangeTaken","// unique_tickets: UniqueTicketsActive")
    src += part("native_compact_gold_early_facts.h","inline bool CheckEarlyGoldAuditFacts","inline bool AppendEarlyGoldAuditFacts")
    src += part("gold_epoch_policy.h","inline std::optional<CAmount> QuoteAuditPotRange","\n}")
    src += '\n}\n'
    src += part("native_audit_settlement.h","template<typename Visitor> inline void VisitAuditSettlementTasks",
                "template<class LoadLedger>")
    src += part("gold_hourly_target.h","inline constexpr discussion::HourlyCalibration Model","/** Minimum target")
    src += '\nint main(int argc,char**){const bool unique=argc>1;const int pay_seconds=7*86400;\n'
    src += "const auto AuditPayPeriod=[](int64_t median_time,int64_t pay_seconds){" + part(
        "native_audit_settlement.h","return (median_time - 345600)","}\n") + "};\n"
    src += part("native_audit_settlement.h","const auto period=[&]","const auto now=period")
    src += r'''
 const int64_t monday=345600+pay_seconds;
 if(period({monday-1})+1!=period({monday}))return 2;
 int ticket,h1,h2,left,right;
 std::vector<std::array<int,5>> events;
 while(std::cin>>ticket>>h1>>h2>>left>>right)events.push_back({ticket,h1,h2,left,right});
 if(events.empty()) return 3;
 // Rows sharing a physical range share the request but may have different audit subjects.
 for(int mode=0;mode<5;mode++){
    CCoinsView view;
    NativeAuditLedger ledger;
    std::vector<int> atlas;
    for(const auto &[num,a,b,owner1,owner2]:events){
        const unsigned n=num;
        // A subject is identified by the request and its owner. The two
        // synthetic audit payees below are independent of these four owners.
        auto member=[&](unsigned owner){
            const unsigned id=4*n+owner;
            return EarlyGoldAuditFact{true,n-1,{id},{n},{id}};
        };
        auto first=member(owner1), second=member(owner2);
        auto accept=[&](auto fact,int h,bool rival){
            view.paid.insert(fact.leaf);
            if(unique)view.paid.insert(EarlyTicketRangeKey({1},fact.range));
            atlas.push_back(num);
            for(unsigned slot=0;slot<2;slot++){
                auto &job=ledger[fact.leaf].jobs[slot];
                job.emplace();
                job->passed_height=h;
                job->actor=rival ? "second" : "first";
            }
        };
        if(mode==2)std::swap(first,second);
        if(mode==3 && CheckEarlyGoldAuditFacts(view,{1},std::array{first,second},unique)){
            accept(first,a,false); accept(second,a,true); continue;
        }
        if(!CheckEarlyGoldAuditFacts(view,{1},std::array{first},unique))return 4;
        accept(first,a,false);
        if((mode==1||mode==2)&&CheckEarlyGoldAuditFacts(view,{1},std::array{second},unique))accept(second,b,true);
    }
    std::sort(atlas.begin(),atlas.end());
    TicketAtlasProjection p(0,200000,8);
    for(auto number:atlas)p.AddCovered(number-1,number,AtlasStage::Passed);
    // H338 separates the two samples even though every row is in the H420 quote.
    const auto through338=AuditSettlementTaskCommitment(ledger,0,338).first;
    const auto quote=GroupAuditEntitlements(ledger,0,420,1250000001);
    CAmount mine=0,rival=0;
    for(auto out:quote.recipients)(out.actor=="first"?mine:rival)+=out.value;
    const auto replay=GroupAuditEntitlements(ledger,420,421,0);
    // Compare the same observation window with and without repeated receipts.
    std::array<Batch,1> batches{Batch{monday-3900,monday-300,ledger.size()}};
    std::cout<<p.AllAssignments()<<" "<<p.OverlappingAssignments()<<" "<<ledger.size()<<" "
      <<quote.tasks<<" "<<mine<<" "<<rival<<" "<<replay.tasks<<" "<<Target(monday,batches,275).value()
      <<" "<<through338<<"\n";
 }
}
'''
    return src


def replay_cases(cases, unique=False):
    """unique: the Core rule that settles one ticket report per range (off on every chain today)."""
    results = {}
    with tempfile.TemporaryDirectory() as d:
        source = Path(d)/'facts.cpp'
        source.write_text(probe(), encoding='utf-8')
        exe, env = native.build(source, Path(d))
        for label, pairs in cases.items():
            owners = sorted({s for _, _, _, x, y in pairs for s in (x, y)})
            if len(owners) > 4:
                raise ValueError('Too many owners for the opaque subject encoding')
            payload = ''.join(f"{n} {a} {b} {owners.index(x)} {owners.index(y)}\n"
                              for n, a, b, x, y in pairs)
            rows = subprocess.check_output([exe, *(['unique'] if unique else [])], cwd=d, env=env, input=payload, text=True, timeout=30)
            uniform, forward, reverse, same_block, rollback = [tuple(map(int, x.split())) for x in rows.splitlines()]
            results[label] = uniform, forward, reverse, same_block, rollback
    return results


def cases():
    return dict(M12=tuple((n, a, b, exp.ALICE, exp.BOB) for n, a, b, _ in history(TICKETS)),
                H487=observed_pairs())


def history(tickets):
    # Synthetic heights for the unlisted members, respecting M12's recorded bounds.
    for i, t in enumerate(tickets):
        if t in (9,50,1087):
            a,b = {9:(23,66),50:(5,67),1087:(312,368)}[t]
        elif t <= 964:
            a,b = 239+i,337+i%2
        else:
            a,b = 298+i%14,329+i
        yield t,a,b,True
