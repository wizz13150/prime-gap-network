"""H318. Replay the membership RPC projection against two Core ledger snapshots."""
from pathlib import Path
import subprocess
import tempfile
import unittest

from incident_native import CORE, build


class AdmittedVersusMining(unittest.TestCase):
    def test_same_reporters_distinct_admission_modes(self):
        rpc = (CORE / 'rpc/pgn_native.cpp').read_text(encoding="utf-8")
        start = rpc.index('out.pushKV("total",', rpc.index('RPCMethod getpgnparticipants('))
        end = rpc.index('return out;', start)
        # Stub the ledger and UniValue serialization. The selected rows, total,
        # audit flag and label all come directly from the RPC implementation.
        source = r"""
#include <cassert>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>
using Bytes = std::string;
Bytes HexStr(const Bytes& value){return value;}
struct Id{ std::string s; std::string GetHex() const {return s;} };
struct NativeAuditMembership { Id operator_id; bool may_audit; };
struct Ledger {
    std::vector<Bytes> reports;
    std::map<Bytes,NativeAuditMembership> participants;
    bool public_admission;
    Bytes authority;
    Id authority_request;
};
struct UniValue {
    enum Kind {VOBJ,VARR};
    explicit UniValue(Kind) {}
    uint64_t total=0;
    bool may_audit=false;
    std::map<std::string,std::string> strings;
    std::vector<UniValue> rows;
    void pushKV(std::string k, const std::string& value){strings[k]=value;}
    void pushKV(std::string k, const char* value){strings[k]=value;}
    void pushKV(std::string, bool value){may_audit=value;}
    void pushKV(std::string, uint64_t value){total=value;}
    void pushKV(std::string, const UniValue& value){rows=value.rows;}
    void push_back(const UniValue& row){rows.push_back(row);}
    size_t size()const{return rows.size();}
};
UniValue read(const Ledger* ledger,std::optional<Bytes> selected={}) {
    int64_t offset=0,limit=100;
    UniValue out{UniValue::VOBJ};
""" + rpc[start:end] + r"""
    return out;
}
int main(){
    const std::vector<Bytes> authors={"owner1","owner2"};
    Ledger registered{authors, {}, false}, open{authors, {}, true};
    for(auto author:authors) registered.participants.emplace(author,NativeAuditMembership{Id{author},true});
    auto a=read(&registered), b=read(&open);
    assert(registered.reports==open.reports && !open.reports.empty());
    assert(a.total==2 && a.size()==2 && a.strings.at("admission_mode")=="registered");
    assert(b.total==0 && !b.size() && b.strings.at("admission_mode")=="open");
    assert(!read(&open,"owner2").size());
    auto one=read(&registered,"owner2");
    assert(one.size()==1 && one.rows[0].strings.at("signing_script")=="owner2");
}
"""
        with tempfile.TemporaryDirectory() as folder:
            unit = Path(folder) / 'members.cpp'
            unit.write_text(source, encoding="utf-8")
            exe, env = build(unit, Path(folder))
            subprocess.run([exe], cwd=folder, env=env, check=True, timeout=20)
