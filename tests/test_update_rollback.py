"""Restore previous version: the kept cohort, through the same safe switch.

Real reference-TUF metadata for the installations that precede the restore;
the restore itself is offline. Inert fixtures only: no process is drained or
started, fixture programs never run.
"""
from copy import deepcopy
from pathlib import Path
import json,os,stat,sys,unittest
P=Path(__file__).resolve().parents[1];sys.path[:0]=[str(P/'tools'),str(P/'src/update'),str(P/'tests')]
from build_component_bundle import PRIMARY
from horizon_update_client import digest
import horizon_update_cli as cli
import stage_component_bundle as stage
import test_update_kept_download as kept


class Lifecycle(kept.Lifecycle):
 healthy=True
 def start_and_verify(self,path):
  kept.Lifecycle.events.append(('started',str(path)));return Lifecycle.healthy
 def restore_previous(self,previous,failed):
  kept.Lifecycle.events.append(('restored',str(previous)));return True


class RollbackTests(unittest.TestCase):
 setUp_kept=kept.KeptDownloadTests.setUp
 prepared=kept.KeptDownloadTests.prepared
 install_request=kept.KeptDownloadTests.install_request
 current=kept.KeptDownloadTests.current

 def setUp(self):
  self.setUp_kept();Lifecycle.healthy=True
  self.assertTrue(self.run_request(self.install_request(self.prepared()),kept.Offline())['installation_committed'])
  self.first=self.current();kept.Lifecycle.events=[]

 def run_request(self,request,fetcher=None):
  return cli.run(request,repositories=self.repositories,fetcher=fetcher or kept.Offline(),lifecycle_factory=Lifecycle)

 def second_generation(self):
  """Install cpu 1.0.1 over the managed cohort; the managed one is kept."""
  f=self.fixture;f.pe+=b'cpu 1.0.1';f.manifest['sequence']=3;component=f.manifest['components'][0]
  component['version']='1.0.1';component['files'][0].update(bytes=len(f.pe),sha256=digest(f.pe));f.publish(version=2)
  request=dict(self.request,base_cohort=self.first['cohort'])
  candidate=self.run_request(request,f.transport)['candidate']
  result=self.run_request(dict(request,action='install',activation={'fixture':'owned-lifecycle'},
      prepared={key:candidate[key] for key in ('cohort','inventory_sha256','sequence')}))
  self.assertTrue(result['installation_committed'])
  self.second=self.current()
  self.assertEqual(self.second['previous']['cohort'],self.first['cohort'])
  kept.Lifecycle.events=[]

 def rollback_request(self,base):
  context=deepcopy(self.request['context'])
  return dict(schema='PGN_UPDATE_REQUEST_V1',action='rollback',context=context,cache=self.request['cache'],
      base_cohort=base,installation_store=str(self.store),activation={'fixture':'owned-lifecycle'})

 def cpu_version(self):
  value=json.loads((Path(self.current()['cohort'])/'components.json').read_bytes())
  return {c['id']:c['version'] for c in value['components']}['cpu']

 def test_the_previous_version_is_restored_and_the_floor_is_kept(self):
  self.second_generation()
  result=self.run_request(self.rollback_request(self.second['cohort']))
  self.assertEqual(result['schema'],'PGN_UPDATE_ROLLBACK_RESULT_V1')
  self.assertTrue(result['rollback_performed'] and result['installation_committed'] and result['process_control_performed'])
  self.assertEqual(kept.Lifecycle.events,['drain-owner',('started',self.first['cohort'])])
  now=self.current()
  self.assertEqual((now['cohort'],now['inventory_sha256']),(self.first['cohort'],self.first['inventory_sha256']))
  self.assertEqual(now['sequence'],3,'Restoring must not lower the anti-rollback floor')
  self.assertEqual(self.cpu_version(),'1.0.0')
  # The newer version is now the kept one: the user can return to it.
  self.assertEqual(now['previous']['cohort'],self.second['cohort'])
  self.assertTrue(self.run_request(self.rollback_request(self.first['cohort']))['rollback_performed'])
  self.assertEqual(self.current()['cohort'],self.second['cohort']);self.assertEqual(self.cpu_version(),'1.0.1')

 def test_a_previous_version_outside_the_store_is_not_offered(self):
  # The first update replaced an unpacked folder the updater does not own.
  with self.assertRaisesRegex(ValueError,'was not installed by the updater'):
   self.run_request(self.rollback_request(self.first['cohort']))
  self.assertEqual(kept.Lifecycle.events,[]);self.assertEqual(self.current(),self.first)

 def test_a_changed_previous_version_is_refused_before_anything_stops(self):
  self.second_generation()
  program=Path(self.first['cohort'])/PRIMARY['cpu']
  os.chmod(program,stat.S_IWRITE|stat.S_IREAD);program.write_bytes(program.read_bytes()+b'tampered')
  with self.assertRaisesRegex(ValueError,'changed on disk'):
   self.run_request(self.rollback_request(self.second['cohort']))
  self.assertEqual(kept.Lifecycle.events,[]);self.assertEqual(self.current(),self.second)

 def test_only_the_running_version_can_ask_for_a_restore(self):
  self.second_generation()
  with self.assertRaisesRegex(ValueError,'currently selected'):
   self.run_request(self.rollback_request(self.first['cohort']))
  self.assertEqual(kept.Lifecycle.events,[])

 def test_a_restore_that_does_not_start_puts_the_current_version_back(self):
  self.second_generation();Lifecycle.healthy=False
  result=self.run_request(self.rollback_request(self.second['cohort']))
  self.assertFalse(result['rollback_performed'] or result['installation_committed'])
  self.assertEqual(kept.Lifecycle.events,['drain-owner',('started',self.first['cohort']),('restored',self.second['cohort'])])
  self.assertEqual(self.current(),self.second)

 def test_a_restore_request_carries_no_selection(self):
  self.second_generation()
  with self.assertRaisesRegex(ValueError,'Unexpected metadata fields'):
   self.run_request(dict(self.rollback_request(self.second['cohort']),selected=['cpu']))
  self.assertEqual(kept.Lifecycle.events,[])


if __name__=='__main__':unittest.main()
