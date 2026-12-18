"""Downloads continue where they stopped; selected files are fetched once.

Real reference-TUF metadata and signatures. In-memory servers only: no
network, no process is drained or started, fixture programs never run.
"""
from contextlib import ExitStack
from pathlib import Path
from random import Random
from unittest.mock import patch
from urllib.error import HTTPError, URLError
import io,json,sys,unittest,zipfile
P=Path(__file__).resolve().parents[1];sys.path[:0]=[str(P/'tools'),str(P/'src/update'),str(P/'tests')]
from tuf.api.exceptions import DownloadError,DownloadHTTPError
from tuf.api.metadata import Metadata,Targets,Snapshot,Timestamp,MetaFile,TargetFile
from urllib3.exceptions import ProtocolError
import horizon_update_cli as cli
import horizon_update_client as client_module
import horizon_update_ranges as ranges
from build_component_bundle import PRIMARY
from horizon_update_client import digest
from test_component_staging import pe
import test_authenticated_updates as fixtures
import test_update_kept_download as kept


class RangeTransport(fixtures.Transport):
 """A server that honours byte ranges and whose connection can drop."""
 def __init__(self,shared=None):
  super().__init__();self.shared=shared;self.offsets=[];self.cut=None;self.down=False
 def _files(self):return self.shared.files if self.shared is not None else self.files
 def _fetch(self,url):
  files=self._files()
  if url not in files:raise DownloadHTTPError('Fixture target absent',404)
  yield files[url]
 def fetch_target(self,url,offset,length):
  data=self._files()[url];self.offsets.append(offset)
  if self.down:raise ProtocolError('Fixture network is down')
  if self.cut is not None:
   end,self.cut,self.down=self.cut,None,True
   yield data[offset:end]
   raise ProtocolError('Fixture connection dropped')
  yield data[offset:]


class ResumeTests(unittest.TestCase):
 def setUp(self):
  self.f=fixtures.UpdateTests();self.f.setUp();self.addCleanup(self.f.tearDown)
  self.f.transport=self.transport=RangeTransport();self.f.publish()
  self.archive_url=self.f.target+'components.zip'
  pause=patch('horizon_update_progress.time.sleep');pause.start();self.addCleanup(pause.stop)

 def interrupted_launch(self):
  self.transport.cut=100
  with self.assertRaisesRegex(DownloadError,'continues where it stopped'):
   self.f.client().prepare(['cpu'])
  self.transport.down=False
  partial,=self.f.client().targets.glob('.partial-*')
  self.assertEqual(partial.stat().st_size,100)
  return partial

 def test_an_interrupted_download_continues_on_the_next_launch(self):
  partial=self.interrupted_launch()
  self.assertEqual(self.transport.offsets,[0,100,100,100])
  self.transport.offsets.clear()
  receipt=self.f.client().prepare(['cpu'])
  self.assertEqual(self.transport.offsets,[100],'The received bytes were downloaded again')
  self.assertEqual((Path(receipt['stage'])/'payload/cpu/controller.exe').read_bytes(),self.f.pe)
  self.assertFalse(partial.exists())

 def test_a_damaged_kept_beginning_is_fetched_again_and_verified(self):
  client=self.f.client()
  client.partial_path(digest(self.transport.files[self.archive_url])).write_bytes(b'X'*100)
  receipt=client.prepare(['cpu'])
  self.assertEqual(self.transport.offsets,[100,0])
  self.assertIn('components.zip',client.cache_repairs)
  self.assertEqual((Path(receipt['stage'])/'payload/cpu/controller.exe').read_bytes(),self.f.pe)

 def test_a_check_for_updates_keeps_the_interrupted_download(self):
  partial=self.interrupted_launch()
  self.f.client().refresh(['cpu'])
  self.assertEqual(partial.stat().st_size,100)

 def test_a_newer_release_retires_the_old_interrupted_download(self):
  partial=self.interrupted_launch()
  f=self.f;f.pe+=b'3';f.manifest['sequence']=3
  f.manifest['components'][0]['files'][0].update(bytes=len(f.pe),sha256=digest(f.pe));f.publish(version=2)
  self.assertEqual(f.client().refresh(['cpu'])['sequence'],3)
  self.assertFalse(partial.exists())


URL='https://github.com/example/pgn/releases/download/v1/components.zip'

class Reply:
 def __init__(self,begin,end,body,length):
  self.status=206;self.headers={'Content-Range':f'bytes {begin}-{end}/{length}'};self.body=body
 def geturl(self):return URL
 def read1(self,size):
  chunk,self.body=self.body[:size],self.body[size:]
  return chunk
 def __enter__(self):return self
 def __exit__(self,*_):return False


class RangeServer:
 """Each planned answer: an exception, a byte count before the cut, or None."""
 def __init__(self,plan):
  self.data=bytes(range(256))*64;self.plan=list(plan);self.ranges=[]
 def __call__(self,request,timeout):
  header=request.get_header('Range');self.ranges.append(header)
  action=self.plan.pop(0) if self.plan else None
  if isinstance(action,Exception):raise action
  begin,end=map(int,header.removeprefix('bytes=').split('-'))
  body=self.data[begin:end+1]
  return Reply(begin,end,body if action is None else body[:action],len(self.data))


