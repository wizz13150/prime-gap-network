"""An installation verifies each cohort as often as safety needs, and no more.

Alex, 18 Dec 2026: "it should not take that long". On ALEX the update from
Beta 133 to 134 read and hashed the 614 MB of code eight times after the click
on Install. Each remaining full verification is the last one before the code
is used: the running base under the lock that switches it, the candidate
before Horizon is closed, and the candidate again just before it is launched.
Real reference-TUF metadata and signatures; inert process fixtures.
"""
from collections import Counter
from pathlib import Path
from unittest.mock import patch
import json,sys,unittest
P=Path(__file__).resolve().parents[1];sys.path[:0]=[str(P/'tools'),str(P/'src/update'),str(P/'tests')]
import horizon_component_install as install
import horizon_runtime_preflight as preflight
import horizon_update_cli as cli
import stage_component_bundle as stage
import test_component_install as installs
import test_update_kept_download as kept


class Lifecycle:
 """Hashes what the native lifecycle hashes: the running base, then the launched code."""
 def __init__(self,store,base,activation):
  self.store=store;self.base=base
  self.base_files=store.verified_running_base(base)[1]
 def drain(self):return True
 def start_and_verify(self,path):install.inventory(path);return True
 def restore_previous(self,*args):raise AssertionError('Unexpected restore')
 def close(self):pass


class InstallPassTests(unittest.TestCase):
 setUp=kept.KeptDownloadTests.setUp
 prepared=kept.KeptDownloadTests.prepared
 install_request=kept.KeptDownloadTests.install_request
 def run_request(self,request,fetcher):
  return cli.run(request,repositories=self.repositories,fetcher=fetcher,lifecycle_factory=Lifecycle)

 def counted(self):
  passes=Counter();real=install.inventory
  def inventory(root,**options):
   passes[Path(root).name]+=1
   return real(root,**options)
  return passes,patch.object(install,'inventory',inventory)

 def store_running(self,base):
  context=self.request['context']
  digest=stage.context_from_bytes(json.dumps(context,sort_keys=True,separators=(',',':')).encode())[1]
  return install.CohortStore(self.store,context,digest,running_base=Path(base))

 def test_restart_and_install_verifies_the_base_once_and_the_candidate_twice(self):
  candidate=self.prepared()
  passes,counting=self.counted()
  with counting:
   result=self.run_request(self.install_request(candidate),kept.Offline())
  self.assertTrue(result['installation_committed'])
  self.assertEqual(result['current']['cohort'],candidate['cohort'])
  base,new=Path(self.base.base).name,Path(candidate['cohort']).name
  self.assertEqual(dict(passes),{base:1,new:2},'Full cohort verifications during Install')

 def test_the_lifecycle_scans_the_base_again_outside_activation(self):
  candidate=self.prepared()
  self.run_request(self.install_request(candidate),kept.Offline())
  store=self.store_running(candidate['cohort'])
  passes,counting=self.counted()
  with counting:store.verified_running_base(Path(candidate['cohort']))
  self.assertEqual(sum(passes.values()),1,'Outside activate() nothing is taken as already verified')

 def test_the_preflight_runs_on_the_verified_candidate_before_any_shutdown(self):
  candidate=self.prepared()
  events=[]
  def before_drain(path,verified):
   events.append(('preflight',Path(path).name,verified[2]))
  class Ordered(Lifecycle):
   def drain(self):events.append('drain');return True
  with patch.object(cli,'_native_lifecycle',lambda context:Ordered),\
       patch.object(cli,'_activate',lambda store,c,request,factory,wait:store.activate(
           c,lambda:Ordered(store,Path(request['base_cohort']),None).drain(),
           lambda path:True,lambda *a:None,writer_wait=wait,before_drain=before_drain)):
   self.run_request(self.install_request(candidate),kept.Offline())
  self.assertEqual(events,[('preflight',Path(candidate['cohort']).name,candidate['inventory_sha256']),'drain'])

 def test_a_refused_preflight_stops_nothing_and_opens_no_transaction(self):
  candidate=self.prepared()
  drained=[]
  def refuse(path,verified):raise stage.StageError('Candidate runtime loader failed before update')
  store=self.store_running(self.base.base)
  with self.assertRaisesRegex(stage.StageError,'loader failed'):
   store.activate(candidate,lambda:drained.append(1),lambda path:True,lambda *a:None,before_drain=refuse)
  self.assertEqual(drained,[])
  self.assertFalse((self.store/'transaction.json').exists())
  self.assertIsNone(store._base_verified_under_lock)

 def test_the_preflight_still_refuses_an_inventory_of_other_code(self):
  verified=({'platform':'windows-x86_64'},{},'0'*64,0)
  with patch.object(preflight,'inventory',side_effect=AssertionError('hashed again')):
   with self.assertRaisesRegex(stage.StageError,'differs from authenticated preparation'):
    preflight.candidate_runtime_preflight(Path(self.base.base),expected_inventory_sha256='1'*64,verified=verified)


class PreparationPassTests(unittest.TestCase):
 """Preparing from an owned cohort: the base is verified under the lock, then
 the new cohort links its unchanged files to that base. Only what is not that
 very file is read again."""
 setUp=installs.InstallTests.setUp
 tearDown=installs.InstallTests.tearDown
 second_generation=installs.InstallTests.second_generation

 def hashed_in_pending(self,prepare):
  names=[];real=install._digest
  def digest(path):
   if Path(path).parent.name.startswith('.pending-') or any(p.name.startswith('.pending-') for p in Path(path).parents):
    names.append(Path(path).name)
   return real(path)
  with patch.object(install,'_digest',digest):result=prepare()
  return result,names

 def test_linked_files_verified_under_the_lock_are_not_read_again(self):
  first,store,client=self.second_generation()
  everything=[row for c in install.inventory(first)[0]['components'] for row in c['files']]
  candidate,hashed=self.hashed_in_pending(lambda:store.prepare(client,['cpu']))
  second=Path(candidate['cohort'])
  linked=[name for name in (Path(r['path']).name for r in everything)
          if any(install.os.path.samefile(p,second/p.relative_to(first)) for p in first.rglob(name))]
  self.assertTrue(linked,'The fixture shares code with the base')
  self.assertFalse(set(hashed)&set(linked),'A hard link to a verified base file was hashed again')
  self.assertEqual(install.inventory(first)[2],install.inventory(second)[2])

 def test_without_hard_links_every_copied_file_is_hashed(self):
  first,store,client=self.second_generation()
  with patch.object(install.os,'link',side_effect=OSError('Filesystem does not support hardlinks')):
   candidate,hashed=self.hashed_in_pending(lambda:store.prepare(client,['cpu']))
  rows=install.inventory(Path(candidate['cohort']))[1]
  self.assertEqual(len(hashed),len(rows),'Every copied file is verified')

 def test_a_copy_that_looks_like_the_verified_file_is_still_hashed(self):
  first,store,client=self.second_generation()
  value,files,digest,_=install.inventory(first)
  copy=self.root/'copy-of-first';install.shutil.copytree(first,copy)
  row=next(r for r in files.values() if r['bytes']>0)
  target=copy/row['relative'];data=bytearray(target.read_bytes());data[-1]^=1;target.write_bytes(bytes(data))
  linked={row['relative']:(row['file'],row['sha256'])}
  with self.assertRaisesRegex(ValueError,'fingerprint differs'):install.inventory(copy,linked=linked)


if __name__=='__main__':unittest.main()
