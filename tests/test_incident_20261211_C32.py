"""C32. Screen a proposed source parent against two genesis-bound obligations.

A fixture, never a deployment command. The only Core calls are in-memory replies.
"""
import ast
from dataclasses import dataclass, replace
from functools import lru_cache
import json
from pathlib import Path
import sys
import tempfile
from types import SimpleNamespace
import unittest

import incident_native as native
from incident_gold_probe import probe

GOLD = native.ROOT/'src/engine/gold'
sys.path[:0] = [str(GOLD), str(native.ROOT/'src/protocol'), str(native.ROOT/'src/engine/runtime_host')]
try:
    import compact_gold_batches as batches
    from gold_chain_rules import rules_for
    from light_gateway import CoreObservationError
finally:
    del sys.path[:3]

BEFORE_RESET = '093328ec9407c5dcc8ded42988d83b83e9bb20310c7bb9ede44045299e1ef0d5'
AFTER_RESET = '61589578f155ffb8dd337592e76a11519a726e7154845296afd6a4e18180b37c'


def native_rows(read):
    def part(path, first, last):
        text = read(native.CORE/path)
        begin = text.index(first)
        return text[begin:text.index(last,begin)]

    source = r'''
#include <uint256.h>
#include <util/strencodings.h>
#include <optional>
#include <iostream>
/* TABLE */
using namespace pgn::core;
struct CBlockIndex {int nHeight; int64_t GetMedianTimePast()const{return 0;}};
struct Deployment {uint256 chain; int first_height;};
struct NativeBlockScienceBudget {std::optional<Deployment> gold_followups;};
// Compare default activation on the two public Gold testnets and an unlisted control.
bool UsesGoldTestnet(const uint256&){return true;}
namespace compact_gold_audit {
/* DECEMBER */
}
/* CODE */
int main(){
    for(const auto& id:{"HISTORICAL", "CURRENT", "UNLISTED"}){
        const auto genesis=uint256::FromHex(id).value();
        std::cout<<id<<" "<<NativeGoldFollowupsActive(genesis,CBlockIndex{72},{})
                 <<" "<<GoldChainRulesFor(genesis).report_audits_from<<"\n";
    }
}
'''
    archive = part('pgn/native_report_audit.h', 'inline bool NativeArchiveFreeGold(', 'bool ApplyNativeArchiveFreeGoldAudits(')
    activation = part('pgn/candidate_block_science.cpp', 'bool NativeGoldFollowupsActive(',
                      'std::optional<NativeCandidateReservation> ReadAuditedGoldFollowup')
    december = part('pgn/native_gold_lease_epoch.h', 'inline bool IsGoldTestnetDecember5Genesis(', '\n}\n')
    hex_check = part('util/strencodings.cpp', 'bool IsHex(std::string_view str)', '\n}\n')
    source = (source.replace('HISTORICAL', BEFORE_RESET).replace('CURRENT', AFTER_RESET)
              .replace('UNLISTED', '1'*64)
              .replace('/* TABLE */',read(native.CORE/'pgn/gold_chain_rules.h').replace('#pragma once',''))
              .replace('/* DECEMBER */',december+'\n}\n')
              .replace('/* CODE */',hex_check+'\n}\n'+archive+activation))
    return probe('incident_rollback_parent',source,[],
                 extra=[native.CORE/file for file in ('uint256.cpp','crypto/hex_base.cpp')])


def read_source(path):
    return path.read_text(encoding='utf-8')


@lru_cache(maxsize=1)
def current_rows():
    return native_rows(read_source)