class RangeSourceTests(unittest.TestCase):
 def read(self,plan,size=1000):
  server=RangeServer(plan)
  source=ranges.GitHubRangeSource(URL,len(server.data));source.WINDOW_BYTES=4096
  with patch('horizon_update_ranges.urlopen',server),patch('horizon_update_ranges.sleep'):
   try:return source.read(size),server
   finally:self.source=source

 def test_a_cut_range_continues_from_the_last_byte_received(self):
  data,server=self.read([1500])
  self.assertEqual(data,server.data[:1000])
  self.assertEqual(server.ranges,['bytes=0-4095','bytes=1500-4095'])

 def test_a_connection_lost_after_bytes_arrived_is_reported_and_kept(self):
  with self.assertRaisesRegex(ranges.RangeInterrupted,'files already received are kept'):
   self.read([10,0,0,0])
  self.assertEqual(self.source.requests,4)

 def test_an_unreachable_range_host_falls_back_to_the_full_package(self):
  with self.assertRaises(ranges.RangeUnavailable):
   self.read([URLError('Fixture host unreachable')]*4)
  self.assertEqual(self.source.requests,4)

 def test_a_refused_range_is_not_retried(self):
  with self.assertRaises(ranges.RangeUnavailable):
   self.read([HTTPError(URL,404,'Not Found',{},None)])
  self.assertEqual(self.source.requests,1)

 def test_a_busy_host_is_asked_again(self):
  data,server=self.read([HTTPError(URL,503,'Busy',{},None)])
  self.assertEqual(data,server.data[:1000]);self.assertEqual(len(server.ranges),2)

 def planned(self,spans,reads,max_range=None):
  server=RangeServer([])
  source=ranges.GitHubRangeSource(URL,len(server.data));source.WINDOW_BYTES=4096
  if max_range:source.MAX_RANGE=max_range
  source.plan_members(spans)
  received=b''
  with patch('horizon_update_ranges.urlopen',server),patch('horizon_update_ranges.sleep'):
   for start,size in reads:
    source.seek(start);received+=source.read(size)
  return received,server

 def test_a_changed_entry_is_asked_for_at_once_and_never_beyond_its_end(self):
  # Beta 134 on the real package: 20 requests and 33.7 MB asked for 27.3 MB of
  # changed entries; read entry by entry, 10 requests and 27.7 MB.
  received,server=self.planned([(1000,9000)],[(1000,30),(1030,4000),(5030,3970),(9000,10)])
  self.assertEqual(received,server.data[1000:9010])
  self.assertEqual(server.ranges,['bytes=1000-8999','bytes=9000-13095'])

 def test_an_entry_larger_than_one_request_takes_several(self):
  received,server=self.planned([(0,10000)],[(0,4000),(4000,4000),(8000,2000)],max_range=6000)
  self.assertEqual(received,server.data[:10000])
  self.assertEqual(server.ranges,['bytes=0-5999','bytes=6000-9999'])


class MemorySource(io.BytesIO):
 """The GitHub range reader over a published package held in memory."""
 MEMBER_BUDGET=ranges.GitHubRangeSource.MEMBER_BUDGET
 def __init__(self,data,reads,cut):
  super().__init__(data);self.length=len(data);self.reads=reads;self.cut=cut
 def read(self,size=-1):
  start=self.tell();end=self.length if size is None or size<0 else min(self.length,start+size)
  if self.cut and start<self.cut[1] and end>self.cut[0]:
   raise ranges.RangeInterrupted('Fixture connection lost')
  if end>start:self.reads.append((start,end))
  return super().read(size)


class RangedClient(client_module.AuthenticatedUpdates):
 def __init__(self,*args,**kwargs):
  super().__init__(*args,**kwargs);self.github_ranges=True


