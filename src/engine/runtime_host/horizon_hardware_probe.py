"""Read-only local NVIDIA discovery. No CUDA job or reservation is started."""
import csv,io,json,math,re,shutil,subprocess,sys
from pgn_native_contract import TURING_ARCHITECTURE
FIELDS=('uuid','name','compute_cap','driver_version','memory.total','memory.used','utilization.gpu','power.draw','power.limit','temperature.gpu','clocks.sm','clocks.mem')
# What the driver says holds the clocks down, the most serious first. The class is the word every screen reads.
LIMITS=(('clocks_throttle_reasons.sw_thermal_slowdown','THERMAL'),('clocks_throttle_reasons.hw_thermal_slowdown','THERMAL'),('clocks_throttle_reasons.hw_slowdown','HARDWARE'),('clocks_throttle_reasons.sw_power_cap','POWER/CURRENT'))
def clock_limit(states):
 """The class of the first active limit; NONE only when the driver denies every one; None when it does not say."""
 for state,(_,name)in zip(states,LIMITS):
  if state=='Active':return name
 return 'NONE'if len(states)==len(LIMITS)and all(state=='Not Active'for state in states)else None
def finite(value):
 try:number=float(value)
 except (ValueError,TypeError):return None
 return number if math.isfinite(number)and number>=0 else None
def compatible_architecture(capability,available=(86,89,120)):
 if not isinstance(capability,str)or not re.fullmatch(r'[1-9][0-9]*[.][0-9]',capability):return None
 major,minor=map(int,capability.split('.'));device=major*10+minor
 return next((arch for arch in sorted(available,reverse=True)
              if arch==device or (arch!=TURING_ARCHITECTURE and arch//10==major and arch<device)),None)
def parse_gpu_csv(text,available=(86,89,120)):
 if len(text.encode())>65536:raise ValueError('Hardware inventory exceeds64KiB')
 devices=[];seen=set()
 for row in csv.reader(io.StringIO(text)):
  if not row:continue
  if len(row)not in(len(FIELDS),len(FIELDS)+len(LIMITS)):raise ValueError('Unexpected NVIDIA inventory fields')
  row=[x.strip()for x in row];data=dict(zip(FIELDS,row));identity=data['uuid']
  if not re.fullmatch(r'GPU-[0-9a-fA-F-]{36}',identity)or identity in seen:raise ValueError('Invalid or duplicated GPU identity')
  seen.add(identity);memory=finite(data['memory.total']);used=finite(data['memory.used'])
  devices.append(dict(id=identity,name=data['name'][:128],compute_capability=data['compute_cap'],implementation_architecture=compatible_architecture(data['compute_cap'],available),driver_version=data['driver_version'],memory_total_bytes=str(int(memory*1048576))if memory is not None else None,memory_used_bytes=str(int(used*1048576))if used is not None else None,utilization_percent=finite(data['utilization.gpu']),power_watts=finite(data['power.draw']),power_limit_watts=finite(data['power.limit']),temperature_c=finite(data['temperature.gpu']),core_clock_mhz=finite(data['clocks.sm']),memory_clock_mhz=finite(data['clocks.mem']),clock_limit=clock_limit(row[len(FIELDS):])))
  if len(devices)>32:raise ValueError('Local GPU inventory exceeds32devices')
 return devices
def query(executable,fields):
 return subprocess.run([str(executable),'--query-gpu='+','.join(fields),'--format=csv,noheader,nounits'],capture_output=True,text=True,encoding='utf8',errors='replace',timeout=6,**({'creationflags':0x08000000}if sys.platform=='win32'else{}))
def _qualified_turing_profile(bundle, device):
    if device["compute_capability"] != "7.5":
        raise ValueError("The Turing engine requires CUDA compute capability 7.5")
    from horizon_local_runtime import turing_memory_profile
    from horizon_scientific_bundle import qualified_bundle_workers

    profile, reason = turing_memory_profile(device)
    if reason:
        raise ValueError(reason)
    qualified_bundle_workers(bundle, TURING_ARCHITECTURE, max_profile_k=profile)
    return profile


def turing_profile_for_gpu(bundle, gpu_uuid):
    """Recheck the chosen UUID using the current memory sample before launch."""
    inventory = probe()
    if not inventory["available"]:
        raise ValueError(inventory["reason"])
    uuid = gpu_uuid.casefold()
    matches = [row for row in inventory["devices"] if row["id"].casefold() == uuid]
    if len(matches) != 1:
        raise ValueError("The requested Turing GPU is unavailable")
    return _qualified_turing_profile(bundle, matches[0])


def probe(program=None,*,bundle=None):
 executable=program or shutil.which('nvidia-smi')
 if not executable:return dict(schema='PGN_LOCAL_HARDWARE_V1',available=False,reason='NVIDIA driver utility not found',devices=[])
 try:
  r=query(executable,FIELDS+tuple(field for field,_ in LIMITS))
  if r.returncode:r=query(executable,FIELDS) # a driver that does not know a limit's name still lists its cards
 except (OSError,subprocess.TimeoutExpired)as error:return dict(schema='PGN_LOCAL_HARDWARE_V1',available=False,reason=str(error)[:240],devices=[])
 if r.returncode:return dict(schema='PGN_LOCAL_HARDWARE_V1',available=False,reason=r.stderr.strip()[:240]or'NVIDIA hardware query failed',devices=[])
 devices=parse_gpu_csv(r.stdout)
 if bundle is not None:
  for device in devices:
   if device['compute_capability']!='7.5':continue
   try:profile=_qualified_turing_profile(bundle,device)
   except (OSError,ValueError,RuntimeError) as error:
    device.update(engine_qualified=False,engine_refusal_reason=str(error)[:240])
   else:
    device.update(implementation_architecture=TURING_ARCHITECTURE,engine_qualified=True,max_profile_k=profile)
 return dict(schema='PGN_LOCAL_HARDWARE_V1',available=True,devices=devices)

def main(*, bundle=None):
    try:
        if bundle is None:
            inventory = probe()
        else:
            from pgn_artifact_lease import ArtifactLease
            with ArtifactLease():
                inventory = probe(bundle=bundle)
        print(json.dumps(inventory, separators=(",", ":")))
        return 0
    except Exception as error:
        print(json.dumps(dict(schema="PGN_LOCAL_HARDWARE_V1", available=False,
                              reason=str(error)[:240], devices=[])))
        return 1


if __name__=='__main__':sys.exit(main())
