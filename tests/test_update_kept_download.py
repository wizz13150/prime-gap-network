"""Restart and install uses exactly the verified download the user saw.

Real reference-TUF metadata and signatures through the helper's JSON
interface. Inert fixtures only: no process is drained or started.
"""
from copy import deepcopy
from datetime import datetime,timedelta,timezone
from pathlib import Path
from types import SimpleNamespace
from unittest.mock import patch
import json,sys,unittest
P=Path(__file__).resolve().parents[1];sys.path[:0]=[str(P/'tools'),str(P/'src/update'),str(P/'tests')]
from tuf.api.exceptions import DownloadError
from tuf.ngclient.fetcher import FetcherInterface
import horizon_update_cli as cli
import stage_component_bundle as stage
import test_component_install as installs
import test_authenticated_updates as fixtures
from horizon_update_client import digest


class Offline(FetcherInterface):
 """A computer without a connection."""
 def __init__(self):self.urls=[]
 def _fetch(self,url):
  self.urls.append(url)
  raise DownloadError('Fixture computer is offline')


class Lifecycle:
 events=[]
 def __init__(self,*args):Lifecycle.events.append('drain-owner')
 def drain(self):return True
 def start_and_verify(self,path):Lifecycle.events.append(('started',str(path)));return True
 def restore_previous(self,*args):raise AssertionError('Unexpected restore')
 def close(self):pass