def report_recovered(genesis, method, audited=True):
    head, request, subject = 'a'*64, 'b'*64, 'c'*64
    owner, root, block = '0014'+'d'*40, 'e'*64, 'f'*64

    def lookup(name, args):
        if (name, args) != ('getpgnworkview', ['audits',0,1,request]):
            raise AssertionError('Unexpected projection request')
        return dict(state=dict(bestblockhash=head),
                    reports=[dict(request_id=subject, ticket_request=request, gold=False, miner_script=owner,
                                  report_root=root, block=block, height=71, commitment_height=71,
                                  commitment_block=block)],
                    audits=[dict(request_id=subject, report_kind='ticket', ticket_request=request,
                                 audited=audited, certified_owner=owner, certified_report=root,
                                 details_root='2'*64)])
    store = batches.CompactGoldBatches.__new__(batches.CompactGoldBatches)
    store.gateway = SimpleNamespace(genesis=genesis, _call=lookup)
    result = method(store,head,request,owner)
    return result == dict(block=block, height=71, commitment_block=block, commitment_height=71,
                          report_root=root, miner_script=owner, details_root='2'*64)


def retry_without_side_data(genesis, read):
    # Exercise the actual nested template submission code without starting a gateway.
    unit = ast.parse(read(GOLD/'planned_gold_settlement.py'))
    cls = next(c for c in unit.body if isinstance(c,ast.ClassDef) and c.name=='PlannedGoldSettlement')
    submit = next(f for f in cls.body if isinstance(f,ast.FunctionDef) and f.name=='_submit')
    template = next(f for f in submit.body if isinstance(f,ast.FunctionDef) and f.name=='_gold_template')
    if not any(isinstance(c,ast.Call) and getattr(c.func,'id','')=='_gold_template' for c in ast.walk(submit)):
        return False
    helpers = [f for f in unit.body if isinstance(f,ast.FunctionDef) and f.name=='gold_template_attempts']
    ns = dict(CoreObservationError=CoreObservationError,json=json,Path=Path)
    exec(compile(ast.Module(helpers+[template], type_ignores=[]),'planned_gold_settlement.py','exec'),ns)
    parent = '3'*64
    params = ['proof',None,None,None,'claim','root','receipts','a','b','rosettes','witness',None,7]
    observed, checked = [], []

    def call(method, args):
        if method != 'getpgnscientifictemplate':
            raise AssertionError('No other operation is allowed')
        observed.append(list(args))
        if args[9] is not None or args[10] is not None:
            raise CoreObservationError('Rejected auxiliary data')
        return 'accepted'

    gateway = SimpleNamespace(genesis=genesis, _call=call, _ready_head=lambda h,reason:checked.append(h))
    with tempfile.TemporaryDirectory() as work:
        ns['self'] = SimpleNamespace(gateway=gateway,database=Path(work)/'unused')
        try:
            answer = ns['_gold_template'](parent,list(params))
        except CoreObservationError:
            return False
    return (answer=='accepted' and checked==[parent,parent] and
            observed==[params,params[:10]+[None,None,7],params[:9]+[None,None,None,7]])


@dataclass(frozen=True)
class Evidence:
    genesis: str
    native_followups: bool
    report_start: int
    owner_recovery: bool
    retry: bool

    def acceptable(self, required):
        return (required in (BEFORE_RESET,AFTER_RESET) and self.genesis==required and
                self.native_followups==1 and self.report_start==rules_for(required).report_audits_from==1 and
                self.owner_recovery and self.retry)


class RollbackParent(unittest.TestCase):
    def test_followups_and_owner_bound_recovery_on_each_genesis(self):
        rows=current_rows()
        self.assertEqual(rows['1'*64],(0,0))
        method=batches.CompactGoldBatches._confirmed_report
        for genesis in (BEFORE_RESET,AFTER_RESET):
            with self.subTest(genesis=genesis[:8]):
                self.assertFalse(report_recovered(genesis,method,audited=False))
                candidate=Evidence(genesis,*rows[genesis],report_recovered(genesis,method),
                                   retry_without_side_data(genesis,read_source))
                self.assertTrue(candidate.acceptable(genesis),candidate)
                for field in ('native_followups','owner_recovery','retry'):
                    self.assertFalse(replace(candidate,**{field:False}).acceptable(genesis))
                self.assertFalse(replace(candidate,report_start=0).acceptable(genesis))
                self.assertFalse(candidate.acceptable(AFTER_RESET if genesis==BEFORE_RESET else BEFORE_RESET))
