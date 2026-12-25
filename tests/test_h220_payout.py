"""Replay actual H220 outputs and detect an older settlement of the same ticket.

The archived prefix contains 744 receipts in uint256 byte order. Actors are renamed
by sorted script rank, preserving payout order. No real account or wallet is needed.
"""
from collections import Counter
import hashlib
import json
from pathlib import Path
import subprocess
import tempfile
import unittest

from incident_settlement import native, probe

DATA=Path(__file__).with_name('audit_settlement_h220.json')


def fixture():
    wire=DATA.read_bytes().replace(b'\r\n',b'\n')
    if hashlib.sha256(wire).hexdigest()!='e6f8b2b28594a8b2d03bcacff342a07a56702786863356cfd5a48de6effafaf3':
        raise ValueError('H220 evidence changed')
    return json.loads(wire)


def native_payments(folder, data):
    prefix, entry, _ = probe().partition('\nint main(')
    if not entry:
        raise ValueError('Missing settlement probe entry point')
    helper=prefix+r'''
int main(){
    int cutoff;
    CAmount pot;
    if(!(std::cin>>cutoff>>pot))return 1;
    unsigned rank=0,ticket;
    int h;
    CScript a,b;
    NativeAuditLedger all,first;
    std::map<unsigned,std::pair<int,unsigned>> earliest;
    while(std::cin>>ticket>>h>>a>>b){
        Row row;
        for(unsigned slot=0;slot<2;++slot){
            auto& job=row.jobs[slot].emplace();
            job.passed_height=h;
            job.actor=slot?b:a;
        }
        all.emplace(uint256{++rank},row);
        if(!earliest.count(ticket)||earliest.at(ticket).first>h)earliest[ticket]={h,rank};
    }
    for(const auto& [ticket,ev]:earliest)first.emplace(uint256{ev.second},all.at(uint256{ev.second}));
    for(auto ledger:{&all,&first}){
        auto group=GroupAuditEntitlements(*ledger,0,cutoff,pot);
        std::cout<<group.tasks<<" "<<group.recipients.size();
        for(const auto& out:group.recipients)std::cout<<" "<<out.actor<<" "<<out.value;
        std::cout<<"\n";
    }
}
'''
    path=folder/'h220.cpp'
    path.write_text(helper,encoding='utf8')
    exe,env=native.build(path,folder)
    body='\n'.join(' '.join(map(str,row)) for row in data['ordered'])
    payload=f"{data['cutoff']} {data['pot']}\n{body}\n"
    lines=subprocess.check_output([exe],cwd=folder,env=env,input=payload,text=True,timeout=30)
    return [list(map(int,l.split())) for l in lines.splitlines()]


class PaidWeek(unittest.TestCase):
    def test_scoped_replay_uses_the_two_passed_slots_even_for_later_assignments(self):
        data=fixture()
        self.assertEqual(data['cutoff'],218)
        self.assertEqual(len(data['ordered']),744)
        repeats={k for k,v in Counter(t for t,*_ in data['ordered']).items() if v>1}
        self.assertEqual(repeats,{9,50})
        self.assertEqual(sorted(row for row in data['ordered'] if row[0] in repeats),
                         [[9,23,1,1],[9,66,2,2],[50,5,1,1],[50,67,2,2]])
        with tempfile.TemporaryDirectory() as tmp:
            actual,first=native_payments(Path(tmp),data)
        self.assertEqual(actual[:2],[1488,4])
        self.assertEqual(first[:2],[1484,4])
        self.assertEqual(actual[2::2], [1,2,3,4])
        self.assertEqual(first[2::2],actual[2::2])
        self.assertEqual(actual[3::2],data['outputs'])
        self.assertEqual(first[3::2],[881401617252,11715296495968,734501347714,13918800539066])
        self.assertEqual(sum(data['outputs']),data['pot'])
        self.assertEqual(sum(first[3::2]),data['pot'])
        self.assertEqual(actual[5]-first[5],41759955644)