class KeptDownloadTests(unittest.TestCase):
 def setUp(self):
  self.fixture=fixtures.UpdateTests();self.fixture.setUp();self.addCleanup(self.fixture.tearDown);f=self.fixture
  self.base=installs.InstallTests();self.base.setUp();self.addCleanup(self.base.tearDown)
  self.repositories={'testnet':dict(root=f.bootstrap.decode(),root_sha256=digest(f.bootstrap),genesis_hash='5'*64,
      compatibility_set='qa.cohort',metadata_url=f.base,targets_url=f.target)}
  context=deepcopy(f.context);context['installed']=deepcopy(self.base.context['installed'])
  self.store=f.root/'installation-store'
  self.request=dict(schema='PGN_UPDATE_REQUEST_V1',action='prepare_install',context=context,selected=['cpu'],
      cache=str(f.root/'cli-cache'),base_cohort=str(self.base.base),installation_store=str(self.store))
  component=f.manifest['components'][0]
  component['primary']='payload/cpu/EngineRuntime/cpu/horizon-cpu-controller.exe'
  component['files'][0]['path']=component['primary'];component['abi']='qa.1'
  f.publish()
  Lifecycle.events=[]
  self.zips=[];fetch=f.transport._fetch
  def counted(url):
   if url.endswith('.zip'):self.zips.append(url)
   yield from fetch(url)
  f.transport._fetch=counted

 def run_request(self,request,fetcher):
  return cli.run(request,repositories=self.repositories,fetcher=fetcher,lifecycle_factory=Lifecycle)

 def prepared(self):
  result=self.run_request(self.request,self.fixture.transport)
  self.assertEqual(len(self.zips),1)
  return result['candidate']

 def install_request(self,candidate):
  return dict(self.request,action='install',activation={'fixture':'owned-lifecycle'},
      prepared={key:candidate[key] for key in ('cohort','inventory_sha256','sequence')})

 def publish_newer(self):
  f=self.fixture;f.manifest['sequence']=3;f.manifest['components'][0]['version']='1.0.1';f.publish(version=2)

 def current(self):
  return json.loads((self.store/'current.json').read_bytes())

 def test_install_needs_no_network_after_a_verified_download(self):
  candidate=self.prepared();offline=Offline()
  result=self.run_request(self.install_request(candidate),offline)
  self.assertTrue(result['installation_committed'])
  self.assertEqual(offline.urls,[],'Restart and install contacted the server')
  self.assertEqual(self.current()['cohort'],candidate['cohort'])
  self.assertEqual(Lifecycle.events[-1],('started',candidate['cohort']))

 def test_a_newer_publication_seen_by_a_check_is_not_installed_instead(self):
  candidate=self.prepared()
  self.publish_newer()
  # The 10-minute background check stores the newer signed metadata.
  check={k:v for k,v in self.request.items() if k not in ('base_cohort','installation_store')}
  check=self.run_request(dict(check,action='check'),self.fixture.transport)
  self.assertEqual(check['sequence'],3)
  result=self.run_request(self.install_request(candidate),Offline())
  self.assertTrue(result['installation_committed'])
  self.assertEqual((self.current()['cohort'],self.current()['sequence']),(candidate['cohort'],2))
  self.assertEqual(len(self.zips),1,'The newer package was downloaded')

 def test_without_the_kept_download_a_newer_release_stops_with_a_clear_message(self):
  candidate=self.prepared()
  for path in (self.store/'prepared').iterdir():path.unlink()
  self.publish_newer()
  with self.assertRaisesRegex(ValueError,'newer update was published.*Check for updates again'):
   self.run_request(self.install_request(candidate),self.fixture.transport)
  self.assertEqual(len(self.zips),1,'A release the user had not seen was downloaded')
  self.assertEqual(Lifecycle.events,[]);self.assertEqual(self.current()['cohort'],str(self.base.base))

 def test_without_the_kept_download_the_same_release_is_fetched_again(self):
  candidate=self.prepared()
  for path in (self.store/'prepared').iterdir():path.unlink()
  result=self.run_request(self.install_request(candidate),self.fixture.transport)
  self.assertTrue(result['installation_committed']);self.assertEqual(self.current()['cohort'],candidate['cohort'])

 def test_expired_signed_metadata_is_never_used_offline(self):
  candidate=self.prepared()
  import tuf.ngclient._internal.trusted_metadata_set as trusted
  later=datetime.now(timezone.utc)+timedelta(days=3)
  clock=SimpleNamespace(datetime=SimpleNamespace(now=lambda zone:later),timezone=timezone)
  offline=Offline()
  with patch.object(trusted,'datetime',clock):
   with self.assertRaises(DownloadError):self.run_request(self.install_request(candidate),offline)
  self.assertTrue(offline.urls,'Expired evidence was accepted without an online check')
  self.assertEqual(Lifecycle.events,[]);self.assertEqual(self.current()['cohort'],str(self.base.base))

 def test_altered_kept_release_files_are_refused(self):
  candidate=self.prepared()
  evidence,=(self.store/'prepared').glob('*.release.json')
  value=json.loads(evidence.read_bytes())
  value['catalog']=value['catalog'].replace('"1.0.0"','"9.0.0"');self.assertIn('9.0.0',value['catalog'])
  evidence.write_text(json.dumps(value))
  offline=Offline()
  with self.assertRaises(DownloadError):self.run_request(self.install_request(candidate),offline)
  self.assertTrue(offline.urls);self.assertEqual(Lifecycle.events,[])
  self.assertEqual(self.current()['cohort'],str(self.base.base))

 def test_a_different_prepared_identity_is_not_installed(self):
  candidate=self.prepared()
  request=self.install_request(candidate);request['prepared']['sequence']=7
  with self.assertRaisesRegex(ValueError,'newer update was published'):
   self.run_request(request,self.fixture.transport)
  self.assertEqual(Lifecycle.events,[])
  request['prepared']=dict(request['prepared'],extra=True)
  with self.assertRaisesRegex(ValueError,'Unexpected metadata fields'):
   self.run_request(request,self.fixture.transport)

 def test_kept_release_files_leave_with_their_preparation(self):
  candidate=self.prepared()
  self.assertEqual(len(list((self.store/'prepared').glob('*.release.json'))),1)
  self.run_request(self.install_request(candidate),Offline())
  # The committed selection retires the preparation and its release files.
  import horizon_component_install as install
  store=install.CohortStore(self.store,self.request['context'],stage.context_from_bytes(
      json.dumps(self.request['context'],sort_keys=True,separators=(',',':')).encode())[1])
  store._retention_roots(store.current())
  self.assertEqual(list((self.store/'prepared').iterdir()),[])


if __name__=='__main__':unittest.main()
