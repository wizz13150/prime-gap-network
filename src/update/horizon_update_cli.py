"""Bounded JSON interface for the optional component updater.

Repository addresses and initial trust roots are build-pinned. They cannot be
selected by a downloaded catalogue or by the JSON request. No shell commands,
private publisher keys or wallet files are accepted by this interface.
"""
import sys

# Warm up executable loading on the background thread, without starting TUF.
if __name__=='__main__' and sys.argv[1:]==['--warm-up']:
    raise SystemExit(0)

import argparse
import errno
import json
import os
import re
from pathlib import Path
if not getattr(sys,'frozen',False):
    sys.path.insert(0,str(Path(__file__).resolve().parents[2]/'tools'))
import stage_component_bundle as stage
from horizon_update_bootstrap import REPOSITORIES
from horizon_update_client import AuthenticatedUpdates
from horizon_component_install import CohortStore, _write, MARKER as INSTALL_MARKER, NEWER_RELEASE, verify_cohort_edition
import horizon_update_progress as progress

VERSION='2026.11.22.44'


def maintain_installation(cache,context,context_sha,result,*,running_base=None):
    """Retire obsolete program cohorts, with bounded work for idle maintenance."""
    root=cache.parent/'installation'
    if not root.exists():return result
    taking_lock=False
    try:
        root=stage._plain_chain(root)
        if stage._read_plain(root/'.owner',128)!=INSTALL_MARKER:return result
        current=stage._json(stage._read_plain(root/'current.json',stage.MAX_MANIFEST))
        selected=stage._plain_chain(current['cohort'])
        if running_base is not None and selected!=running_base:return result
        protected={selected}
        if current.get('previous'):protected.add(stage._plain_chain(current['previous']['cohort']))
        cohorts=root/'cohorts';retirements=root/'retirements'
        needed=(retirements.exists()and any(retirements.iterdir()))or(cohorts.exists()and any(
            p.is_dir()and re.fullmatch(r'[0-9a-f]{20}',p.name)and p not in protected for p in cohorts.iterdir()))
        if not needed:return result
        if running_base is not None:
            # An active updater gets priority. The full read-only inventory can
            # be slow on redirected storage, so release the probe lock first.
            taking_lock=True
            with stage.owned_lock(root):
                taking_lock=False
            store=CohortStore(root,context,context_sha,before_preparation=True)
            if store.current()!=current:return result
        taking_lock=True
        with stage.owned_lock(root):
            taking_lock=False
            if running_base is None:
                store=CohortStore(root,context,context_sha)
                current=store.current()
            else:
                # Bind the preverified immutable inventory to the same complete
                # selector under the writer lock. Recompute retention roots
                # under this lock before mutating any obsolete cohort.
                stage.require(stage._read_plain(root/'.owner',128)==INSTALL_MARKER,'Installation store owner changed')
                selection,selected=store._read_selection()
                if selection!=current or selected!=running_base:return result
                stage.require(stage.sha(stage._read_plain(selected/'components.json',stage.MAX_MANIFEST))
                    ==selection['inventory_sha256'],'Selected cohort manifest changed during maintenance')
            result['installation_cleanup']=store._prune_retired(current,max_entries=1 if running_base is not None else None)
            if store.commit_warning:result['warning']=' '.join(filter(None,[result.get('warning'),store.commit_warning]))
    except Exception as error:
        if (running_base is not None and taking_lock and isinstance(error,OSError)
            and error.errno in (errno.EACCES,errno.EAGAIN)):
            result['writer_busy']=True
        else:
            result['warning']=' '.join(filter(None,[result.get('warning'),'Old-program cleanup deferred: '+str(error)[:240]]))
    return result


def _expected_preparation(value):
    """The download the user saw: its cohort, inventory and release sequence."""
    stage._keys(value,'cohort inventory_sha256 sequence')
    stage.require(type(value['cohort'])is str and Path(value['cohort']).is_absolute()
        and type(value['inventory_sha256'])is str and stage.DIGEST.fullmatch(value['inventory_sha256'])
        and type(value['sequence'])is int and 0<=value['sequence']<2**63,'Invalid prepared update identity')
    return value


