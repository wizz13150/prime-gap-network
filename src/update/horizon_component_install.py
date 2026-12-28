"""Immutable component cohorts and an atomic last-known-good selector.

Authentication is performed by the supplied reference-TUF client before any
installation work. This layer never enumerates user data or stops a process.
The application lifecycle adapter must drain its exact owned jobs and verify
the candidate's startup before publishing the selector.
"""
from pathlib import Path
from contextlib import ExitStack, contextmanager
import hashlib
import json
import os
import re
import shutil
import sys
import uuid
import stage_component_bundle as stage
from build_component_bundle import COMPONENT_PREFIX, primary_programs
from horizon_update_client import locked_cache, MAX_EVIDENCE

MARKER = b'PGN_COMPONENT_INSTALL_STORE_V1\n'
NEWER_RELEASE = ('A newer update was published after your download. '
                 'Check for updates again. Installed components are unchanged.')


def verify_cohort_edition(cohort, context, files=None):
    descriptor = stage._plain_chain(cohort / stage.DEPLOYMENT_DESCRIPTOR)
    if not descriptor.exists():
        # Older graphical packages without an update helper have no descriptor.
        has_helper = any((cohort / 'UpdateRuntime' / name).exists()
                         for name in ('horizon-updater', 'horizon-updater.exe'))
        stage.require(stage.edition_of(context) is None and not has_helper,
                      'Missing update deployment descriptor for the update edition')
        return
    raw = stage._read_plain(descriptor, stage.MAX_DEPLOYMENT_DESCRIPTOR)
    if files is not None:
        row = files.get(stage.DEPLOYMENT_DESCRIPTOR.casefold())
        stage.require(row is not None and row['component'] == 'ui' and row['sha256'] == stage.sha(raw),
                      'Update deployment descriptor differs from the UI inventory')
    stage.require_edition(stage._json(raw), context)


