
"""Keep both native rosette encodings on the existing worker publication path."""
from hashlib import sha256
import json
import marshal
from pathlib import Path
import runpy
import sys
import zlib

from PyInstaller.archive.readers import CArchiveReader

ROOT=Path(__file__).resolve().parent
WORK=ROOT.parent
helper=runpy.run_path(str(WORK/'route-retirement.py'))
repack=helper['REPACK']
paths={
 'gold_audit_proof':((None,'rosette_claim'),(None,'rosette_batch')),
 'compact_audit_worker':(('CompactAuditHandoff','_offer_rosettes'),),
 'compact_gold_rosettes':((None,'claim_wire_key'),('CompactGoldRosettes','stage')),
 'light_work_client':(('LightWorkClient','stage_rosette_claims'),),
}
source,target=map(Path,sys.argv[1:])
reader=CArchiveReader(str(source))
archive=reader.open_embedded_archive(next(n for n in reader.toc if n.lower().endswith('.pyz')))
updated={}
for module,changes in paths.items():
 original=archive.extract(module)
 revised=original
 for owner,name in changes:
  scope=helper['child'](revised,owner) if owner else revised
  method=helper['child'](scope,name)
  baseline=helper['extract'](ROOT/(module+'-base.py'),owner,name)
  assert helper['instruction_shape'](method)==helper['instruction_shape'](helper['compile_method'](baseline,method,owner)),(module,name)
  new=helper['extract'](ROOT/(module+'.py'),owner,name)
  edited=helper['compile_method'](new,method,owner)
  replacement=helper['replace_child'](scope,method,edited)
  revised=helper['replace_child'](revised,scope,replacement) if owner else replacement
 updated[module]=marshal.dumps(revised)

def replacements(*_):
 return {name:zlib.compress(data,6) for name,data in updated.items()},{}

raw=source.read_bytes()
if raw.startswith(b'\x7fELF'):
 elf=runpy.run_path(str(repack.parents[1]/'ubuntu-graft-repack.py'))
 h=elf['archive_helpers']()
 h['rebuild'].__globals__['replacements']=replacements
 final=elf['repackage'](raw,h)[0]
else:
 build=runpy.run_path(str(repack))['rebuild']
 build.__globals__['replacements']=replacements
 final=build(raw)[0]
with target.open('xb') as file:file.write(final)
check=CArchiveReader(str(target))
verified=check.open_embedded_archive(next(n for n in check.toc if n.lower().endswith('.pyz')))
assert verified.toc.keys()==archive.toc.keys()
for name in archive.toc:
 assert verified.extract(name,raw=True)==updated.get(name,archive.extract(name,raw=True)),name
print(json.dumps(dict(base=sha256(raw).hexdigest(),candidate=sha256(final).hexdigest(),modules=list(paths))))

