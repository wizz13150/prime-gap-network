"""Read-only local GPU discovery. No GPU job or reservation is started."""
import csv,io,json,math,re,shutil,subprocess,sys
from horizon_bounded_child import run as run_bounded_child
from pgn_native_contract import OPENCL_ARCHITECTURE, TURING_ARCHITECTURE, opencl_identity, opencl_image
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


OPENCL_SCHEMA = "PGN_OPENCL_HARDWARE_V1"
NVIDIA_VENDOR = 0x10DE
PASCAL_NAME = re.compile(r"(?:NVIDIA )?GeForce GTX (?:1070|1080)(?: Ti)?", re.I)


def _uuid(value):
    if (isinstance(value, str) and re.fullmatch(r"[0-9a-f]{8}(?:-[0-9a-f]{4}){3}-[0-9a-f]{12}", value, re.I)
            and value != "00000000-0000-0000-0000-000000000000"):
        return value.lower()
    return None


def _pci_bus(value):
    match = re.fullmatch(r"([0-9a-f]{4}|[0-9a-f]{8}):([0-9a-f]{2}:[01][0-9a-f]\.[0-7])", value, re.I)
    if match and (domain := int(match[1], 16)) <= 0xFFFF:
        return f"{domain:04x}:{match[2].lower()}"
    return None


def _pascal_model(name, capability):
    return capability == "6.1" and isinstance(name, str) and PASCAL_NAME.fullmatch(name.strip()) is not None


def parse_opencl_inventory(text):
    """Read --list-json rows with vendor_id, name, driver_version, discrete, uuid and pci_bus.

    Set discrete to true only for confirmed discrete GPUs. Use cl_khr_device_uuid
    and cl_khr_pci_bus_info for uuid and dddd:bb:dd.f pci_bus, or null if unavailable.
    """
    if len(text.encode("utf8")) > 65536:
        raise ValueError("OpenCL inventory exceeds 64 KiB")
    report = json.loads(text)
    if not isinstance(report, dict) or report.get("schema") != OPENCL_SCHEMA:
        raise ValueError("Unexpected OpenCL inventory schema")
    rows = report.get("devices")
    if not isinstance(rows, list) or len(rows) > 32:
        raise ValueError("Expected at most 32 OpenCL inventory rows")

    groups = []
    for row in rows:
        if not isinstance(row, dict):
            raise ValueError("Invalid OpenCL device row")
        vendor = row.get("vendor_id")
        if type(vendor) is not int or vendor not in (0x1002, 0x8086, NVIDIA_VENDOR) or row.get("discrete") is not True:
            continue
        name, driver = row.get("name"), row.get("driver_version")
        if vendor == NVIDIA_VENDOR and not _pascal_model(name, row.get("compute_capability")):
            continue
        uuid, pci = _uuid(row.get("uuid")), row.get("pci_bus")
        ids = []
        if uuid:
            ids.append("OPENCL-UUID-" + uuid)
        if isinstance(pci, str) and len(pci) == 12 and (normalized := _pci_bus(pci)):
            ids.append("OPENCL-PCI-" + normalized)
        if not ids:
            continue
        if (not isinstance(name, str) or not name.strip() or not isinstance(driver, str)
                or not driver or len(driver) > 128 or not driver.isprintable()):
            raise ValueError("Missing OpenCL device name or driver version")
        device = dict(id=ids[0], name=name.strip()[:128], vendor_id=vendor,
                      driver_version=driver, backend="opencl")
        for field in ("memory_total_bytes", "max_allocation_bytes", "local_memory_bytes", "max_work_group_size"):
            if field in row:
                if type(row[field]) is not int or not 0 < row[field] < 1 << 63:
                    raise ValueError("Invalid OpenCL GPU resource limit")
                device[field] = row[field]
        aliases = set(ids)
        duplicates = [group for group in groups if aliases & group[0] and
                      (vendor == NVIDIA_VENDOR) == (group[1]["vendor_id"] == NVIDIA_VENDOR)]
        for group in duplicates:
            groups.remove(group)
            aliases.update(group[0])
        # A driver without UUID can still share a PCI address with one that reports it.
        preferred = min([device, *(group[1] for group in duplicates)], key=lambda item: (
            item["id"].startswith("OPENCL-PCI-"), item["id"], item["name"],
            item["driver_version"], item["vendor_id"]))
        groups.append((aliases, preferred))
    devices = []
    for aliases, device in groups:
        if device["vendor_id"] == NVIDIA_VENDOR:
            uuids = [value.removeprefix("OPENCL-UUID-") for value in aliases if value.startswith("OPENCL-UUID-")]
            buses = [value.removeprefix("OPENCL-PCI-") for value in aliases if value.startswith("OPENCL-PCI-")]
            if len(uuids) > 1 or len(buses) > 1:
                continue
            device.update(uuid=next(iter(uuids), None), pci_bus=next(iter(buses), None))
        devices.append(device)
    return sorted(devices, key=lambda device: device["id"])