def cohort_in_use(root, files, *, original=None):
    """Native file users; an unavailable observation defers reclamation."""
    if sys.platform == 'win32':
        import ctypes
        from ctypes import wintypes as w
        api = ctypes.WinDLL('rstrtmgr.dll', winmode=0x800)
        class Process(ctypes.Structure):
            _fields_=[('pid',w.DWORD),('birth',w.FILETIME)]
        class Info(ctypes.Structure):
            _fields_=[('process',Process),('application',w.WCHAR*256),('service',w.WCHAR*64),
                      ('kind',w.DWORD),('status',w.DWORD),('session',w.DWORD),('restartable',w.BOOL)]
        api.RmStartSession.argtypes = [ctypes.POINTER(w.DWORD), w.DWORD, w.LPWSTR]
        api.RmRegisterResources.argtypes = [w.DWORD,w.UINT,ctypes.POINTER(w.LPCWSTR),w.UINT,ctypes.c_void_p,w.UINT,ctypes.c_void_p]
        api.RmGetList.argtypes = [w.DWORD,ctypes.POINTER(w.UINT),ctypes.POINTER(w.UINT),ctypes.c_void_p,ctypes.POINTER(w.DWORD)]
        api.RmEndSession.argtypes = [w.DWORD]
        def affected(paths):
            if not paths:return [],0
            handle=w.DWORD();key=ctypes.create_unicode_buffer(33)
            stage.require(api.RmStartSession(ctypes.byref(handle),0,key)==0,'File-use observation unavailable')
            try:
                for start in range(0,len(paths),256):
                    chunk=list(map(str,paths[start:start+256]));array=(w.LPCWSTR*len(chunk))(*chunk)
                    stage.require(api.RmRegisterResources(handle,len(chunk),array,0,None,0,None)==0,'File-use registration unavailable')
                needed=w.UINT();count=w.UINT();reboot=w.DWORD()
                result=api.RmGetList(handle,ctypes.byref(needed),ctypes.byref(count),None,ctypes.byref(reboot))
                for attempt in range(4):
                    stage.require(result in (0,234),'File-use observation unavailable (Windows error '+str(result)+')')
                    if not needed.value:return [],reboot.value
                    count=w.UINT(needed.value);rows=(Info*count.value)()
                    result=api.RmGetList(handle,ctypes.byref(needed),ctypes.byref(count),rows,ctypes.byref(reboot))
                    if result==0:return list(rows[:count.value]),reboot.value
                raise stage.StageError('File-use observation changed during cleanup')
            finally:api.RmEndSession(handle)
        exclusive,shared=[],[]
        for path in files:
            (shared if path.stat().st_nlink>1 else exclusive).append(path)
        rows,reboot=affected(exclusive)
        if rows or reboot:return True
        # Shared backing files remain intact when an old hardlink is removed.
        # Restart Manager reports users by file identity, so distinguish a
        # process using the retained alias from an image loaded in this cohort.
        rows,reboot=affected(shared)
        detected_self=0x10  # RmRebootReasonDetectedSelf
        if reboot and (reboot!=detected_self or not any(row.process.pid==os.getpid() for row in rows)):
            return True
        kernel=ctypes.WinDLL('kernel32.dll',winmode=0x800)
        kernel.OpenProcess.argtypes=[w.DWORD,w.BOOL,w.DWORD];kernel.OpenProcess.restype=w.HANDLE
        kernel.CloseHandle.argtypes=[w.HANDLE]
        kernel.GetProcessTimes.argtypes=[w.HANDLE,*([ctypes.POINTER(w.FILETIME)]*4)]
        kernel.QueryFullProcessImageNameW.argtypes=[w.HANDLE,w.DWORD,w.LPWSTR,ctypes.POINTER(w.DWORD)]
        kernel.K32EnumProcessModulesEx.argtypes=[w.HANDLE,ctypes.POINTER(w.HMODULE),w.DWORD,ctypes.POINTER(w.DWORD),w.DWORD]
        kernel.K32GetModuleFileNameExW.argtypes=[w.HANDLE,w.HMODULE,w.LPWSTR,w.DWORD]
        def normalized(path):
            if path.startswith('\\\\?\\UNC\\'):path='\\\\'+path[8:]
            elif path.startswith('\\\\?\\'):path=path[4:]
            return os.path.normcase(os.path.abspath(path))
        prefixes=tuple(normalized(str(path))+os.sep for path in (root,original) if path is not None)
        def inside(path):return normalized(path).startswith(prefixes)
        for row in rows:
            handle=kernel.OpenProcess(0x410,False,row.process.pid)
            stage.require(bool(handle),'Shared-code process could not be inspected')
            try:
                created=w.FILETIME();exited=w.FILETIME();system=w.FILETIME();user=w.FILETIME()
                stage.require(kernel.GetProcessTimes(handle,ctypes.byref(created),ctypes.byref(exited),ctypes.byref(system),ctypes.byref(user))and
                    created.dwHighDateTime==row.process.birth.dwHighDateTime and created.dwLowDateTime==row.process.birth.dwLowDateTime,'Shared-code process identity changed')
                name=ctypes.create_unicode_buffer(32768);length=w.DWORD(len(name))
                stage.require(kernel.QueryFullProcessImageNameW(handle,0,name,ctypes.byref(length)),'Shared-code image path unavailable')
                if inside(name.value):return True
                size=256
                for attempt in range(4):
                    modules=(w.HMODULE*size)();needed=w.DWORD()
                    stage.require(kernel.K32EnumProcessModulesEx(handle,modules,ctypes.sizeof(modules),ctypes.byref(needed),3),'Shared-code modules unavailable')
                    if needed.value<=ctypes.sizeof(modules):break
                    size=(needed.value+ctypes.sizeof(w.HMODULE)-1)//ctypes.sizeof(w.HMODULE)
                else:raise stage.StageError('Shared-code modules changed during cleanup')
                for module in modules[:needed.value//ctypes.sizeof(w.HMODULE)]:
                    length=kernel.K32GetModuleFileNameExW(handle,module,name,len(name))
                    stage.require(0<length<len(name),'Shared-code module path unavailable')
                    if inside(name.value):return True
            finally:kernel.CloseHandle(handle)
        if reboot==detected_self:
            # Open with DELETE access but do not request removal. This catches
            # an open handle denying delete sharing even if it has no image
            # or loaded-module path to inspect.
            kernel.CreateFileW.argtypes=[w.LPCWSTR,w.DWORD,w.DWORD,ctypes.c_void_p,
                                         w.DWORD,w.DWORD,w.HANDLE]
            kernel.CreateFileW.restype=w.HANDLE
            delete_access=0x10000
            share_read_write_delete=7
            open_existing,open_reparse_point=3,0x00200000
            for path in shared:
                handle=kernel.CreateFileW(str(path),delete_access,share_read_write_delete,None,
                                          open_existing,open_reparse_point,None)
                if handle==ctypes.c_void_p(-1).value:return True
                kernel.CloseHandle(handle)
        return False
    if sys.platform.startswith('linux'):
        prefix=str(root)+'/'
        def inside(value):
            value=re.sub(r'\\([0-7]{3})',lambda m:chr(int(m[1],8)),value)
            return value==str(root) or value.startswith(prefix)
        for process in Path('/proc').iterdir():
            if not process.name.isdecimal():continue
            try:
                if process.stat().st_uid!=os.geteuid():continue
                for name in ('exe','cwd'):
                    try:
                        if inside(os.readlink(process/name)):return True
                    except FileNotFoundError:pass
                for fd in (process/'fd').iterdir():
                    try:
                        if inside(os.readlink(fd)):return True
                    except FileNotFoundError:pass
                with (process/'maps').open(errors='surrogateescape')as stream:
                    for line in stream:
                        fields=line.rstrip('\n').split(None,5)
                        if len(fields)==6 and inside(fields[5]):return True
            except (FileNotFoundError,ProcessLookupError):continue
        return False
    raise stage.StageError('Native file-use observation unavailable')

class RecoveryRequired(stage.StageError):
    pass


class MissingCohortFile(stage.StageError):
    """A declared code file is absent; this does not identify who removed it."""
    pass


def _digest(path):
    with path.open('rb') as stream:
        return hashlib.file_digest(stream,'sha256').hexdigest()


def _same_file(path, other):
    """The same file on disk (hard link), never two files that look alike."""
    try:
        a,b=path.stat(),other.stat()
    except OSError:
        return False
    return a.st_ino!=0 and os.path.samestat(a,b)


def _write(path, value, maximum=stage.MAX_MANIFEST):
    stage._plain_chain(path)
    raw=(json.dumps(value,sort_keys=True,separators=(',',':'))+'\n').encode()
    stage.require(len(raw)<=maximum,'Installation receipt exceeds bound')
    temporary=path.with_name('.'+path.name+'.'+uuid.uuid4().hex+'.pending')
    try:
        with temporary.open('xb') as stream:
            stream.write(raw);stream.flush();os.fsync(stream.fileno())
        # Readers (including the Qt status poller) can briefly hold a Windows
        # file without delete sharing. Keep each receipt atomic and bounded.
        import time
        delays=(.01,.02,.04,.08,.16)
        for attempt in range(len(delays)+1):
            try:
                os.replace(temporary,path);break
            except OSError as error:
                if os.name!='nt' or getattr(error,'winerror',None)not in(5,32,33) or attempt==len(delays):raise
                time.sleep(delays[attempt])
    finally:
        temporary.unlink(missing_ok=True)


def inventory(root, *, legacy_portable=False, missing=None, linked=None):
    """Verify every declared code file in a managed or legacy portable cohort.

    linked maps a relative path to (file, sha256) of a file its caller verified
    under the same writer lock. A cohort file that is that very file (a hard
    link: same volume, same file index) has that fingerprint and is not read
    again. Every other file is hashed.
    """
    root=stage._plain_chain(root)
    raw=stage._read_plain(root/'components.json',stage.MAX_MANIFEST)
    value=stage._json(raw)
    stage.require(value.get('schema')=='PGN_COMPONENT_MANIFEST_V1' and
                  value.get('network') in ('testnet','main'),'Invalid cohort inventory')
    components=value.get('components');stage.require(type(components)is list and 1<=len(components)<=4,'Invalid cohort components')
    primary=primary_programs(value.get('platform','windows-x86_64'))
    names,seen,total={},set(),0
    for component in components:
        identity=component['id'];stage.require(identity in COMPONENT_PREFIX and identity not in seen,'Duplicate/unknown cohort component');seen.add(identity);stage._version(component['version'])
        rows=component['files'];stage.require(type(rows)is list and 1<=len(rows)<=stage.MAX_ENTRIES,'Unbounded cohort inventory')
        for row in rows:
            relative=COMPONENT_PREFIX[identity]+row['path'];stage._code_path('payload/'+identity+'/'+relative,identity)
            stage.require(type(row['bytes'])is int and 0<=row['bytes']<=stage.MAX_FILE and type(row['sha256'])is str and stage.DIGEST.fullmatch(row['sha256']),'Invalid cohort file identity')
            stage.require(relative.casefold()not in names,'Overlapping cohort path')
            path=stage._plain_chain(root/relative)
            if path.exists():
                stage.require(path.is_relative_to(root)and path.is_file()and path.stat().st_size==row['bytes']<=stage.MAX_FILE,f'Cohort file size/path differs: {identity}: {relative}')
                source,verified=(linked or {}).get(relative,(None,None))
                if not (verified==row['sha256'] and _same_file(path,source)):
                    stage.require(_digest(path)==row['sha256'],f'Cohort file fingerprint differs: {identity}: {relative}')
            else:
                if missing is None:
                    raise MissingCohortFile(f'Cohort code file missing: {identity}: {relative}. Install a complete verified Horizon package.')
                missing.append(relative.casefold())
            names[relative.casefold()]=dict(relative=relative,file=path,component=identity,bytes=row['bytes'],sha256=row['sha256'])
            total+=row['bytes'];stage.require(total<=stage.MAX_CACHE,'Cohort byte budget exceeded')
        stage.require(primary[identity].casefold()in names,'Cohort primary is absent')
        if value.get('platform')=='linux-x86_64' and primary[identity].casefold() not in (missing or ()):
            stage.require(names[primary[identity].casefold()]['file'].stat().st_mode&0o100,'Linux primary is not executable')
    actual=set()
    def scan_error(error):
        # os.walk normally hides unreadable subdirectories.
        raise error
    for base,dirs,files in os.walk(root,followlinks=False,onerror=scan_error):
        if legacy_portable and Path(base)==root:
            if 'data' in dirs:
                stage.require(not stage._linked(root/'data'),'Linked legacy data directory')
                dirs.remove('data')
            # These old UI backups were never a source of runtime code.
            files=[name for name in files if not re.fullmatch(r'PGN-Horizon\.before-[a-z0-9-]+\.exe',name,re.I)]
        for name in dirs+files:stage.require(not stage._linked(Path(base)/name),'Linked cohort entry')
        for name in files:
            relative=(Path(base)/name).relative_to(root).as_posix()
            folded=relative.casefold()
            stage.require(folded not in actual,
                f'Undeclared cohort files: two paths differ only in case, including {relative}.')
            actual.add(folded)
    expected=(set(names)-set(missing or ()))|{'components.json'}
    if actual!=expected:
        # Tell the user which files block the update, and what to do (UF, 10 Dec): the refusal stays.
        show=lambda rows:', '.join(sorted(rows)[:5])+(f' (and {len(rows)-5} more)' if len(rows)>5 else '')
        extra=actual-expected
        # The instruction comes first: Horizon shows at most 512 characters of this text.
        stage.require(not extra,f'Undeclared cohort files: move these files out of {root}, then install the update again. '
                      f'They do not belong to Horizon: {show(extra)}.')
        stage.require(False,'Undeclared cohort files')
    return value,names,stage.sha(raw),total


class CohortStore:
    def __init__(self,root,context,context_sha256,*,running_base=None,before_preparation=False):
        self.root=stage._plain_chain(root);self.context=context;self.context_sha256=context_sha256
        self.running_base=stage._plain_chain(running_base)if running_base is not None else None
        self.commit_warning=''
        self.before_preparation=before_preparation
        self.retention=dict(removed=0,in_use=0)
        stage.require(stage._read_plain(self.root/'.owner',128)==MARKER,'Not an owned installation store')
        self._quota()
        # On subsequent updates the protected running code is itself a cohort
        # in this owned store. Permit exactly that verified selected code root,
        # never a wallet/data root or arbitrary nested directory. Download and
        # staging caches retain the stricter, non-overlap rule.
        # Preparation and installation verify the files under their locked
        # snapshots before using them. Here only the owned selector is needed
        # for the overlap check.
        if before_preparation:
            _,selected=self._read_selection()
        else:
            selected=Path(self.current()['cohort'])
        # The selected base and its files, verified by activate() under its lock.
        self._base_verified_under_lock=None
        for name in context['protected_roots']:
            protected=stage._plain_chain(name)
            if protected.is_relative_to(self.root):
                stage.require(protected==selected and protected.parent==self.root/'cohorts',
                    'Only selected immutable code may be protected inside the installation store')
            else:stage._cache_path(self.root,dict(protected_roots=[str(protected)]))

    @classmethod
    def initialize(cls,root,base,context,context_sha256,*,running_base=None):
        root=stage._cache_path(root,context);base=stage._plain_chain(base)
        portable=cls._legacy_portable(root,context,base,running_base)
        value,files,digest,_=inventory(base,legacy_portable=True) if portable else inventory(base)
        verify_cohort_edition(base,context,files)
        stage.require(value['network']==context['network'] and value.get('platform','windows-x86_64')==context['platform'],'Base cohort network or platform differs')
        with locked_cache(root.parent,wait_seconds=5,lock_name='.pgn-install-init.lock'):
            if not os.path.lexists(root/'current.json'):
                cls._publish_initial_store(root,base,context,digest,running_base)
        return cls(root,context,context_sha256,running_base=running_base)

    @staticmethod
    def _publish_initial_store(root,base,context,digest,running_base):
        # Older updaters could stop after creating the directory or .owner.
        # Resume only from the verified running base and these initial states.
        resume=root.exists()
        if resume:
            stage.require(running_base is not None and base==stage._plain_chain(running_base)
                          and {p.name for p in root.iterdir()}<={'.owner'}
                          and (not os.path.lexists(root/'.owner') or stage._read_plain(root/'.owner',128)==MARKER),
                          'Installation store already exists')
        # The CLI treats the existence of this directory as a completed
        # initialization. Publish the owner and selector together, even on
        # the very first update from an unpacked installation.
        pending=root.with_name('.pending-'+uuid.uuid4().hex)
        pending.mkdir(mode=0o700)
        try:
            with (pending/'.owner').open('xb') as owner:
                owner.write(MARKER);owner.flush();os.fsync(owner.fileno())
            _write(pending/'current.json',dict(schema='PGN_ACTIVE_COHORT_V1',network=context['network'],
                genesis_hash=context['genesis_hash'],cohort=str(base),inventory_sha256=digest,
                sequence=context['minimum_sequence'],previous=None))
            if resume:
                # The hard link publishes a fully written file, with no
                # replace even if another first-time writer won the race.
                if not os.path.lexists(root/'.owner'):
                    os.link(pending/'.owner',root/'.owner')
                stage.require({p.name for p in root.iterdir()}=={'.owner'}
                              and stage._read_plain(root/'.owner',128)==MARKER,
                              'Incomplete installation changed during recovery')
                os.link(pending/'current.json',root/'current.json')
            else:
                stage._publish_pending(pending,root,lambda:False)
        finally:
            if pending.exists():stage._remove_pending(pending,root.parent)

    @staticmethod
    def _legacy_portable(store,context,base,running_base):
        if (context['platform']!='windows-x86_64' or running_base is None
                or base!=stage._plain_chain(running_base) or base.is_relative_to(store)):
            return False
        return {base,base/'data'}.issubset(map(stage._plain_chain,context['protected_roots']))

    def source_inventory(self,base):
        portable=self._legacy_portable(self.root,self.context,base,self.running_base)
        verified=inventory(base,legacy_portable=True) if portable else inventory(base)
        verify_cohort_edition(base,self.context,verified[1])
        return verified

    def _quota(self,additional=0):
        # A store spans years of updates. Retention is based on live references,
        # not a lifetime byte/file count. Admission charges actual free space.
        for base,dirs,files in os.walk(self.root,followlinks=False):
            for name in dirs+files:stage.require(not stage._linked(Path(base)/name),'Linked installation-store entry')
        if additional:
            stage.require(shutil.disk_usage(self.root).free>=additional+16*1024*1024,'Insufficient installation disk space')

    def _ensure_preparation_space(self,current,required):
        self._quota()
        minimum=required+16*1024*1024
        if shutil.disk_usage(self.root).free<minimum:
            self._prune_retired(current)
            stage.require(shutil.disk_usage(self.root).free>=minimum,'Insufficient installation disk space')

    def _evidence_path(self):
        return stage._plain_chain(self.root/'prepared'/(self.context_sha256+'.release.json'))

    def _remember_prepared(self,candidate,evidence=None):
        root=self.root/'prepared';root.mkdir(exist_ok=True)
        # The signed release files go first: a reference never names
        # evidence of another release. Without evidence, install checks online.
        if evidence is not None:
            _write(self._evidence_path(),evidence,MAX_EVIDENCE)
        else:
            self._evidence_path().unlink(missing_ok=True)
        _write(root/(self.context_sha256+'.json'),dict(schema='PGN_PREPARED_REFERENCE_V1',candidate=candidate))
        return candidate

    def _prepared_evidence(self):
        path=self._evidence_path()
        if not path.is_file():return None
        raw=stage._read_plain(path,MAX_EVIDENCE)
        try:return json.loads(raw,object_pairs_hook=stage._pairs)
        except (UnicodeError,ValueError,RecursionError):return None

    def _bind_prepared(self,reference,manifest,chosen,base_cohort,writer_wait):
        """The saved preparation, if it is exactly this authenticated release."""
        with locked_cache(self.root,wait_seconds=writer_wait):
            if not reference.is_file():return None
            before,selected=self._read_selection()
            self.require_resolved_transaction(before)
            base=stage._plain_chain(base_cohort)
            if base!=selected:return None
            # The selected manifest binds the preparation. activate() verifies
            # every file of this base under its lock before anything is stopped.
            try:raw=stage._read_plain(selected/'components.json',stage.MAX_MANIFEST)
            except FileNotFoundError:return None
            stage.require(stage.sha(raw)==before['inventory_sha256'],'Selected cohort changed')
            old=stage._json(raw)
            stage.require(old['network']==self.context['network']and
                old.get('platform','windows-x86_64')==self.context['platform'],'Running base network or platform differs')
            versions={item['id']:item['version']for item in old['components']}
            stage.require(all(versions.get(item['id'])==item['version'] for item in self.context['installed']),
                'Installed versions changed since the update request')
            value=stage._json(stage._read_plain(reference,stage.MAX_MANIFEST))
            stage.require(type(value)is dict and value.get('schema')=='PGN_PREPARED_REFERENCE_V1',
                'Unknown prepared reference retained')
            saved=value.get('candidate')
            if type(saved)is not dict:return None
            key=saved.get('cohort_key_sha256')
            if type(key)is not str or not stage.DIGEST.fullmatch(key):return None
            destination=self.root/'cohorts'/key[:20]
            _,_,expected_digest=self._merged_preparation(old,manifest,set(chosen))
            candidate=dict(schema='PGN_PREPARED_COHORT_V1',cohort=str(destination),
                inventory_sha256=expected_digest,expected_current=before,base_cohort=str(base),
                sequence=manifest['sequence'],selected=sorted(chosen),cohort_key_sha256=key)
            if saved!=candidate or not destination.is_dir():return None
            # Only return the authenticated declaration. The native preflight
            # verifies the files against its digest before any loader runs.
            return candidate

    def _merged_preparation(self,old,manifest,chosen):
        rows={component['id']:component for component in old['components'] if component['id'] not in chosen}
        # A dependency may already be installed with the requested version
        # and ABI, yet have different bytes. When this catalogue supplies
        # its exact Core, compare the entire retained inventory with it.
        signed_core=next((c for c in manifest['components'] if c['id']=='core'),None)
        if signed_core is not None and 'core' not in chosen and any(
                dep['id']=='core' and dep['version']==signed_core['version']
                for c in manifest['components'] if c['id'] in chosen
                for dep in c['dependencies']):
            local=rows.get('core',{})
            prefix='payload/core/'+COMPONENT_PREFIX['core']
            retained=sorted((prefix+f['path'],f['bytes'],f['sha256'])
                            for f in local.get('files',()))
            declared=sorted((f['path'],f['bytes'],f['sha256']) for f in signed_core['files'])
            stage.require(local.get('version')==signed_core['version'] and retained==declared,
                'Installed Core differs from the signed dependency. Include Core in this update.')
        payload={}
        for component in manifest['components']:
            identity=component['id']
            if identity not in chosen:continue
            prefix=COMPONENT_PREFIX[identity];new_rows=[]
            for file in component['files']:
                relative='/'.join(file['path'].split('/')[2:])
                stage.require(relative.startswith(prefix),'Component layout differs')
                stage.require(relative not in payload,'Component install path overlaps')
                payload[relative]=file['path']
                new_rows.append(dict(path=relative[len(prefix):],bytes=file['bytes'],sha256=file['sha256']))
            rows[identity]=dict(id=identity,version=component['version'],files=new_rows)
        merged=dict(schema='PGN_COMPONENT_MANIFEST_V1',release_version=manifest['release_version'],
            network=manifest['network'],published=True,components=[rows[k]for k in sorted(rows)])
        if self.context['platform']=='linux-x86_64' or 'platform' in old:
            merged['platform']=self.context['platform']
        digest=stage.sha((json.dumps(merged,sort_keys=True,separators=(',',':'))+'\n').encode())
        return merged,payload,digest

    def reuse_prepared_install(self,client,selected,base_cohort,*,writer_wait=0):
        import horizon_update_progress as progress
        stage.require(client.context==self.context and client.context_sha256==self.context_sha256,'Authentication client context differs')
        reference=stage._plain_chain(self.root/'prepared'/(self.context_sha256+'.json'))
        if not reference.is_file():return None
        # Install exactly the release that was downloaded and shown. Its own
        # signed metadata, kept with the preparation, is verified again here
        # (signatures, versions, expiry) without the network. A newer release
        # published meanwhile is not installed by this path.
        evidence=self._prepared_evidence()
        if evidence is not None and hasattr(client,'verify_release_evidence'):
            from tuf.api.exceptions import RepositoryError,DownloadError
            from tuf.api.serialization import DeserializationError
            try:
                manifest,chosen=client.verify_release_evidence(evidence,selected)
            except (RepositoryError,DownloadError,DeserializationError,stage.StageError):
                manifest=None
            if manifest is not None:
                progress.report('verify',completed=0,total=0,force=True)
                candidate=self._bind_prepared(reference,manifest,chosen,base_cohort,writer_wait)
                if candidate is not None:return candidate
        # Older preparations, or expired evidence: authenticate online. Lock
        # in the same order as prepare(): cache, then installation store.
        with client.authenticated_manifest(selected) as (manifest,chosen):
            progress.report('verify',completed=0,total=0,force=True)
            return self._bind_prepared(reference,manifest,chosen,base_cohort,writer_wait)

    def _retention_roots(self,current):
        roots={stage._plain_chain(current['cohort'])}
        if current.get('previous'):roots.add(stage._plain_chain(current['previous']['cohort']))
        folder=self.root/'prepared'
        if folder.exists():
            for path in list(folder.iterdir()):
                if re.fullmatch(r'\.[0-9a-f]{64}(?:\.release)?\.json\.[0-9a-f]{32}\.pending',path.name):
                    # Scratch file of an interrupted atomic write.
                    stage.require(stage._plain_chain(path).is_file(),'Unknown prepared reference retained')
                    path.unlink();continue
                if re.fullmatch(r'[0-9a-f]{64}\.release\.json',path.name):
                    # Signed release files; kept only with their reference.
                    if not (folder/path.name.replace('.release.json','.json')).exists():path.unlink(missing_ok=True)
                    continue
                stage.require(re.fullmatch(r'[0-9a-f]{64}\.json',path.name),'Unknown prepared reference retained')
                value=stage._json(stage._read_plain(path,stage.MAX_MANIFEST))
                stage.require(value.get('schema')=='PGN_PREPARED_REFERENCE_V1','Unknown prepared reference retained')
                candidate=value['candidate']
                evidence=folder/path.name.replace('.json','.release.json')
                if candidate['expected_current']!=current:
                    path.unlink();evidence.unlink(missing_ok=True);continue
                target=stage._plain_chain(candidate['cohort'])
                stage.require(target.parent==self.root/'cohorts'and re.fullmatch(r'[0-9a-f]{20}',target.name),'Prepared reference escaped installation store')
                if not target.exists():path.unlink();evidence.unlink(missing_ok=True);continue
                stage.require(inventory(target)[2]==candidate['inventory_sha256'],'Prepared reference changed')
                roots.add(target)
        return roots

    def _finish_retirement(self,receipt,roots):
        value=stage._json(stage._read_plain(receipt,stage.MAX_MANIFEST))
        stage.require(value.get('schema')=='PGN_COHORT_RETIREMENT_V1'and
            re.fullmatch(r'[0-9a-f]{20}',value['original'])and
            value['quarantine']=='.retired-'+receipt.stem,'Unknown retirement retained')
        original=self.root/'cohorts'/value['original'];trash=self.root/'cohorts'/value['quarantine']
        if original in roots or trash in roots:
            if trash.exists()and not original.exists():os.rename(trash,original)
            receipt.unlink();return False
        if not trash.exists():
            if not original.exists():receipt.unlink();return True
            stage.require(inventory(original)[2]==value['inventory_sha256'],'Retiring inventory changed')
            os.rename(original,trash)
        stage.require(not original.exists(),'Ambiguous retired code retained')
        try:
            remaining=self._retirement_files(trash,value)
            # Quarantine closes the old launch path. Observe again so a
            # process starting just before the rename is retained too.
            busy=cohort_in_use(trash,remaining,original=original)
        except Exception:
            # No deletion has begun. Restore the path on an unknown result,
            # including a permission change or a process-observation failure.
            if not value.get('deletion_started'):
                os.rename(trash,original);receipt.unlink()
            raise
        if busy:
            if not value.get('deletion_started'):
                os.rename(trash,original);receipt.unlink()
            return False
        value['deletion_started']=True;_write(receipt,value)
        for p in remaining:stage._plain_chain(p).unlink()
        for base,dirs,files in os.walk(trash,topdown=False):Path(base).rmdir()
        receipt.unlink();return True

    def _retirement_files(self,trash,value):
        expected={}
        for row in value['files']:
            relative=row['path']
            if relative!='components.json':stage._code_path('payload/'+row['component']+'/'+relative,row['component'])
            stage.require(relative.casefold()not in expected and stage.DIGEST.fullmatch(row['sha256'])and type(row['bytes'])is int and 0<=row['bytes']<=stage.MAX_MANIFEST+stage.MAX_FILE,'Invalid retirement file retained')
            expected[relative.casefold()]=row
        allowed_dirs={parent.as_posix()for row in expected.values()for parent in Path(row['path']).parents if parent!=Path('.')}
        remaining=[]
        for base,dirs,files in os.walk(trash,followlinks=False):
            for name in dirs:
                p=stage._plain_chain(Path(base)/name)
                stage.require(p.relative_to(trash).as_posix()in allowed_dirs,'Undeclared retired directory retained')
            for name in files:
                p=stage._plain_chain(Path(base)/name);row=expected.get(p.relative_to(trash).as_posix().casefold())
                stage.require(row is not None and p.stat().st_size==row['bytes']and _digest(p)==row['sha256'],'Changed or undeclared retired file retained')
                remaining.append(p)
        return remaining

    def _prune_retired(self,current,*,max_entries=None):
        """Called with the store writer lock. A cleanup failure cannot undo a commit."""
        result=dict(removed=0,in_use=0)
        def has_budget():
            return max_entries is None or result['removed']+result['in_use']<max_entries
        try:
            self.require_resolved_transaction(current)
            roots=self._retention_roots(current)
            journal=self.root/'retirements';journal.mkdir(exist_ok=True)
            for receipt in list(journal.iterdir()):
                # A killed worker can leave only the atomic writer's scratch
                # file. The published receipt remains authoritative.
                if re.fullmatch(r'\.[0-9a-f]{32}\.json\.[0-9a-f]{32}\.pending',receipt.name):
                    stage.require(stage._plain_chain(receipt).is_file(),'Unknown retirement journal retained')
                    receipt.unlink()
                    continue
                if not has_budget():break
                stage.require(re.fullmatch(r'[0-9a-f]{32}\.json',receipt.name),'Unknown retirement journal retained')
                result['removed'if self._finish_retirement(receipt,roots)else'in_use']+=1
            cohorts=self.root/'cohorts'
            candidates=list(cohorts.iterdir())if cohorts.exists()else []
            if max_entries is not None:
                transaction=self.root/'transaction.json'
                if transaction.is_file():
                    frame=stage._json(stage._read_plain(transaction,stage.MAX_MANIFEST))
                    previous=frame.get('before',{}).get('previous')or {}
                    candidate=frame.get('candidate')or {}
                    if frame.get('state')in ('committed','starting_candidate')and type(candidate)is dict and (
                        candidate.get('cohort'),candidate.get('inventory_sha256')
                    )==(current['cohort'],current['inventory_sha256']):
                        # Start with the cohort displaced by this installation.
                        hint=previous.get('cohort')
                        candidates.sort(key=lambda path:str(path)!=hint)
            for path in candidates:
                if not has_budget():break
                if not re.fullmatch(r'[0-9a-f]{20}',path.name)or path in roots:continue
                value,files,digest,_=inventory(path)
                stage.require(value['network']==self.context['network']and value.get('platform','windows-x86_64')==self.context['platform'],'Retiring code belongs to another network/platform')
                if cohort_in_use(path,[x['file']for x in files.values()]+[path/'components.json']):result['in_use']+=1;continue
                token=uuid.uuid4().hex;receipt=journal/(token+'.json')
                rows=[dict(path=x['relative'],component=x['component'],bytes=x['bytes'],sha256=x['sha256'])for x in files.values()]
                rows.append(dict(path='components.json',bytes=(path/'components.json').stat().st_size,sha256=digest))
                _write(receipt,dict(schema='PGN_COHORT_RETIREMENT_V1',original=path.name,quarantine='.retired-'+token,inventory_sha256=digest,files=rows))
                result['removed'if self._finish_retirement(receipt,roots)else'in_use']+=1
        except Exception as error:
            self.commit_warning+=' Old-program cleanup deferred: '+str(error)[:240]
        self.retention=result
        return result

    def _read_selection(self):
        value=stage._json(stage._read_plain(self.root/'current.json',stage.MAX_MANIFEST))
        stage.require(value.get('schema')=='PGN_ACTIVE_COHORT_V1'and value.get('network')==self.context['network']and value.get('genesis_hash')==self.context['genesis_hash'],'Selector context differs')
        stage.require(type(value.get('cohort'))is str and Path(value['cohort']).is_absolute()and
            type(value.get('inventory_sha256'))is str and stage.DIGEST.fullmatch(value['inventory_sha256'])and
            type(value.get('sequence'))is int and 0<=value['sequence']<2**63,'Invalid selected cohort identity')
        return value,stage._plain_chain(value['cohort'])

    def verified_running_base(self, base):
        """Bind the exact selected base and the file identities from one scan.

        During activate() that scan is the one it made under the same lock.
        """
        value,selected=self._read_selection()
        stage.require(selected==base,'Running code is not the selected cohort')
        if self._base_verified_under_lock is not None and self._base_verified_under_lock[0]==value:
            return value,self._base_verified_under_lock[1]
        _,files,digest,_=self.source_inventory(selected)
        stage.require(digest==value['inventory_sha256'],'Selected cohort changed')
        return value,files

    def current(self):
        return self._current_with_inventory()[0]

    def selector(self):
        """The selected cohort as recorded, for a result. Verifies no file."""
        return self._read_selection()[0]

    @contextmanager
    def _base_verification_scope(self):
        try:yield
        finally:self._base_verified_under_lock=None

    def _current_with_inventory(self):
        value,selected=self._read_selection()
        alternate=self.running_base is not None and self.running_base!=selected
        if alternate and not stage._plain_chain(selected/'components.json').exists():
            self._running_package_versions()
            return value,None
        try:
            selected_inventory=self.source_inventory(selected)
        except MissingCohortFile:
            if not alternate:
                raise
            # Reuse the alpha preparation path for a complete newer package.
            # The incomplete selector is metadata only until native adoption.
            self._verify_former_package(value,self._running_package_versions(),allow_missing=True)
            return value,None
        stage.require(selected_inventory[2]==value['inventory_sha256'],'Selected cohort changed')
        return value,selected_inventory

    def _running_package_versions(self):
        actual,_,_,_=self.source_inventory(self.running_base)
        stage.require(actual['network']==self.context['network']and actual.get('platform','windows-x86_64')==self.context['platform'],'Running base network or platform differs')
        versions={c['id']:c['version']for c in actual['components']}
        stage.require(versions=={c['id']:c['version']for c in self.context['installed']},'Running base differs from installed component context')
        return versions

    def _verify_former_package(self,selector,versions,*,allow_missing=False):
        missing=[] if allow_missing else None
        former,_,digest,_=inventory(Path(selector['cohort']),missing=missing)
        stage.require(digest==selector['inventory_sha256'],'Selected cohort changed')
        stage.require(former['network']==self.context['network']and former.get('platform','windows-x86_64')==self.context['platform'],'Selected cohort network or platform differs')
        for component in former['components']:
            version=versions.get(component['id'])
            stage.require(version is not None and not stage._older(version,component['version']),
                          'Open your current Horizon installation before applying this update.')
        if missing:
            stage.require(any(stage._older(c['version'],versions[c['id']])for c in former['components']),
                          'Open a complete newer Horizon package before applying this update.')

    def require_resolved_transaction(self,current=None):
        """Never overwrite the only recovery frame after an interrupted helper."""
        journal=self.root/'transaction.json'
        if not journal.exists():return
        value=stage._json(stage._read_plain(journal,stage.MAX_MANIFEST))
        stage.require(type(value)is dict and value.get('schema')=='PGN_COHORT_ACTIVATION_V1',
            'Unknown installation recovery journal; existing files retained')
        current=self.current()if current is None else current
        state=value.get('state');reference=None
        if self._selector_commits_transaction(value,current):return
        if state=='committed':reference=value.get('candidate')
        elif state in ('shutdown_failed','shutdown_refused','startup_failed','activation_failed','recovered_previous')and value.get('restoration_completed')is True:
            reference=value.get('before')
        if not(type(reference)is dict and
            reference.get('cohort')==current.get('cohort')and
            reference.get('inventory_sha256')==current.get('inventory_sha256')):
            raise RecoveryRequired('An interrupted installation requires recovery; its transaction and backups have been retained')

    def _selector_commits_transaction(self,transaction,current):
        """The fsynced selector is the commit point; its final receipt may fail.

        A mere matching path is insufficient. Require the complete intended
        selector, original frame, inventory, sequence and context. This cannot
        promote a prepared-only transaction or an unrelated manual selector.
        """
        if transaction.get('state')!='starting_candidate':return False
        before=transaction.get('before');candidate=transaction.get('candidate')
        if not(type(before)is dict and type(candidate)is dict and
               candidate.get('expected_current')==before and
               before.get('network')==self.context['network'] and
               before.get('genesis_hash')==self.context['genesis_hash']):return False
        previous_sequence=before.get('sequence');sequence=candidate.get('sequence')
        if not(type(previous_sequence)is int and type(sequence)is int and
               0<=previous_sequence<=sequence<2**63):return False
        if type(candidate.get('cohort'))is not str or stage._plain_chain(candidate['cohort']).parent!=self.root/'cohorts':return False
        expected=dict(schema='PGN_ACTIVE_COHORT_V1',network=self.context['network'],
            genesis_hash=self.context['genesis_hash'],cohort=candidate.get('cohort'),
            inventory_sha256=candidate.get('inventory_sha256'),sequence=sequence,
            previous={k:v for k,v in before.items()if k!='previous'})
        return current==expected

    def prepare(self,client,selected,*,base_cohort=None,verify_running_base=None,retain_download=False,writer_wait=0):
        # Never accept a caller-created boolean "authenticated" receipt.
        stage.require(client.context==self.context and client.context_sha256==self.context_sha256,'Authentication client context differs')
        if base_cohort is not None:
            verify_cohort_edition(Path(base_cohort),self.context)
        with locked_cache(self.root,wait_seconds=writer_wait):
            # This check preserves the recovery journal and rejects an unresolved
            # transaction before fetching. It only compares selector identities.
            # The subsequent locked snapshot checks the actual code inventory.
            if self.before_preparation:
                selector,_=self._read_selection()
                self.require_resolved_transaction(selector)
            else:
                self.require_resolved_transaction()
        if (self.before_preparation and self.context['platform']=='windows-x86_64' and
            getattr(client,'github_ranges',False)):
            from horizon_update_ranges import RangeUnavailable
            try:
                return self._prepare_ranged_components(client,selected,base_cohort,writer_wait)
            except RangeUnavailable:
                # Old clients, mirrors without Range support and files we
                # cannot reuse keep the full authenticated ZIP path. Files
                # already received by range stay in the cache for later.
                pass
        # Hold the download-cache lock through every stage read/copy. A second
        # helper must not reclaim our authenticated source after prepare returns.
        with client.prepared(selected,discard_after=not retain_download) as receipt:
            return self._prepare_authenticated_receipt(receipt,base_cohort=base_cohort,verify_running_base=verify_running_base,writer_wait=writer_wait,
                evidence=getattr(client,'release_evidence',None))

    @staticmethod
    def _kept_member(path,spec):
        """A selected file kept from an earlier attempt, re-verified in full."""
        try:
            if not(path.is_file()and path.stat().st_size==spec['bytes']):return False
            return _digest(path)==spec['sha256']
        except OSError:
            return False

    def _prepare_ranged_components(self,client,selected,base_cohort,writer_wait):
        import horizon_update_progress as progress
        from horizon_update_ranges import RangeUnavailable, authenticated_component_changes, copy_changed_member
        selector,base=self._read_selection()
        if (base_cohort is None or stage._plain_chain(base_cohort)!=base or base.parent!=self.root/'cohorts'):
            raise RangeUnavailable("No managed Windows base for selected preparation")
        local_manifest=base/'components.json'
        try:
            raw=stage._read_plain(local_manifest,stage.MAX_MANIFEST)
        except (FileNotFoundError,stage.StageError) as error:
            if not local_manifest.exists():
                raise RangeUnavailable("The prior cohort changed during recovery") from error
            raise
        if stage.sha(raw)!=selector['inventory_sha256']:
            raise RangeUnavailable("The local manifest changed before download")
        # This read is only a selection hint. The later writer section verifies
        # the selector and all file bytes before it can reuse any candidate file.
        local=stage._json(raw)
        hint={f"payload/{component['id']}/{COMPONENT_PREFIX[component['id']]}{row['path']}":(row['bytes'],row['sha256'])
              for component in local['components'] for row in component['files']}
        kept={}
        with client.selected_windows_components(selected) as (receipt,manifest,source), ExitStack() as download:
            evidence=getattr(client,'release_evidence',None)
            # This base and release were already prepared: download nothing.
            key=stage.sha(json.dumps([selector['inventory_sha256'],receipt['manifest_sha256'],
                sorted(receipt['selection'])],separators=(',',':')).encode())
            if (self.root/'cohorts'/key[:20]).is_dir():
                return self._prepare_authenticated_receipt(receipt,base_cohort=base,writer_wait=writer_wait,
                    range_payload=(manifest,selector,{},hint),evidence=evidence)
            progress.report('download',completed=0,total=0,force=True)
            prepared={}
            with authenticated_component_changes(source,manifest,self.context,selected,hint) as (archive,changed):
                kept={name:client.member_path(spec['sha256']) for name,spec in changed.items()}
                verified={}
                missing={}
                for name,spec in changed.items():
                    path=kept[name]
                    if path not in verified:
                        verified[path]=self._kept_member(path,spec)
                        if not verified[path]:missing[path]=name
                size=sum(changed[name]['bytes'] for name in missing.values())
                # The compressed prefix and the verified output briefly coexist.
                prefix=max((archive.getinfo(name).compress_size for name in missing.values()),default=0)
                if size>source.MEMBER_BUDGET or size+prefix+16*1024*1024>shutil.disk_usage(client.cache).free:
                    raise RangeUnavailable("Selected download exceeds the staging budget")
                partial=client.partial_path(receipt['archive_sha256'])
                if partial.is_file() and source.length-partial.stat().st_size<=size:
                    # Continuing the interrupted full package is shorter.
                    raise RangeUnavailable("An interrupted full download is closer to completion")
                totals={}
                completed={}
                for name,spec in changed.items():
                    component=name.split('/')[1]
                    totals[component]=totals.get(component,0)+spec['bytes']
                    if verified[kept[name]]:completed[component]=completed.get(component,0)+spec['bytes']
                for name,spec in changed.items():
                    component=name.split('/')[1]
                    path=kept[name]
                    discard_prefix=getattr(source,'discard_member_prefix',None)
                    offset=archive.getinfo(name).header_offset
                    if not verified[path]:
                        def received(count,component=component):
                            completed[component]=completed.get(component,0)+count
                            progress.report('download',component=component,completed=completed[component],
                                            total=totals[component])
                        pending=client.targets/('.pending-download-'+uuid.uuid4().hex)
                        try:
                            with pending.open('xb') as output:
                                copy_changed_member(archive,name,spec,output,received)
                                output.flush();os.fsync(output.fileno())
                            # Verified against its signed length and hash; kept
                            # under that hash so a later attempt need not fetch it.
                            os.replace(pending,path)
                            verified[path]=True
                        except RangeUnavailable:
                            if discard_prefix is not None:discard_prefix(offset)
                            raise
                        finally:
                            pending.unlink(missing_ok=True)
                    elif path in missing:
                        completed[component]=completed.get(component,0)+spec['bytes']
                    if discard_prefix is not None:discard_prefix(offset)
                    prepared[name]=download.enter_context(path.open('rb'))
                    progress.report('download',component=component,completed=completed.get(component,0),
                                    total=totals[component],force=True)
            result=self._prepare_authenticated_receipt(receipt,base_cohort=base,writer_wait=writer_wait,
                range_payload=(manifest,selector,prepared,hint),evidence=evidence)
            # The prepared cohort now holds these bytes. Release readers and
            # reclaim while still holding the download-cache writer lock.
            download.close()
            for path in set(kept.values()):
                try:path.unlink(missing_ok=True)
                except OSError:pass
        return result

    def _prepare_authenticated_receipt(self,receipt,*,base_cohort=None,verify_running_base=None,writer_wait=0,range_payload=None,evidence=None):
        import horizon_update_progress as progress
        stage.require(receipt['publisher_authenticated']and receipt['context_sha256']==self.context_sha256,'Authenticated preparation required')
        progress.report('prepare',completed=0,total=0,force=True)
        chosen=set(receipt['selection'])
        if range_payload is None:
            source=Path(receipt['stage'])
            plan=stage.verify_stage(source,receipt['manifest_sha256'],self.context,self.context_sha256)
            manifest=stage._json(stage._read_plain(source/'component-bundle.json',stage.MAX_MANIFEST))
            stage.require(chosen==set(plan['selected_with_dependencies']),'Selection differs from authenticated stage')
        else:
            from horizon_update_ranges import RangeUnavailable
            manifest,expected_selector,downloaded,hint=range_payload
        with locked_cache(self.root,wait_seconds=writer_wait):
            if range_payload is not None and self._read_selection()[0]!=expected_selector:
                raise RangeUnavailable("The selected base changed during download")
            before,selected_inventory=self._current_with_inventory()
            self.require_resolved_transaction(before)
            base=stage._plain_chain(base_cohort if base_cohort is not None else before['cohort'])
            # The selector already authenticated this exact cohort under this writer lock.
            if selected_inventory is not None and base==Path(before['cohort']):
                old,old_files,base_digest,_=selected_inventory
            else:
                old,old_files,base_digest,_=self.source_inventory(base)
            stage.require(old['network']==self.context['network'] and old.get('platform','windows-x86_64')==self.context['platform'],'Running base network or platform differs')
            key=stage.sha(json.dumps([base_digest,receipt['manifest_sha256'],sorted(chosen)],separators=(',',':')).encode())
            cohorts=self.root/'cohorts';destination=cohorts/key[:20]
            if range_payload is not None and 'ui' in chosen:
                ui_files={row['path']:row for component in manifest['components'] if component['id']=='ui'
                          for row in component['files']}
                descriptor=stage.ui_deployment_entry(ui_files,self.context)
                if descriptor is not None:
                    member=descriptor['path']
                    if member in downloaded:
                        stream=downloaded[member]
                        raw=stream.read(stage.MAX_DEPLOYMENT_DESCRIPTOR+1)
                        stream.seek(0)
                        stage.require_ui_deployment(raw,descriptor,self.context)
                    elif destination.exists():
                        raw=stage._read_plain(destination/stage.DEPLOYMENT_DESCRIPTOR,stage.MAX_DEPLOYMENT_DESCRIPTOR)
                        stage.require_ui_deployment(raw,descriptor,self.context)
                    else:
                        row=old_files.get(stage.DEPLOYMENT_DESCRIPTOR.casefold())
                        stage.require(row is not None and row['sha256']==descriptor['sha256'],
                                      'Update deployment descriptor was not verified in the running UI')
            actual_versions={c['id']:c['version']for c in old['components']}
            for installed in self.context['installed']:
                stage.require(actual_versions.get(installed['id'])==installed['version'],'Installed versions changed since the update request')
            if range_payload is not None and (selected_inventory is None or base!=Path(before['cohort']) or base.parent!=self.root/'cohorts'):
                raise RangeUnavailable("No verified immutable managed Windows base")
            # Reject an incompatible retained Core before adopting a portable
            # installation or publishing any selector change.
            merged,payload,expected_digest=self._merged_preparation(old,manifest,chosen)
            if base!=Path(before['cohort']):
                if selected_inventory is None:
                    stage.require(self.running_base==base,'Incomplete former installation requires the declared running base')
                if stage._plain_chain(Path(before['cohort'])/'components.json').exists():
                    self._verify_former_package(before,actual_versions,allow_missing=selected_inventory is None)
                else:
                    stage.require(self.running_base==base,'Missing former installation requires the declared running base')
                if verify_running_base is not None:
                    # Only explicit installation can adopt an already-running
                    # portable package. Signature/stage validation has completed;
                    # verify its exact native UI identity and application genesis
                    # before changing the baseline. Downloads alone never do so.
                    verify_running_base(base)
                    journal=self.root/'transaction.json'
                    # require_resolved_transaction() above proved this journal
                    # completed. Retire it before the atomic baseline write, so a
                    # crash on either side remains retryable without fabricating
                    # an incomplete activation or overwriting recovery evidence.
                    journal.unlink(missing_ok=True)
                    before=dict(before,cohort=str(base),inventory_sha256=base_digest,previous=None)
                    _write(self.root/'current.json',before)
            cohorts.mkdir(exist_ok=True)
            for abandoned in cohorts.iterdir():
                if re.fullmatch(r'\.pending-[0-9a-f]{32}',abandoned.name):
                    stage._remove_pending(abandoned,cohorts)
            if destination.exists():
                _,_,digest,_=inventory(destination);stage.require(digest==expected_digest,'Existing prepared cohort differs from authenticated files')
                if range_payload is not None:
                    for component in chosen:
                        stage._primary_format(destination/primary_programs(self.context['platform'])[component],self.context['platform'])
                return self._remember_prepared(dict(schema='PGN_PREPARED_COHORT_V1',cohort=str(destination),inventory_sha256=digest,
                    expected_current=before,base_cohort=str(base),sequence=manifest['sequence'],selected=sorted(chosen),cohort_key_sha256=key),evidence)
            # Reuse code only from a verified immutable cohort in this store.
            # A user's unpacked installation or staging cache may be edited;
            # neither is allowed to share backing storage with installed code.
            files={f['relative']:f['file']for f in old_files.values()if f['component']not in chosen}
            range_changes={}
            if range_payload is not None:
                specs={f['path']:f for c in manifest['components'] if c['id'] in chosen for f in c['files']}
            for relative,path in payload.items():
                stage.require(relative not in files,'Component install path overlaps')
                if range_payload is None:
                    files[relative]=source/path
                elif path in downloaded:
                    files[relative]=None
                    range_changes[relative]=(downloaded[path],specs[path]['bytes'])
                else:
                    row=old_files.get(relative.casefold())
                    if row is None or not row['file'].is_file() or (row['bytes'],row['sha256'])!=hint.get(path):
                        raise RangeUnavailable("A reused component file changed during download")
                    files[relative]=row['file']
            reusable={}
            if base.parent==self.root/'cohorts':
                for component in merged['components']:
                    for row in component['files']:
                        relative=COMPONENT_PREFIX[component['id']]+row['path'];old_row=old_files.get(relative.casefold())
                        if old_row and old_row['sha256']==row['sha256'] and old_row['file'].is_file():
                            reusable[relative]=old_row['file']
            ordered=list(files.items())
            def size(name,file):
                return range_changes[name][1] if file is None else file.stat().st_size
            total=sum(size(name,f) for name,f in ordered if name not in reusable)
            self._ensure_preparation_space(before,total+stage.MAX_MANIFEST)
            pending=cohorts/('.pending-'+uuid.uuid4().hex);pending.mkdir()
            linked={}
            try:
                links_enabled=bool(reusable)
                for index,(relative,source_file)in enumerate(ordered):
                    progress.report('prepare',completed=index,total=len(ordered))
                    target=pending/relative;target.parent.mkdir(parents=True,exist_ok=True)
                    if links_enabled and relative in reusable:
                        try:
                            os.link(reusable[relative],target)
                            linked[relative]=(reusable[relative],old_files[relative.casefold()]['sha256'])
                            continue
                        except OSError:
                            # Admit the full remaining copy before allocating
                            # it; never turn unsupported hardlinks into a
                            # partially over-quota installation.
                            stage.require(not target.exists(),'Unresolved code link creation; original files retained')
                            links_enabled=False;remaining=sum(size(name,p) for name,p in ordered[index:])
                            self._ensure_preparation_space(before,remaining+stage.MAX_MANIFEST)
                    if source_file is None:
                        downloaded_file,_=range_changes[relative]
                        with target.open('xb') as output:
                            shutil.copyfileobj(downloaded_file,output,512*1024)
                    else:
                        shutil.copyfile(source_file,target)
                    if self.context['platform']=='linux-x86_64':
                        with target.open('rb') as stream:is_elf=stream.read(4)==b'\x7fELF'
                        if is_elf or relative=='launch-horizon.sh':target.chmod(0o755)
                progress.report('verify',completed=0,total=0,force=True)
                _write(pending/'components.json',merged)
                # Linked files are the base files verified above under this lock.
                _,_,digest,_=inventory(pending,linked=linked)
                stage.require(digest==expected_digest,'Prepared inventory differs from the authenticated manifest')
                if range_payload is not None:
                    for component in chosen:
                        stage._primary_format(pending/primary_programs(self.context['platform'])[component],self.context['platform'])
                self._quota()
                stage._publish_pending(pending,destination,lambda:False)
            finally:
                if pending.exists():stage._remove_pending(pending,cohorts)
            prepared=self._remember_prepared(dict(schema='PGN_PREPARED_COHORT_V1',cohort=str(destination),inventory_sha256=digest,
                expected_current=before,base_cohort=str(base),sequence=manifest['sequence'],selected=sorted(chosen),cohort_key_sha256=key),evidence)
            progress.report('prepare',completed=len(ordered),total=len(ordered),force=True)
            return prepared

    def previous_candidate(self,base_cohort,*,writer_wait=0):
        """The kept previous version, as a candidate for the same safe switch.

        Offline and read-only. Only a cohort this updater installed in its own
        store qualifies, and its complete inventory must still match the digest
        recorded when it was committed. The selector sequence never goes down:
        the anti-rollback floor of later installations is unchanged.
        """
        with locked_cache(self.root,wait_seconds=writer_wait):
            current,snapshot=self._current_with_inventory()
            self.require_resolved_transaction(current)
            stage.require(snapshot is not None and stage._plain_chain(base_cohort)==Path(current['cohort']),
                'Restore the previous version from the Horizon version that is currently selected.')
            previous=current.get('previous')
            stage.require(type(previous)is dict and type(previous.get('cohort'))is str and Path(previous['cohort']).is_absolute()
                and type(previous.get('inventory_sha256'))is str,'No previous version is kept.')
            stage.require(previous.get('network')==self.context['network'] and previous.get('genesis_hash')==self.context['genesis_hash'],
                'The previous version belongs to another network.')
            path=stage._plain_chain(previous['cohort'])
            stage.require(path.parent==self.root/'cohorts' and re.fullmatch(r'[0-9a-f]{20}',path.name) is not None and path.is_dir(),
                'The previous version was not installed by the updater, so it cannot be restored here.')
            changed='The previous version changed on disk, so it cannot be restored.'
            try:
                value,files,digest,_=inventory(path)
            except (OSError,stage.StageError) as error:
                raise stage.StageError(changed) from error
            stage.require(digest==previous['inventory_sha256'],changed)
            verify_cohort_edition(path,self.context,files)
            stage.require(value['network']==self.context['network'] and value.get('platform','windows-x86_64')==self.context['platform'],
                'The previous version belongs to another network or platform.')
            now={c['id']:c['version']for c in snapshot[0]['components']}
            changed=sorted(c['id']for c in value['components']if now.get(c['id'])!=c['version'])
            return dict(schema='PGN_PREPARED_COHORT_V1',cohort=str(path),inventory_sha256=digest,
                expected_current=current,base_cohort=current['cohort'],sequence=current['sequence'],
                selected=changed,rollback=True)

    def activate(self,candidate,drain_owned,start_and_verify,restore_previous,*,writer_wait=0,before_drain=None):
        """Publish only after exact owned shutdown and verified candidate startup.

        The lifecycle callbacks own exact process identities. restore_previous
        stops a failed candidate and restarts the prior UI; it is mandatory,
        including after a startup exception or selector publication failure.
        before_drain(path,inventory) runs on the verified candidate before
        anything is stopped: the native loader preflight.
        """
        with locked_cache(self.root,wait_seconds=writer_wait),self._base_verification_scope():
            self.commit_warning=''
            before,snapshot=self._current_with_inventory();self.require_resolved_transaction(before)
            if snapshot is not None:self._base_verified_under_lock=(before,snapshot[1])
            stage.require(before==candidate['expected_current'],'Installation changed since preparation')
            stage.require(candidate.get('base_cohort',before['cohort'])==before['cohort'],'Prepared portable base requires owned installation verification')
            path=stage._plain_chain(candidate['cohort']);stage.require(path.parent==self.root/'cohorts','Candidate is outside installation store')
            verified=inventory(path);digest=verified[2]
            stage.require(digest==candidate['inventory_sha256'],'Prepared candidate changed')
            verify_cohort_edition(path,self.context,verified[1])
            stage.require(candidate['sequence']>=before['sequence'],'Installation sequence would roll back')
            if before_drain is not None:before_drain(path,verified)
            # Retrying the same candidate can repeat every other field,
            # including the previous selector. Bind the native backup and
            # every recovery receipt to this particular shutdown attempt.
            self.activation_id=uuid.uuid4().hex
            transaction=dict(schema='PGN_COHORT_ACTIVATION_V1',state='prepared',before=before,
                candidate=candidate,restoration_completed=False,activation_id=self.activation_id)
            _write(self.root/'transaction.json',transaction)
            try:
                drained=bool(drain_owned())
            except BaseException:
                # A drain can fail after the UI or Core has already exited.
                # The idempotent lifecycle adapter decides whether restoration
                # is needed; it must never blindly launch a second client.
                try:
                    restore_previous(Path(before['cohort']),path)
                    transaction['restoration_completed']=True
                finally:
                    transaction['state']='shutdown_failed';_write(self.root/'transaction.json',transaction)
                raise
            if not drained:
                restore_previous(Path(before['cohort']),path)
                transaction['restoration_completed']=True
                transaction['state']='shutdown_refused';_write(self.root/'transaction.json',transaction);return False
            restored=False
            try:
                # Shutdown has already completed. A full/locked journal must
                # take the same restoration path as a failed candidate start.
                transaction['state']='starting_candidate';_write(self.root/'transaction.json',transaction)
                healthy=bool(start_and_verify(path))
                if not healthy:
                    restored=True
                    restore_previous(Path(before['cohort']),path)
                    transaction['restoration_completed']=True
                    transaction['state']='startup_failed';_write(self.root/'transaction.json',transaction);return False
                selected=dict(schema='PGN_ACTIVE_COHORT_V1',network=self.context['network'],genesis_hash=self.context['genesis_hash'],cohort=str(path),inventory_sha256=digest,sequence=candidate['sequence'],previous={k:v for k,v in before.items()if k!='previous'})
                _write(self.root/'current.json',selected)
            except BaseException:
                try:
                    if not restored:
                        restored=True
                        restore_previous(Path(before['cohort']),path)
                        transaction['restoration_completed']=True
                finally:
                    transaction['state']='activation_failed';_write(self.root/'transaction.json',transaction)
                raise
            transaction['state']='committed'
            try:_write(self.root/'transaction.json',transaction)
            except OSError:
                # Startup was verified and current.json was already fsynced.
                # Do not roll back healthy code or report an unperformed update
                # merely because this redundant final acknowledgement failed.
                if self.current()!=selected:raise
                self.commit_warning='Update installed; the final installation receipt could not be written. Free disk space or check folder permissions.'
            self._prune_retired(selected)
            return True

    def _nothing_changed(self,lifecycle_journal,transaction):
        """True when this attempt was cut before it changed any file.

        The platform lifecycle records its frame before it stops anything. A
        missing frame, or one left by an earlier installation, proves that the
        running programs were never touched. The profiles are saved in the
        frame before the first of them is written: up to 'drained', Horizon was
        only asked to close, and the version opened since then is whole.
        """
        if lifecycle_journal is None:return False
        path=self.root/lifecycle_journal
        frame=stage._json(stage._read_plain(path,stage.MAX_MANIFEST)) if path.exists() else None
        # Two pre-upgrade records have no activation_id and keep the original
        # comparison.
        if (frame is None or frame.get('before')!=transaction['before'] or
                frame.get('activation_id')!=transaction.get('activation_id')):
            return transaction['state']=='prepared'
        return (transaction['state']in ('prepared','starting_candidate') and
                frame.get('state')in ('prepared','draining','drained') and frame.get('profiles')==[])

    def recover_previous(self,restore_and_verify,*,lifecycle_journal=None):
        """Recover an interrupted transaction without losing its original frame.

        The platform adapter owns graceful process handling and exact profile
        restoration. It must explicitly confirm health before selector recovery.
        No wallet or chain file is opened by this control-store operation.
        """
        with locked_cache(self.root):
            journal=self.root/'transaction.json';raw=stage._read_plain(journal,stage.MAX_MANIFEST)
            transaction=stage._json(raw)
            stage.require(transaction.get('schema')=='PGN_COHORT_ACTIVATION_V1'and
                transaction.get('state')in ('prepared','starting_candidate','shutdown_failed',
                    'shutdown_refused','startup_failed','activation_failed','recovered_previous'),
                'Known interrupted installation required for recovery')
            before=transaction.get('before');candidate=transaction.get('candidate')
            stage.require(type(before)is dict and type(candidate)is dict and
                before.get('genesis_hash')==self.context['genesis_hash']and
                before.get('network')==self.context['network'],'Recovery network binding differs')
            previous=stage._plain_chain(before['cohort']);failed=stage._plain_chain(candidate['cohort'])
            stage.require(failed.parent==self.root/'cohorts','Recovery candidate escaped installation store')
            failed_inventory=inventory(failed)
            stage.require(self.source_inventory(previous)[2]==before['inventory_sha256']
                          and failed_inventory[2]==candidate['inventory_sha256'],
                          'Recovery code fingerprint differs')
            verify_cohort_edition(failed,self.context,failed_inventory[1])
            current=self.current()
            stage.require(candidate.get('expected_current')==before and all(type(n)is int and 0<=n<2**63
                for n in (before.get('sequence'),candidate.get('sequence'),current.get('sequence'))),
                'Recovery sequence or original selector binding differs')
            stage.require((current['cohort'],current['inventory_sha256'])in
                ((str(previous),before['inventory_sha256']),(str(failed),candidate['inventory_sha256'])),
                'Installation changed outside the interrupted transaction')
            if self._selector_commits_transaction(transaction,current):
                # The update completed; only its final receipt is missing.
                # Write it, so that no one is offered a repair again.
                try:_write(journal,dict(transaction,state='committed'))
                except OSError:pass
                return current
            if transaction['state']=='recovered_previous'and transaction.get('restoration_completed')is True:
                stage.require(current['cohort']==str(previous)and current['inventory_sha256']==before['inventory_sha256'],
                    'Recovered selector no longer matches previous code')
                return current
            # Cut before any file changed: there is nothing to restore. Close
            # the transaction and leave the running Horizon alone.
            untouched=(current['cohort']==str(previous)and
                current['inventory_sha256']==before['inventory_sha256']and
                self._nothing_changed(lifecycle_journal,transaction))
            recovery_path=self.root/'recovery.json';identity=stage.sha(raw)
            recovery=None
            if not untouched and recovery_path.exists():
                old=stage._json(stage._read_plain(recovery_path,stage.MAX_MANIFEST))
                if old.get('transaction_sha256')==identity:recovery=old
            if recovery is None and not untouched:
                recovery=dict(schema='PGN_COHORT_RECOVERY_V1',state='restoring_runtime',transaction_sha256=identity)
                _write(recovery_path,recovery)
            if not untouched and recovery.get('state')!='runtime_verified':
                stage.require(restore_and_verify(previous,failed)is True,
                    'Previous runtime recovery was not confirmed; original backups retained')
                recovery['state']='runtime_verified';_write(recovery_path,recovery)
            # A crash after the health confirmation can retry publication without
            # stopping/restarting the restored runtime for a second time.
            restored=dict(before,sequence=max(before['sequence'],current['sequence'],candidate['sequence']))
            _write(self.root/'current.json',restored)
            transaction.update(state='recovered_previous',restoration_completed=True)
            _write(journal,transaction)
            if not untouched:recovery['state']='completed';_write(recovery_path,recovery)
            return restored