class RangedSelectionTests(unittest.TestCase):
 setUp_kept=kept.KeptDownloadTests.setUp
 run_request=kept.KeptDownloadTests.run_request
 prepared=kept.KeptDownloadTests.prepared
 install_request=kept.KeptDownloadTests.install_request
 current=kept.KeptDownloadTests.current

 def setUp(self):
  self.setUp_kept()
  # Install once, so the running version is a managed cohort of the store.
  self.assertTrue(self.run_request(self.install_request(self.prepared()),kept.Offline())['installation_committed'])
  self.managed=Path(self.current()['cohort'])
  self.assertEqual(self.managed.parent,self.store/'cohorts')
  f=self.fixture
  self.files={'ui':pe()+b'UI 1.0.1','gpu':pe()+b'GPU 1.0.1','cpu':f.pe,
              'core':pe()+Random(7).randbytes(300*1024)}
  versions={'ui':'1.0.1','gpu':'1.0.1','cpu':'1.0.0','core':'1.0.1'}
  self.names={key:'payload/'+key+'/'+PRIMARY[key] for key in self.files}
  manifest=dict(f.manifest,sequence=3,release_version='1.0.1',components=[
      dict(id=key,version=versions[key],abi='qa.1',primary=self.names[key],dependencies=[],
           files=[dict(path=self.names[key],bytes=len(self.files[key]),sha256=digest(self.files[key]))])
      for key in ('ui','gpu','cpu','core')])
  self.archive=self.publish_release(manifest)
  self.cache=Path(self.request['cache'])
  self.request3=dict(self.request,selected=['ui','gpu'],base_cohort=str(self.managed))

 def publish_release(self,manifest,version=2):
  f=self.fixture;buffer=io.BytesIO()
  with zipfile.ZipFile(buffer,'w') as archive:
   archive.writestr('component-bundle.json',json.dumps(manifest))
   for component in manifest['components']:
    archive.writestr(component['primary'],self.files[component['id']])
  package=buffer.getvalue()
  catalog=json.dumps(dict(schema='PGN_AUTHENTICATED_UPDATE_CATALOG_V1',bundle_target='components.zip',manifest=manifest)).encode()
  targets=Metadata(Targets(version=version,expires=f.expires))
  targets.signed.targets={n:TargetFile.from_data(n,v,['sha256']) for n,v in (('components.json',catalog),('components.zip',package))}
  traw=f.raw(targets,'targets')
  snapshot=Metadata(Snapshot(version=version,expires=f.expires));snapshot.signed.meta['targets.json']=MetaFile.from_data(version,traw,['sha256'])
  sraw=f.raw(snapshot,'snapshot')
  timestamp=Metadata(Timestamp(version=version,expires=f.expires));timestamp.signed.snapshot_meta=MetaFile.from_data(version,sraw,['sha256'])
  f.transport.files={f.base+'timestamp.json':f.raw(timestamp,'timestamp'),f.base+'snapshot.json':sraw,
      f.base+'targets.json':traw,f.target+'components.json':catalog,f.target+'components.zip':package}
  return package

 def ranged(self,cut=None):
  self.reads=[]
  stack=ExitStack()
  stack.enter_context(patch.object(cli,'AuthenticatedUpdates',RangedClient))
  def source(url,length):
   self.assertEqual(length,len(self.archive))
   return MemorySource(self.archive,self.reads,cut)
  stack.enter_context(patch.object(ranges,'GitHubRangeSource',source))
  return stack

 def region(self,component):
  info=zipfile.ZipFile(io.BytesIO(self.archive)).getinfo(self.names[component])
  return info.header_offset,info.header_offset+30+len(info.filename.encode())+len(info.extra)+info.compress_size

 def touched(self,region):
  return any(start<region[1] and end>region[0] for start,end in self.reads)

 def assert_prepared(self,candidate):
  self.assertEqual(candidate['selected'],['gpu','ui'])
  cohort=Path(candidate['cohort'])
  for key in ('ui','gpu'):self.assertEqual((cohort/PRIMARY[key]).read_bytes(),self.files[key])
  for key in ('core','cpu'):self.assertEqual((cohort/PRIMARY[key]).read_bytes(),(self.managed/PRIMARY[key]).read_bytes())
  self.assertEqual(list(self.cache.rglob('.member-*')),[],'Received files were left behind')

 def test_two_selected_components_are_fetched_by_range(self):
  with self.ranged():result=self.run_request(self.request3,self.fixture.transport)
  self.assert_prepared(result['candidate'])
  self.assertEqual(len(self.zips),1,'The full package was downloaded')
  self.assertLess(sum(end-start for start,end in self.reads),len(self.archive)//3)

 def test_an_already_prepared_version_downloads_nothing(self):
  with self.ranged():first=self.run_request(self.request3,self.fixture.transport)['candidate']
  with self.ranged():again=self.run_request(self.request3,self.fixture.transport)['candidate']
  self.assertEqual(self.reads,[],'Files of an existing version were downloaded')
  self.assertEqual(again,first)

 def test_files_already_received_are_not_fetched_again(self):
  with self.ranged(cut=self.region('ui')):
   with self.assertRaisesRegex(ranges.RangeInterrupted,'connection lost'):
    self.run_request(self.request3,self.fixture.transport)
  member,=self.cache.rglob('.member-*')
  self.assertEqual(member.name,'.member-'+digest(self.files['gpu']))
  with self.ranged():result=self.run_request(self.request3,self.fixture.transport)
  self.assertFalse(self.touched(self.region('gpu')),'A verified file was downloaded again')
  self.assertTrue(self.touched(self.region('ui')))
  self.assert_prepared(result['candidate'])

 def test_a_full_download_closer_to_completion_is_continued_instead(self):
  targets=next(path for path in self.cache.rglob('targets') if path.is_dir())
  partial=targets/('.partial-'+digest(self.archive));partial.write_bytes(self.archive[:-10])
  transport=RangeTransport(self.fixture.transport)
  with self.ranged():result=self.run_request(self.request3,transport)
  self.assertEqual(transport.offsets,[len(self.archive)-10])
  self.assert_prepared(result['candidate'])
  self.assertFalse(partial.exists())


if __name__=='__main__':unittest.main()