def _same_preparation(candidate,expected):
    return (expected is None or (candidate['cohort'],candidate['inventory_sha256'],candidate['sequence'])
            ==(expected['cohort'],expected['inventory_sha256'],expected['sequence']))


def _native_lifecycle(context):
    stage.require(context['platform'] in ('windows-x86_64','linux-x86_64'),'Native installation platform is unsupported')
    if context['platform']=='windows-x86_64':
        from horizon_windows_install import WindowsCohortLifecycle
        return WindowsCohortLifecycle
    from horizon_linux_install import LinuxCohortLifecycle
    return LinuxCohortLifecycle


def _activate(store,candidate,request,lifecycle_factory,writer_wait):
    """Drain, start and verify the candidate, then commit; or restore the previous one."""
    native_install=lifecycle_factory is None
    before_drain=None
    if native_install:
        from horizon_runtime_preflight import candidate_runtime_preflight
        # Run on the files activate() has just verified, before any shutdown.
        def before_drain(path,verified):
            candidate_runtime_preflight(path,expected_inventory_sha256=candidate['inventory_sha256'],verified=verified)
        lifecycle_factory=_native_lifecycle(store.context)
    # The factory writes its lifecycle journal. Construct it only after
    # activate() owns the store lock and has preserved/refused old recovery.
    lifecycle=None
    def drain():
        nonlocal lifecycle
        progress.report('drain',force=True)
        lifecycle=lifecycle_factory(store,Path(request['base_cohort']),request['activation'])
        return lifecycle.drain()
    def start(path):
        progress.report('startup',force=True)
        if native_install:
            return lifecycle.start_and_verify(path,expected_inventory_sha256=candidate['inventory_sha256'])
        return lifecycle.start_and_verify(path)
    def restore(*args):
        if lifecycle is not None:return lifecycle.restore_previous(*args)
    try:
        committed=store.activate(candidate,drain,start,restore,writer_wait=writer_wait,before_drain=before_drain)
        if committed:
            try:progress.report('committed',completed=1,total=1,force=True)
            except OSError:
                store.commit_warning='Update installed; its final status could not be saved. Free disk space or check folder permissions.'
        return committed
    finally:
        if lifecycle is not None:lifecycle.close()