def probe_opencl(program):
    """Run the inventory-only option of the bundled OpenCL program."""
    try:
        result = run_bounded_child([str(program), "--list-json"], b"", timeout=6, stdout_limit=65536)
        if result.returncode:
            raise ValueError("OpenCL hardware query failed")
        devices = parse_opencl_inventory(result.stdout.decode("utf8"))
    except (OSError, ValueError, RuntimeError, subprocess.TimeoutExpired) as error:
        return dict(schema=OPENCL_SCHEMA, available=False, reason=str(error)[:240], devices=[])
    return dict(schema=OPENCL_SCHEMA, available=True, devices=devices)


def qualified_opencl_device(bundle, device):
    from pathlib import Path
    from horizon_engine_capabilities import opencl_memory_profile, qualified_workers
    from horizon_scientific_bundle import DESCRIPTOR, UnsupportedScientificArchitecture

    if bundle is not None and (Path(bundle) / DESCRIPTOR).exists():
        raise UnsupportedScientificArchitecture("No qualified scientific source for OpenCL cards")
    if bundle is None:
        raise ValueError("No qualified OpenCL engine is available for this card.")
    from horizon_engine_capabilities import opencl_probe_path
    opencl_image(opencl_probe_path(bundle))
    profile = opencl_memory_profile(device)
    [(selected, worker)] = qualified_workers(bundle, OPENCL_ARCHITECTURE, max_profile_k=profile)
    return selected, worker


def opencl_profile_for_gpu(bundle, gpu_uuid):
    """Bind the chosen card and exact driver to the installed release."""
    from horizon_engine_capabilities import opencl_probe_path

    if not opencl_identity(gpu_uuid):
        raise ValueError("An exact OpenCL device identity is required")
    program = opencl_probe_path(bundle)
    opencl_image(program)
    inventory = probe_opencl(program)
    if not inventory["available"]:
        raise ValueError(inventory["reason"])
    matches = [row for row in inventory["devices"] if row["id"] == gpu_uuid]
    if len(matches) != 1:
        raise ValueError("The requested OpenCL GPU is unavailable")
    device = matches[0]
    if device["vendor_id"] == NVIDIA_VENDOR:
        nvidia = _probe_nvidia()["devices"]
        if device not in _merge_gpu_inventories(nvidia, inventory["devices"], None):
            raise ValueError("The requested Pascal OpenCL identity is ambiguous or already served by CUDA")
    profile, worker = qualified_opencl_device(bundle, device)
    return profile, worker, device["driver_version"]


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


def _turing_device(gpu_uuid):
    inventory = probe()
    if not inventory["available"]:
        raise ValueError(inventory["reason"])
    uuid = gpu_uuid.casefold()
    matches = [row for row in inventory["devices"] if row["id"].casefold() == uuid]
    if len(matches) != 1:
        raise ValueError("The requested Turing GPU is unavailable")
    return matches[0]


def turing_profile_for_gpu(bundle, gpu_uuid):
    """Recheck the chosen UUID using the current memory sample before launch."""
    return _qualified_turing_profile(bundle, _turing_device(gpu_uuid))


def turing_driver_for_gpu(gpu_uuid):
    device = _turing_device(gpu_uuid)
    if device["compute_capability"] != "7.5":
        raise ValueError("The Turing engine requires CUDA compute capability 7.5")
    return device["driver_version"]


