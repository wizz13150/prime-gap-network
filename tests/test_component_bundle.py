"""Publisher payload filtering; inert code only, strict client rules retained."""
from pathlib import Path
import hashlib,json,sys,tempfile,unittest,zipfile
P=Path(__file__).resolve().parents[1];sys.path[:0]=[str(P/'tools'),str(P/'src/update'),str(P/'tests')]
import build_component_bundle as builder
import generate_component_manifest as component
import stage_component_bundle as stage
from test_component_staging import pe
from incident_updates_packages import build_records

class ComponentBundleTests(unittest.TestCase):
 def setUp(self):
  self.temp=tempfile.TemporaryDirectory();self.root=Path(self.temp.name);self.code=self.root/'code';self.code.mkdir();(self.code/'PGN-Horizon.exe').write_bytes(pe())
  self.marker='UpdateRuntime/_internal/cryptography-50.0.2.dist-info/REQUESTED';f=self.code/self.marker;f.parent.mkdir(parents=True);f.write_bytes(b'')
  self.context=self.root/'context.json';self.context.write_text(json.dumps(dict(schema='PGN_COMPONENT_STAGE_CONTEXT_V1',network='testnet',genesis_hash='5'*64,platform='windows-x86_64',compatibility_set='qa.cohort',minimum_sequence=1,installed=[dict(id='ui',version='1.0',abi='qa.1')],protected_roots=[str(self.code)])))
 def evidence(self, version):
  return build_records(self.root, "5"*64, version, pe(), b"inert Ubuntu fixture")
 def tearDown(self):self.temp.cleanup()
 def manifest(self,files):
  value=component.build(dict(release_version='1.0',network='testnet',published=False,components=[dict(id='ui',version='1.0',root=str(self.code),files=files)]));(self.code/'components.json').write_text(json.dumps(value))
 def test_invalid_versions_fail_before_opening_payload(self):
  self.manifest(['PGN-Horizon.exe'])
  (self.code/'PGN-Horizon.exe').unlink()
  inventory=self.code/'components.json'
  valid=json.loads(inventory.read_bytes())
  for release,component_version in [('2.qa','2.0'),('2.0','2.qa')]:
   with self.subTest(release=release,component_version=component_version):
    valid['components'][0]['version']=component_version
    inventory.write_text(json.dumps(valid))
    with self.assertRaisesRegex(stage.StageError,'Explicit numeric component version required'):
     builder.build(self.code,self.context,self.root/'bundle.zip',2,release,'qa.1')
    self.assertFalse((self.root/'bundle.zip').exists())
 def test_only_known_empty_installer_marker_is_omitted(self):
  self.manifest(['PGN-Horizon.exe',self.marker]);r=builder.build(self.code,self.context,self.root/'bundle.zip',2,'1.0','qa.1',ui_release=self.evidence('1.0'))
  self.assertEqual(r['files'],1);self.assertEqual(r['omitted_optional_installer_metadata'],[self.marker]);self.assertTrue(r['privacy']['PASS'])
  with zipfile.ZipFile(self.root/'bundle.zip')as z:self.assertEqual(set(z.namelist()),{'component-bundle.json','payload/ui/PGN-Horizon.exe'})
 def test_other_empty_code_is_still_refused(self):
  (self.code/'empty.dll').write_bytes(b'');self.manifest(['PGN-Horizon.exe',self.marker,'empty.dll'])
  with self.assertRaisesRegex(ValueError,'Invalid file declaration'):builder.build(self.code,self.context,self.root/'bundle.zip',2,'1.0','qa.1')
  self.assertFalse((self.root/'bundle.zip').exists())
 def test_core_update_brings_compatible_ui_without_cyclic_dependencies(self):
  core=self.code/'Core';core.mkdir();(core/'pgn-core.exe').write_bytes(pe())
  image=pe();descriptor=dict(schema='PGN_CORE_BUNDLE_V1',deployment=dict(product='PGN Core',genesis_hash='5'*64,executable='pgn-core.exe',executable_sha256=hashlib.sha256(image).hexdigest()),files=[dict(path='pgn-core.exe',bytes=len(image),sha256=hashlib.sha256(image).hexdigest())]);(core/'core-template.json').write_text(json.dumps(descriptor))
  value=component.build(dict(release_version='2.0',network='testnet',published=False,components=[
   dict(id='ui',version='2.0',root=str(self.code),files=['PGN-Horizon.exe',self.marker]),
   dict(id='core',version='2.0',root=str(core),files=['pgn-core.exe','core-template.json'])]))
  (self.code/'components.json').write_text(json.dumps(value))
  archive=self.root/'bundle.zip';builder.build(self.code,self.context,archive,2,'2.0','qa.1',ui_release=self.evidence('2.0'))
  context,_=stage.context_from_bytes(self.context.read_bytes())
  with zipfile.ZipFile(archive)as z:raw=z.read('component-bundle.json')
  self.assertEqual(stage._manifest(raw,context,['core'])[3],['core','ui'])
  self.assertEqual(stage._manifest(raw,context,['ui'])[3],['ui'])
  context['installed']=[dict(id='ui',version='2.0',abi='qa.1')]
  self.assertEqual(stage._manifest(raw,context,['core'])[3],['core'])
  self.assertEqual(stage._manifest(raw,context,['core','ui'])[3],['core','ui'])
 def deployment(self):
  helper=self.code/'UpdateRuntime/horizon-updater.exe';helper.write_bytes(pe())
  value=dict(schema='PGN_UPDATE_DEPLOYMENT_V1',network='testnet',genesis_hash='5'*64,
   compatibility_set='qa.cohort',abi='qa.1',helper='UpdateRuntime/horizon-updater.exe',
   sha256=hashlib.sha256(helper.read_bytes()).hexdigest(),owned_update_protocol=1)
  return helper,value
 def test_missing_deployment_is_rejected_before_publication(self):
  helper,_=self.deployment();self.manifest(['PGN-Horizon.exe',self.marker,'UpdateRuntime/horizon-updater.exe'])
  with self.assertRaisesRegex(ValueError,'without its deployment.json'):
   builder.build(self.code,self.context,self.root/'bundle.zip',2,'1.0','qa.1')
  self.assertFalse((self.root/'bundle.zip').exists())
 def test_deployment_survives_actual_archive(self):
  _,value=self.deployment()
  context=json.loads(self.context.read_bytes())
  for edition in (None, 'cli', 'headless'):
   with self.subTest(edition=edition):
    fields={} if edition is None else dict(edition=edition)
    raw=json.dumps(dict(value,**fields)).encode()
    (self.code/stage.DEPLOYMENT_DESCRIPTOR).write_bytes(raw)
    self.context.write_text(json.dumps(dict(context,**fields)))
    self.manifest(['PGN-Horizon.exe',self.marker,'UpdateRuntime/horizon-updater.exe',stage.DEPLOYMENT_DESCRIPTOR])
    bundle=self.root/f'bundle-{edition}.zip'
    builder.build(self.code,self.context,bundle,2,'1.0','qa.1',ui_release=self.evidence('1.0'))
    with zipfile.ZipFile(bundle)as z:
     self.assertEqual(z.read(stage.UI_DEPLOYMENT_PATH),raw)
 def test_deployment_requires_the_exact_context_edition(self):
  _,value=self.deployment()
  context=json.loads(self.context.read_bytes())
  paths={'UpdateRuntime/horizon-updater.exe',stage.DEPLOYMENT_DESCRIPTOR}
  for fields in (dict(edition='cli'),dict(edition='headless'),dict(edition='window'),dict(edition=''),dict(edition=None)):
   with self.subTest(fields=fields):
    (self.code/stage.DEPLOYMENT_DESCRIPTOR).write_text(json.dumps(dict(value,**fields)))
    with self.assertRaisesRegex(stage.StageError,'edition'):
     builder.validate_update_deployment(self.code,paths,context,'qa.1')
  (self.code/stage.DEPLOYMENT_DESCRIPTOR).write_text(json.dumps(value))
  with self.assertRaisesRegex(stage.StageError,'expected cli, found window'):
   builder.validate_update_deployment(self.code,paths,dict(context,edition='cli'),'qa.1')
 def test_deployment_must_bind_actual_helper_and_network(self):
  helper,value=self.deployment();context=json.loads(self.context.read_bytes())
  for field,replacement in [('sha256','0'*64),('genesis_hash','6'*64),('abi','other.1'),('network','main')]:
   changed=dict(value,**{field:replacement});(self.code/'UpdateRuntime/deployment.json').write_text(json.dumps(changed))
   with self.assertRaises(ValueError):builder.validate_update_deployment(self.code,{'UpdateRuntime/horizon-updater.exe','UpdateRuntime/deployment.json'},context,'qa.1')
 def test_all_four_qualified_profile_sidecars_are_code_resources(self):
  for arch in (86,120):
   for profile in (8,16,32,64):
    stage._code_path(f'payload/gpu/EngineRuntime/bin/prime-gap-worker-sm{arch}-k{profile}.exe.module.json','gpu')
  for name in ('prime-gap-worker-sm86-k128.exe.module.json','prime-gap-worker-sm99-k64.exe.module.json','private.json'):
   with self.assertRaises(stage.StageError):stage._code_path('payload/gpu/EngineRuntime/bin/'+name,'gpu')
 def test_managed_network_host_requires_its_matching_bootstrap(self):
  context=json.loads(self.context.read_bytes());host=builder.PRIMARY['gpu'];paths={host}
  with self.assertRaisesRegex(ValueError,'missing bootstrap.json'):builder.validate_network_bootstrap(self.code,paths,context)
  name='EngineRuntime/network/bootstrap.json';file=self.code/name;file.parent.mkdir(parents=True);paths.add(name)
  file.write_text(json.dumps(dict(schema='PGN_TESTNET_BOOTSTRAP_V1',genesis='6'*64)))
  with self.assertRaisesRegex(ValueError,'different network'):builder.validate_network_bootstrap(self.code,paths,context)
  value=dict(schema='PGN_TESTNET_BOOTSTRAP_V1',genesis=context['genesis_hash'])
  for extra in ({},dict(checkpoint=dict(height=0,hash='1'*64)),dict(checkpoint=dict(height=True,hash='1'*64))):
   file.write_text(json.dumps(dict(value,**extra)))
   with self.assertRaisesRegex(ValueError,'checkpoint'):builder.validate_network_bootstrap(self.code,paths,context)
  file.write_text(json.dumps(dict(value,checkpoint=dict(height=1,hash='1'*64))))
  builder.validate_network_bootstrap(self.code,paths,context)
if __name__=='__main__':unittest.main()