def run(request,*,repositories=REPOSITORIES,fetcher=None,lifecycle_factory=None,recovery_factory=None):
    stage.require(type(request)is dict,'JSON request object required')
    action=request.get('action')
    stage.require(action in ('check','release_notes','prepare','prepare_install','install','rollback','recover','inspect_storage','clean_storage','retire_installations'),'Unknown update operation')
    fields='schema action context cache'
    if action not in ('recover','rollback'):fields+=' selected'
    if action=='recover':fields+=' installation_store'
    # Optional: the Horizon opened again after the cut, closed in order before anything is restored.
    if action=='recover' and 'activation' in request:fields+=' activation'
    if action in ('prepare_install','install','rollback'):fields+=' base_cohort installation_store'
    if action=='retire_installations':fields+=' base_cohort'
    if action=='release_notes':fields+=' release_version release_sequence'
    if action in ('install','rollback'):fields+=' activation'
    # Optional: the exact download the user saw before "Restart and install".
    if action=='install' and 'prepared' in request:fields+=' prepared'
    stage._keys(request,fields)
    stage.require(request['schema']=='PGN_UPDATE_REQUEST_V1','Wrong update request schema')
    context,context_sha=stage.context_from_bytes(json.dumps(request['context'],sort_keys=True,separators=(',',':')).encode())
    repository=repositories.get(context['network'])
    stage.require(repository is not None and context['genesis_hash']==repository['genesis_hash']and context['compatibility_set']==repository['compatibility_set'],'No trusted update repository for this network/genesis/compatibility set')
    if action=='recover':
        stage.require(context['platform'] in ('windows-x86_64','linux-x86_64'),'Native recovery platform is unsupported')
        stage.require(type(request['installation_store'])is str and Path(request['installation_store']).is_absolute(),'Absolute installation store required')
        store=CohortStore(Path(request['installation_store']),context,context_sha,
                          running_base=Path(context['protected_roots'][0]))
        if recovery_factory is None:
            if context['platform']=='windows-x86_64':
                from horizon_windows_recovery import WindowsRecovery
                recovery_factory=WindowsRecovery
            else:
                from horizon_linux_recovery import LinuxRecovery
                recovery_factory=LinuxRecovery
        lifecycle=None
        def restore(previous,failed):
            nonlocal lifecycle
            lifecycle=recovery_factory(store,**{key:request[key] for key in ('activation',) if key in request})
            return lifecycle(previous,failed)
        try:
            native=getattr(recovery_factory,'lifecycle_class',None)
            current=store.recover_previous(restore,lifecycle_journal=getattr(native,'journal_name',None))
            return dict(schema='PGN_UPDATE_RECOVERY_RESULT_V1',recovery_performed=True,
                previous_inventory_verified=True,installation_committed=False,current=current)
        finally:
            if lifecycle is not None:lifecycle.close()
    if action=='rollback':
        # Offline: the previous version was authenticated when it was installed
        # and is kept unchanged; its complete inventory is verified again.
        stage.require(all(type(request[k])is str and Path(request[k]).is_absolute()for k in ('base_cohort','installation_store','cache')),'Absolute code/store paths required')
        _native_lifecycle(context)
        store=CohortStore(Path(request['installation_store']),context,context_sha,running_base=Path(request['base_cohort']))
        candidate=store.previous_candidate(Path(request['base_cohort']),writer_wait=90)
        committed=_activate(store,candidate,request,lifecycle_factory,90)
        return dict(schema='PGN_UPDATE_ROLLBACK_RESULT_V1',rollback_performed=committed,
            installation_performed=committed,installation_committed=committed,
            process_control_performed=True,current=store.selector(),warning=store.commit_warning)
    selected=request['selected']
    stage.require(type(selected)is list and 1<=len(selected)<=4 and all(type(x)is str and x in stage.IDS for x in selected)and len(set(selected))==len(selected),'Choose one to four unique component IDs')
    stage.require(type(request['cache'])is str and Path(request['cache']).is_absolute(),'Absolute owned update-cache path required')
    if action=='retire_installations':
        stage.require(type(request['base_cohort'])is str and Path(request['base_cohort']).is_absolute(),'Absolute running code path required')
        cache=stage._cache_path(Path(request['cache']),context)
        base=stage._plain_chain(request['base_cohort'])
        stage.require(base.parent==cache.parent/'installation'/'cohorts'
            and re.fullmatch(r'[0-9a-f]{20}',base.name)
            and base==stage._plain_chain(context['protected_roots'][0]),'Running code is outside the owned installation cohorts')
        return maintain_installation(cache,context,context_sha,
            dict(schema='PGN_UPDATE_RETIREMENT_RESULT_V1',process_control_performed=False),running_base=base)
    if action in ('prepare_install','install'):
        stage.require(all(type(request[k])is str and Path(request[k]).is_absolute()for k in ('base_cohort','installation_store')),'Absolute code/store paths required')
        base=stage._plain_chain(request['base_cohort'])
        verify_cohort_edition(base,context)
    writer_wait=90 if action in ('prepare','prepare_install','install') else 0
    client=AuthenticatedUpdates(Path(request['cache']),repository['root'].encode(),repository['root_sha256'],repository['metadata_url'],repository['targets_url'],context,context_sha,fetcher=fetcher,cache_wait_seconds=writer_wait)
    if action in ('inspect_storage','clean_storage'):
        # These operations need no Internet and claim no fresh publisher check.
        # The installed helper and its build-pinned context are still verified.
        with stage.owned_lock(client.cache):
            before=client.storage_summary()
            if action=='clean_storage':client._cleanup_unused()
            after=client.storage_summary()
        result=dict(schema='PGN_DIAGNOSTIC_STORAGE_V1',cache=after,
                    installation_path=str(client.cache.parent/'installation'),
                    cleaned=action=='clean_storage',
                    reclaimed_bytes=max(0,before['total_bytes']-after['total_bytes']),
                    process_control_performed=False,warning=client.cache_cleanup_warning)
        if action=='clean_storage':
            maintain_installation(client.cache,context,context_sha,result)
        return result
    if action=='check':return client.refresh(selected)
    if action=='release_notes':return client.release_notes(request['release_version'],request['release_sequence'])
    if action=='prepare':return client.prepare(selected)
    store_path=Path(request['installation_store'])
    store=(CohortStore(store_path,context,context_sha,running_base=base,
                       before_preparation=context['platform']=='windows-x86_64')
           if os.path.lexists(store_path/'current.json') else None)
    verify_running_base=None
    expected=None
    if action=='install':
        native_lifecycle=_native_lifecycle(context)
        verify_running_base=lambda base:native_lifecycle.verify_running_base(store,base,request['activation'])
        if 'prepared' in request:expected=_expected_preparation(request['prepared'])
    candidate=None
    reused_preparation=False
    # Both platforms keep the signed metadata next to the download.
    # Older Linux requests without an explicit candidate still refresh.
    if store is not None and action=='install' and (context['platform']=='windows-x86_64' or expected is not None):
        progress.report('prepare',completed=0,total=0,force=True)
        candidate=store.reuse_prepared_install(client,selected,base,writer_wait=writer_wait)
        if candidate is not None and not _same_preparation(candidate,expected):candidate=None
    if candidate is None:
        if expected is not None:
            # The verified download is gone. Never fetch and install a
            # release the user has not seen: check the published one first.
            stage.require(client.refresh(selected)['sequence']==expected['sequence'],NEWER_RELEASE)
        retain_download=action=='prepare_install'
        if store is None:
            # Authenticate and check the UI before creating the first selector.
            with client.prepared(selected,discard_after=not retain_download) as receipt:
                store=CohortStore.initialize(store_path,base,context,context_sha,running_base=base)
                candidate=store._prepare_authenticated_receipt(receipt,base_cohort=base,
                    verify_running_base=verify_running_base,writer_wait=writer_wait,evidence=client.release_evidence)
        else:
            candidate=store.prepare(client,selected,base_cohort=base,
                                    verify_running_base=verify_running_base,
                                    retain_download=retain_download,writer_wait=writer_wait)
        stage.require(_same_preparation(candidate,expected),NEWER_RELEASE)
    else:
        reused_preparation=True
    if action=='install':
        committed=_activate(store,candidate,request,lifecycle_factory,writer_wait)
        if committed and reused_preparation:
            try:client.release_prepared_downloads()
            except (OSError,stage.StageError):
                client.cache_cleanup_warning='Update installed; temporary downloads could not be cleaned.'
        return dict(schema='PGN_UPDATE_INSTALL_RESULT_V1',publisher_authenticated=True,
            installation_performed=committed,installation_committed=committed,
            selected=candidate['selected'],current=store.selector(),process_control_performed=True,
            warning=' '.join(filter(None,[store.commit_warning,client.cache_cleanup_warning])))
    return dict(schema='PGN_UPDATE_INSTALL_PREPARATION_V1',publisher_authenticated=True,
        candidate=candidate,installation_performed=False,process_control_performed=False,
        warning=client.cache_cleanup_warning)


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--version',action='store_true')
    parser.add_argument('--self-test',action='store_true')
    parser.add_argument('--request-file',type=Path)
    parser.add_argument('--result-file',type=Path)
    args=parser.parse_args()
    if args.version:
        print(json.dumps(dict(schema='PGN_UPDATE_HELPER_VERSION_V1',version=VERSION)));return 0
    result_path=None
    try:
        if args.self_test:
            from tuf.api.metadata import Metadata
            from horizon_update_client import digest
            for identity,value in REPOSITORIES.items():
                raw=value['root'].encode();stage.require(digest(raw)==value['root_sha256'],'Build trust root differs');metadata=Metadata.from_bytes(raw)
                metadata.signed.verify_delegate('root',metadata.signed_bytes,metadata.signatures)
            result=dict(schema='PGN_UPDATE_HELPER_SELF_TEST_V1',PASS=True,version=VERSION,trusted_networks=sorted(REPOSITORIES),network_requested=False,installation_performed=False)
            if os.name=='nt':
                from horizon_windows_install import WindowsCohortLifecycle
                from horizon_windows_lifecycle import OwnedWindowsProcess
                from horizon_windows_recovery import WindowsRecovery
                result['windows_lifecycle_imported']=True
                result['windows_recovery_imported']=True
                if getattr(sys,'frozen',False):
                    import hashlib
                    executable=Path(sys.executable).resolve()
                    with executable.open('rb')as stream:identity=hashlib.file_digest(stream,'sha256').hexdigest()
                    with OwnedWindowsProcess(os.getpid(),executable,identity)as own:
                        result['native_process_identity_verified']=not own.exited()
            elif sys.platform=='linux':
                from horizon_linux_install import LinuxCohortLifecycle
                from horizon_linux_lifecycle import OwnedLinuxProcess
                from horizon_linux_recovery import LinuxRecovery
                result['linux_lifecycle_imported']=True
                result['linux_recovery_imported']=True
                if getattr(sys,'frozen',False):
                    import hashlib
                    executable=Path(sys.executable).resolve()
                    with executable.open('rb')as stream:identity=hashlib.file_digest(stream,'sha256').hexdigest()
                    with OwnedLinuxProcess(os.getpid(),executable,identity)as own:
                        result['native_process_identity_verified']=not own.exited()
        else:
            if args.request_file:
                path=stage._plain_chain(args.request_file)
                raw=stage._read_plain(path,stage.MAX_MANIFEST);request=stage._json(raw)
                stage.require(request.get('action')in ('install','recover','rollback'),'Detached request must be an installation or recovery')
                cache=stage._plain_chain(request['cache'])
                stage.require(path.name=='request.json' and path.parent.parent==cache/'sessions' and
                    len(path.parent.name)==32 and all(c in '0123456789abcdef'for c in path.parent.name),'Invalid owned update session path')
                stage.require(args.result_file is not None and stage._plain_chain(args.result_file)==path.with_name('result.json'),'Result must stay in the same owned update session')
                result_path=path.with_name('result.json')
                try:_write(result_path,dict(schema='PGN_UPDATE_INSTALL_PROGRESS_V1',state='verifying',installation_committed=False))
                except OSError:pass # This status file is advisory.
            else:
                stage.require(args.result_file is None,'A result file requires an owned request file')
                raw=sys.stdin.buffer.read(stage.MAX_MANIFEST+1);stage.require(len(raw)<=stage.MAX_MANIFEST,'Update request exceeds bound');request=stage._json(raw)
            def emit_progress(value):
                if result_path:
                    try:_write(result_path,value)
                    except OSError:pass # Progress cannot invalidate the operation.
                else:sys.stderr.write(json.dumps(value,separators=(',',':'))+'\n');sys.stderr.flush()
            progress.configure(emit_progress)
            try:result=run(request)
            finally:progress.configure(None)
        if result_path:
            try:_write(result_path,result)
            except OSError:
                result['result_file_written']=False
                result['warning']=('Update installed; its final status could not be saved. Free disk space or check folder permissions.'
                    if result.get('installation_committed')is True else
                    'The update status could not be saved. Free disk space or check folder permissions.')
        if result.get('schema')=='PGN_RELEASE_NOTES_VIEW_V1':
            # Match Qt's UTF-8 reader and preserve the signed byte budget for
            # non-ASCII text on Windows stdout pipes.
            raw=json.dumps(result,separators=(',',':'),ensure_ascii=False).encode('utf-8')
            sys.stdout.buffer.write(raw+b'\n')
            sys.stdout.buffer.flush()
        else:
            print(json.dumps(result,separators=(',',':')),flush=True)
        return 0
    except Exception as error:
        result=dict(schema='PGN_UPDATE_HELPER_ERROR_V1',error_type=type(error).__name__,error=str(error)[:512],installation_performed=False,installation_committed=False)
        if result_path:
            try:_write(result_path,result)
            except OSError:result['result_file_written']=False
        print(json.dumps(result,separators=(',',':')),flush=True);return 1
if __name__=='__main__':raise SystemExit(main())