def _probe_nvidia(program=None,*,bundle=None):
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


def _nvidia_pci_buses(program):
    executable = program or shutil.which("nvidia-smi")
    if executable is None:
        return {}
    try:
        result = query(executable, ("uuid", "pci.bus_id"))
        if result.returncode or len(result.stdout.encode("utf8")) > 65536:
            return {}
        buses = {}
        for row in csv.reader(io.StringIO(result.stdout)):
            if not row:
                continue
            if len(row) != 2 or len(buses) >= 32:
                return {}
            identity, pci = (value.strip() for value in row)
            uuid = _uuid(identity[4:]) if identity.startswith("GPU-") else None
            if not uuid or uuid in buses:
                return {}
            buses[uuid] = _pci_bus(pci)
        return buses
    except (OSError, ValueError, csv.Error, subprocess.TimeoutExpired):
        return {}


def _merge_gpu_inventories(nvidia, opencl, program):
    cuda_uuids = [_uuid(device["id"][4:]) for device in nvidia]
    pascal = [device for device in opencl if device["vendor_id"] == NVIDIA_VENDOR]
    buses = _nvidia_pci_buses(program) if nvidia and any(
        device["pci_bus"] and device["uuid"] not in cuda_uuids for device in pascal) else {}
    combined = list(nvidia)
    extras = [device for device in opencl if device["vendor_id"] != NVIDIA_VENDOR]
    # A UUID wins if two OpenCL rows resolve to the same CUDA card.
    for device in sorted(pascal, key=lambda item: item["uuid"] is None):
        uuid, pci = device["uuid"], device["pci_bus"]
        matches = [index for index, cuda_uuid in enumerate(cuda_uuids)
                   if (uuid and cuda_uuid == uuid) or (pci and buses.get(cuda_uuid) == pci)]
        if not matches:
            if (uuid and None not in cuda_uuids) or all(buses.get(key) for key in cuda_uuids):
                extras.append(device)
            continue
        if len(matches) != 1:
            continue
        index, = matches
        cuda = nvidia[index]
        if combined[index] is not cuda or cuda["implementation_architecture"] is not None:
            continue
        if (uuid and uuid != cuda_uuids[index]) or (pci and buses.get(cuda_uuids[index]) not in (None, pci)):
            continue
        if _pascal_model(cuda["name"], cuda["compute_capability"]):
            combined[index] = device
    return combined + extras


def probe(program=None, *, bundle=None, opencl_program=None, qualify_turing=True):
    if opencl_program is None and bundle is not None:
        from horizon_engine_capabilities import opencl_probe_path
        candidate = opencl_probe_path(bundle)
        try:
            if candidate.is_file():
                opencl_program = candidate
        except OSError:
            pass
    nvidia_error = None
    try:
        inventory = _probe_nvidia(program, bundle=bundle if qualify_turing else None)
    except (ValueError, csv.Error) as error:
        if opencl_program is None:
            raise
        nvidia_error = error
        inventory = dict(schema="PGN_LOCAL_HARDWARE_V1", devices=[])
    if opencl_program is None:
        return inventory
    devices = probe_opencl(opencl_program)["devices"]
    if nvidia_error is not None:
        devices = [device for device in devices if device["vendor_id"] != NVIDIA_VENDOR]
    if not devices:
        if nvidia_error is not None:
            raise nvidia_error
        return inventory
    merged = _merge_gpu_inventories(inventory["devices"], devices, program)
    for device in merged:
        if device.get("backend") != "opencl":
            continue
        try:
            profile, _ = qualified_opencl_device(bundle, device)
        except (OSError, TypeError, ValueError, RuntimeError) as error:
            device.update(engine_qualified=False, engine_refusal_reason=str(error)[:240])
        else:
            device.update(implementation_architecture=OPENCL_ARCHITECTURE,
                          engine_qualified=True, max_profile_k=profile)
    if not any(device.get("backend") == "opencl" for device in merged):
        return inventory
    inventory["devices"] = merged
    inventory["available"] = True
    inventory.pop("reason", None)
    return inventory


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
