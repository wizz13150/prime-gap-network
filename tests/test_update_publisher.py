"""Actual DPAPI role-key protection and reference-TUF client acceptance.

Everything is temporary. No production publisher key, application process,
wallet, remote request or GPU is used.
"""
from pathlib import Path
import json,os,sys,unittest
P=Path(__file__).resolve().parents[1];sys.path[:0]=[str(P/'tools'),str(P/'src/update'),str(P/'tests')]
import publish_update_metadata as publisher
from horizon_update_client import AuthenticatedUpdates,digest
from test_authenticated_updates import Transport
import test_component_install as fixtures

@unittest.skipUnless(os.name=='nt','Windows publisher DPAPI')
class PublisherTests(unittest.TestCase):
 def setUp(self):
  self.fixture=fixtures.InstallTests();self.fixture.setUp();self.root=self.fixture.root;self.keys=self.root/'publisher-private';self.bootstrap=publisher.initialize_keys(self.keys,'testnet','5'*64);self.archive=self.root/'update.zip';self.receipt=dict(manifest=self.fixture.manifest,bytes=self.archive.stat().st_size,archive_sha256=digest(self.archive.read_bytes()))
 def tearDown(self):self.fixture.tearDown()
 def test_distinct_role_keys_encrypted_at_rest_and_existing_keys_never_overwritten(self):
  store=json.loads((self.keys/'key-store.json').read_bytes());self.assertEqual(len(set(store['roles'].values())),4)
  for role in publisher.ROLES:
   encrypted=(self.keys/(role+'.dpapi')).read_bytes();self.assertNotIn(b'PRIVATE KEY',encrypted)
   signer,_=publisher._signer(self.keys,role);self.assertEqual(signer.public_key.keyid,store['roles'][role])
  with self.assertRaises(ValueError):publisher.initialize_keys(self.keys,'testnet','5'*64)
 def test_protected_key_cannot_be_opened_with_another_role_purpose(self):
  raw=(self.keys/'root.dpapi').read_bytes()
  with self.assertRaises(OSError):publisher.protected(raw,b'ANOTHER PURPOSE',True)
 def test_published_consistent_snapshot_downloads_and_stages_with_real_tuf_verification(self):
  output=self.root/'public';result=publisher.publish(self.keys,self.archive,self.receipt,output,2);self.assertFalse(result['uploaded']);self.assertFalse(result['private_key_files_exported'])
  metadata='https://updates.invalid/metadata/';targets='https://updates.invalid/targets/';transport=Transport()
  for file in (output/'metadata').iterdir():transport.files[metadata+file.name]=file.read_bytes()
  for file in (output/'targets').iterdir():transport.files[targets+file.name]=file.read_bytes()
  client=AuthenticatedUpdates(self.root/'update-client',self.bootstrap,digest(self.bootstrap),metadata,targets,self.fixture.context,self.fixture.context_sha,fetcher=transport)
  prepared=client.prepare(['cpu']);self.assertTrue(prepared['publisher_authenticated']);self.assertTrue((Path(prepared['stage'])/'payload/cpu/EngineRuntime/cpu/horizon-cpu-controller.exe').is_file())
  candidate=self.fixture.store.prepare(client,['cpu'])
  self.assertTrue(self.fixture.store.activate(candidate,lambda:True,lambda path:True,lambda *args:self.fail('Unexpected rollback')))
  self.assertEqual(self.fixture.store.current()['cohort'],candidate['cohort'])
  self.assertEqual(len(list(output.rglob('*.dpapi'))),0)
 def test_receipt_mismatch_is_refused_before_any_public_output(self):
  self.receipt['manifest']['components'][0]['version']='9.0.0'
  with self.assertRaisesRegex(ValueError,'another archive'):publisher.publish(self.keys,self.archive,self.receipt,self.root/'public',2)
  self.assertFalse((self.root/'public').exists())
 def test_memory_signing_uses_same_reference_tuf_verification_without_disk_archive(self):
  output=self.root/'memory-public';archive=self.archive.read_bytes();result=publisher.publish_in_memory(self.keys,archive,self.receipt,output,2)
  self.assertFalse(result['archive_included']);self.assertFalse(any((output/'targets').glob('*.zip')))
  metadata='https://updates.invalid/metadata/';targets='https://updates.invalid/targets/';transport=Transport()
  for file in(output/'metadata').iterdir():transport.files[metadata+file.name]=file.read_bytes()
  for file in(output/'targets').iterdir():transport.files[targets+file.name]=file.read_bytes()
  transport.files[targets+self.receipt['archive_sha256']+'.components-2.zip']=archive
  client=AuthenticatedUpdates(self.root/'memory-client',self.bootstrap,digest(self.bootstrap),metadata,targets,self.fixture.context,self.fixture.context_sha,fetcher=transport)
  prepared=client.prepare(['cpu']);self.assertTrue(prepared['publisher_authenticated'])
 def test_memory_signing_rejects_tampering_before_reserving_a_sequence(self):
  with self.assertRaisesRegex(ValueError,'size differs|fingerprint differs'):
   publisher.publish_in_memory(self.keys,self.archive.read_bytes()+b'changed',self.receipt,self.root/'bad-memory-public',2)
  self.assertFalse((self.root/'bad-memory-public').exists());self.assertFalse((self.keys/'publication-state.json').exists())
 def test_foreign_network_refused_before_any_public_output(self):
  self.receipt['manifest']['genesis_hash']='6'*64
  with self.assertRaisesRegex(ValueError,'chain differs'):publisher.publish(self.keys,self.archive,self.receipt,self.root/'public',2)
  self.assertFalse((self.root/'public').exists())
 def test_signed_metadata_version_cannot_be_reused_or_decreased(self):
  publisher.publish(self.keys,self.archive,self.receipt,self.root/'first',2)
  for version in (2,1):
   with self.assertRaisesRegex(ValueError,'already reserved'):publisher.publish(self.keys,self.archive,self.receipt,self.root/('reused-'+str(version)),version)
  result=publisher.publish(self.keys,self.archive,self.receipt,self.root/'renewed',3)
  self.assertEqual(result['metadata_version'],3);self.assertEqual(json.loads((self.keys/'publication-state.json').read_bytes())['state'],'prepared')
 def test_authenticated_other_platform_targets_survive_both_publication_directions(self):
  from datetime import datetime,timedelta,timezone
  from tuf.api.metadata import Metadata,Targets,TargetFile
  from tuf.api.serialization.json import JSONSerializer
  first=self.root/'windows-first';publisher.publish(self.keys,self.archive,self.receipt,first,2)
  raw=(first/'metadata/targets.json').read_bytes()
  kept=publisher.retained_platform_targets(self.bootstrap,raw,2,'linux-x86_64')
  self.assertEqual(set(kept),{'components.json','components-2.zip'})
  both=Metadata(Targets(version=3,expires=datetime.now(timezone.utc)+timedelta(days=1)))
  both.signed.targets.update(kept)
  for name in ('components-linux-x86_64.json','components-linux-x86_64-3.zip'):
   both.signed.targets[name]=TargetFile.from_data(name,b'linux test target',['sha256'])
  both.sign(publisher._signer(self.keys,'targets')[0]);raw=both.to_bytes(JSONSerializer(compact=True))
  kept=publisher.retained_platform_targets(self.bootstrap,raw,3,'windows-x86_64')
  self.assertEqual(set(kept),{'components-linux-x86_64.json','components-linux-x86_64-3.zip'})
  with self.assertRaisesRegex(ValueError,'current publisher version'):
   publisher.retained_platform_targets(self.bootstrap,raw,2,'windows-x86_64')
 def test_modified_previous_platform_metadata_is_not_promoted(self):
  from tuf.api.metadata import Metadata
  from tuf.api.exceptions import UnsignedMetadataError
  first=self.root/'windows-first';publisher.publish(self.keys,self.archive,self.receipt,first,2)
  previous=Metadata.from_file(str(first/'metadata/targets.json'))
  previous.signed.targets['components-2.zip'].length+=1
  with self.assertRaises(UnsignedMetadataError):
   publisher.retained_platform_targets(self.bootstrap,previous.to_bytes(),2,'linux-x86_64')
if __name__=='__main__':unittest.main()
