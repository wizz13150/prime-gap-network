"""Shared immutable-cohort install, profile rebind, health check and rollback.

OS adapters provide process identity and launch behavior. Wallets, chain data,
scientific outputs and computation workspaces are never moved by this module.
"""
from pathlib import Path
import hashlib
import json
import os
import re
import subprocess
import time
import uuid
import stage_component_bundle as stage
from horizon_component_install import inventory, _write
from horizon_lifecycle import DrainDeadlineError, ProcessAbsentError


def await_accepted_close(ui, ipc, seconds):
    """Wait for the real exit of a UI that accepted the update close.

    Nothing is killed. True once the exact process has exited. False when
    the UI reports that it abandoned its close and stays open. At the
    deadline an unconfirmed close must retain the recovery transaction.
    """
    deadline=time.monotonic()+seconds
    while time.monotonic()<deadline:
        if ui.exited():return True
        try:state=ipc(ui,'--inspect-owned')
        except (RuntimeError,OSError,ValueError):state={}
        if state.get('pgn_update_shutdown_error'):return False
        time.sleep(.5)
    if not ui.exited():
        raise DrainDeadlineError('Horizon is still closing. Retry recovery after it stops.')
    return True


class NativeCohortLifecycle:
    @staticmethod
    def validate_data_scope(store, base, root, data):
        legacy = root == base and data == base/'data' and store._legacy_portable(
            store.root, store.context, base, base)
        stage.require(data not in (base,store.root) and (legacy or not data.is_relative_to(base)),
                      'User data must be separate from code or in the protected legacy data directory')
        stage.require(not data.is_relative_to(store.root), 'User data is inside the installation store')

    @classmethod
    def verify_running_base(cls,store,base,activation):
        """Read-only proof for adopting the UI the user actually launched."""
        stage._keys(activation,'schema ui_pid ui_birth application_root data_root')
        stage.require(activation['schema']==cls.activation_schema and store.context['platform']==cls.platform,'Invalid native activation context')
        stage.require(cls.valid_birth(activation['ui_birth']),'Exact UI creation time required')
        stage.require(all(type(activation[k])is str and len(activation[k])<=32768 and Path(activation[k]).is_absolute()for k in ('application_root','data_root')),'Absolute application/data paths required')
        base=stage._plain_chain(base);root=stage._plain_chain(activation['application_root']);data=stage._plain_chain(activation['data_root'])
        cls.validate_data_scope(store,base,root,data)
        _,files,_,_=store.source_inventory(base)
        with cls.own_process(activation['ui_pid'],base/cls.ui_relative,files[cls.ui_relative.casefold()]['sha256'],activation['ui_birth'])as ui:
            state=cls.ipc(ui,'--inspect-owned')
            stage.require(not ui.exited(),'Running UI exited during baseline verification')
            stage.require(state.get('pgn_update_application_root')==str(root).replace('\\','/') and
                          state.get('pgn_update_data_root')==str(data).replace('\\','/') and
                          state.get('pgn_update_genesis')==store.context['genesis_hash'],'Activation differs from the actual owned UI')

    def __init__(self, store, base, activation):
        stage._keys(activation, 'schema ui_pid ui_birth application_root data_root')
        stage.require(activation['schema']==self.activation_schema, 'Invalid native activation context')
        stage.require(self.valid_birth(activation['ui_birth']),'Exact UI creation time required')
        stage.require(all(type(activation[k])is str and len(activation[k])<=32768 and Path(activation[k]).is_absolute()for k in ('application_root','data_root')),'Absolute application/data paths required')
        stage.require(store.context['platform']==self.platform, 'Activation platform differs from update context')
        self.store=store
        self.base=stage._plain_chain(base)
        self.current,self.base_files=store.verified_running_base(self.base)
        self.root=stage._plain_chain(activation['application_root'])
        self.data=stage._plain_chain(activation['data_root'])
        self.validate_data_scope(self.store,self.base,self.root,self.data)
        self.runtime=self.data/('testnet/ui-runtime' if store.context['network']=='testnet' else 'ui-runtime')
        self.ui=self.own_process(activation['ui_pid'],self.base/self.ui_relative,self.base_files[self.ui_relative.casefold()]['sha256'],activation['ui_birth'])
        self.core=None
        self.new_ui=None
        self.profiles={}
        self.started=False
        self.restored=False
        self.still_closing=False
        self.owner_original=None
        self.state=self.ipc(self.ui,'--inspect-owned')
        stage.require(self.state.get('pgn_update_application_root')==str(self.root).replace('\\','/') and
                      self.state.get('pgn_update_data_root')==str(self.data).replace('\\','/') and
                      self.state.get('pgn_update_genesis')==store.context['genesis_hash'], 'Activation differs from the actual owned UI')
        self.explicit_root=bool(self.state.get('pgn_update_explicit_root'))
        self.minimized=bool(self.state.get('window_minimized'))
        # A fresh portable install uses Qt's per-user configuration directory
        # for Core. Worker profiles remain in the separate mutable data root.
        configured=self.state.get('pgn_update_core_runtime_directory')
        self.core_runtime=stage._plain_chain(configured) if configured else self.runtime
        stage.require(self.core_runtime.is_absolute() and (self.core_runtime.is_relative_to(self.data)
                      or not self.core_runtime.is_relative_to(self.base)),
                      'Core configuration must be separate from installed code')
        self.had_core=(self.core_runtime/'wallet-core.json').exists()
        # A separately installed Core stays outside both package inventories.
        # Pin its configured identity before drain, even if it is already stopped.
        self.external_core=None
        if self.had_core:
            profile=stage._json(stage._read_plain(self.core_runtime/'wallet-core.json',32768))
            program=Path(profile.get('executable',''))
            if program.is_absolute() and not program.is_relative_to(self.base) and program!=self.fixed_core():
                self.external_core=dict(executable=str(program),executable_sha256=profile.get('executable_sha256'))
        self.owner_path=self.core_runtime/'wallet-owned.json'
        owner=self.owner_path
        if owner.exists():
            raw=stage._read_plain(owner,32768);value=stage._json(raw)
            stage.require(value.get('genesis_hash')==store.context['genesis_hash'],'Owned Core belongs to another genesis')
            try:self.core=self.own_process(int(value['pid']),value['executable'],value['executable_sha256'],value['birth'])
            except ProcessAbsentError:pass
            self.owner_original=raw
        self.journal=self.store.root/self.journal_name
        self.record('prepared')

    def record(self,state,error=None):
        _write(self.journal,dict(schema=self.lifecycle_schema,state=state,
            activation_id=getattr(self.store,'activation_id',None),
            UI=self.ui.identity(),Core=self.core.identity() if self.core else None,
            had_core=self.had_core,external_core=self.external_core,
            data_root=str(self.data),application_root=str(self.root),core_runtime_directory=str(self.core_runtime),explicit_root=self.explicit_root,minimized=self.minimized,
            before=self.current,profiles=[dict(path=str(p),text=raw.decode('utf-8'))for p,raw in self.profiles.items()],
            new_UI=self.new_ui.identity() if self.new_ui else None,error=str(error)[:512] if error else None))

    def __del__(self):
        # Also release read-only handles if constructor validation failed.
        for name in ('new_ui','core','ui'):
            process=getattr(self,name,None)
            if process:process.close()

    def drain(self):
        self.record('draining')
        try:self.graceful_drain(self.ui,self.core)
        except DrainDeadlineError:
            # The UI accepted the ordered close and cannot cancel it: it exits
            # once its miner and Core have stopped. restore_previous() waits
            # for that exit, otherwise nobody would start Horizon again.
            self.still_closing=True
            raise
        self.record('drained')
        return True

    # A mining round or a Core stop can outlast the drain deadline. The saved
    # mining choices expire after 900 s, so waiting longer restores nothing more.
    closing_wait=900
    still_closing=False

    def await_accepted_close(self):
        return await_accepted_close(self.ui,self.ipc,self.closing_wait)

    def fixed_core(self):
        # The UI runs Core from one fixed verified copy beside its profile (src/wallet/stable_core_program.h,
        # 19 Dec 2026: Windows Firewall asks once per installation, not after every update). That copy is managed,
        # never external: the new UI refreshes it and its pin, and a rollback restores the profile bytes.
        return self.fixed_core_place(self.core_runtime)/'program'/self.core_relative

    @staticmethod
    def fixed_core_place(core_runtime):
        # Same rule as stableCoreProgramPlace: after a chain reset the program stays in the folder of the first
        # chain that made it, so its path never changes (21 Dec 2026).
        chain=re.compile('[0-9a-f]{64}')
        holds=lambda place:(place/'program'/'Core'/'core-template.json').exists()
        if holds(core_runtime) or not chain.fullmatch(core_runtime.name) or not core_runtime.parent.is_dir():
            return core_runtime
        for place in sorted(core_runtime.parent.iterdir(),key=lambda item:item.name):
            if chain.fullmatch(place.name) and not place.is_symlink() and holds(place):
                return place
        return core_runtime

    def rebind_profiles(self, candidate, *, expected_inventory_sha256=None):
        # The old paths came from the verified running base. For managed
        # activation, bind the new Core path to the authenticated inventory
        # before writing profiles. launch() still verifies all candidate bytes.
        if expected_inventory_sha256 is None:
            _,files,_,_=inventory(candidate)
            core_hash=files.get(self.core_relative.casefold(),{}).get('sha256')
        else:
            raw=stage._read_plain(candidate/'components.json',stage.MAX_MANIFEST)
            stage.require(stage.sha(raw)==expected_inventory_sha256,'Prepared candidate inventory changed')
            manifest=stage._json(raw)
            core=next((c for c in manifest['components'] if c['id']=='core'),None)
            relative=Path(self.core_relative).relative_to('Core').as_posix()
            core_hash=next((row['sha256'] for row in core['files'] if row['path'].casefold()==relative.casefold()),None) if core else None
        changes=[]
        for name in ('wallet-core.json','worker-stream.json','cpu-controllers.json'):
            path=(self.core_runtime if name=='wallet-core.json' else self.runtime)/name
            if not path.exists():
                stage.require(name!='wallet-core.json' or not self.had_core,'Original Core profile disappeared')
                continue
            raw=stage._read_plain(path,32768);value=stage._json(raw)
            if name=='wallet-core.json':
                stage.require(value.get('genesis_hash')==self.store.context['genesis_hash'],'Core profile genesis differs')
                program=stage._plain_chain(value['executable'])
                with program.open('rb')as stream:old_sha=hashlib.file_digest(stream,'sha256').hexdigest()
                if program==self.fixed_core():
                    # Left as it is; the candidate UI moves it to its own Core at start. Kept for rollback.
                    self.profiles[path]=raw
                    continue
                pinned=self.external_core
                if pinned is not None:
                    stage.require(pinned==dict(executable=str(program),executable_sha256=old_sha),
                                  'Core profile uses an unrelated installation')
                if program != self.base / self.core_relative:
                    # Preserve a configured external Core only if its existing
                    # profile pins these exact bytes for this genesis.
                    stage.require(pinned is not None and not program.is_relative_to(self.base) and
                                  not program.is_relative_to(candidate) and value.get('executable_sha256')==old_sha,
                                  'Core profile uses an unrelated installation')
                    continue
                stage.require(old_sha==self.base_files[self.core_relative.casefold()]['sha256'],'Core profile uses an unrelated installation')
                stage.require(core_hash is not None,'Candidate does not contain the declared Core executable')
                value['executable']=str(candidate/self.core_relative)
                value['executable_sha256']=core_hash
            else:
                def replace(item):
                    if isinstance(item,dict):return {k:replace(v)for k,v in item.items()}
                    if isinstance(item,list):return [replace(v)for v in item]
                    if isinstance(item,str):
                        p=Path(item)
                        if p.is_absolute():
                            if p.is_relative_to(self.data):return item
                            try:relative=p.relative_to(self.base)
                            except ValueError:return item
                            # All old cohort files are code-only. External
                            # CPU/SSH deployments and workspaces stay intact.
                            key=relative.as_posix().casefold()
                            stage.require(key in self.base_files or any(k.startswith(key+'/') for k in self.base_files),'Configuration points to undeclared old code')
                            return str(candidate/relative)
                    return item
                value=replace(value)
            encoded=(json.dumps(value,indent=2)+'\n').encode()
            if encoded!=raw:
                self.profiles[path]=raw;changes.append((path,value))
        # Write-ahead backup before the first profile mutation.
        if self.owner_original is not None:
            stage.require(self.core is None or self.core.exited(),'Core ownership cannot be retired while its process is alive')
            stage.require(stage._read_plain(self.owner_path,32768)==self.owner_original,'Core ownership changed after shutdown verification')
            self.profiles[self.owner_path]=self.owner_original
        self.record('rebinding_profiles')
        if self.owner_original is not None:
            # This is an exact exited-process receipt, never a wallet file.
            # Keeping it under a new executable profile correctly triggers
            # CoreRuntime's foreign-deployment guard. Preserve it in the
            # durable rollback frame and let normal startup bind the new Core.
            self.owner_path.unlink()
        for path,value in changes:_write(path,value)

    def launch(self, candidate, *, expected_inventory_sha256=None):
        inventory_for_launch = self.store.source_inventory if candidate==self.base else inventory
        _,files,digest,_=inventory_for_launch(candidate)
        if expected_inventory_sha256 is not None:
            stage.require(digest==expected_inventory_sha256,'Prepared candidate inventory changed')
        exe=candidate/self.ui_relative
        args=[str(exe)]
        if self.explicit_root:
            args.append(str(self.data.parent if self.data.name=='data' else self.root))
        args+=['--testnet' if self.store.context['network']=='testnet' else '--mainnet','--update-healthcheck']
        if self.minimized:args.append('--start-minimized')
        environment=self.launch_environment()
        process=subprocess.Popen(args,executable=exe,cwd=candidate,env=environment,stdin=subprocess.DEVNULL,
            stdout=subprocess.DEVNULL,stderr=subprocess.DEVNULL,**self.launch_options())
        self.new_ui=self.own_process(process.pid,exe,files[self.ui_relative.casefold()]['sha256'])
        self.started=True;self.record('verifying_startup')
        started=time.monotonic()
        phase_limit=60
        deadline=started+phase_limit
        hard_deadline=started+5*phase_limit
        confirmed_warmup=set()
        require_core=self.had_core
        last_error=''
        while time.monotonic()<deadline:
            if self.new_ui.exited():raise RuntimeError('Updated UI exited before health confirmation')
            try:
                state=self.ipc(self.new_ui,'--inspect-owned')
            except (RuntimeError,OSError,ValueError) as error:
                last_error=str(error);time.sleep(.25);continue
            if state.get('pgn_core_link_state')=='rejected':
                raise RuntimeError('Updated Core identity was refused: '+str(state.get('pgn_core_link_detail',''))[:300])
            same_scope = (state.get('pgn_update_genesis')==self.store.context['genesis_hash']
                          and state.get('pgn_update_data_root')==self.data.as_posix())
            if same_scope and candidate!=self.base and self.explicit_root and state.get('pgn_update_application_root')!=candidate.as_posix():
                raise RuntimeError('Updated interface did not separate the legacy data from its code')
            try:
                if same_scope:
                    link=state.get('pgn_core_link_state')
                    # A first setup can finish while the updated GUI is starting.
                    # Do not change had_core: rollback needs the initial state.
                    require_core=require_core or (self.core_runtime/'wallet-core.json').exists()
                    if not require_core or link=='ready':
                        self.record('healthy');return True
                    # The exact owned application reports a verified RPC -28
                    # while its matching Core reads or verifies its chain.
                    detail=str(state.get('pgn_core_link_detail',''))[:300]
                    _, marker, warmup=detail.partition('Core RPC error (-28): ')
                    if link=='rpc_unavailable' and marker and warmup and warmup not in confirmed_warmup:
                        confirmed_warmup.add(warmup)
                        deadline=min(hard_deadline,deadline+phase_limit)
                    last_error=detail or 'Waiting for the expected Core to become ready'
            except (RuntimeError,OSError,ValueError) as error:last_error=str(error)
            time.sleep(.25)
        raise RuntimeError('Updated client health was not confirmed: '+last_error[:200])

    def check_core_profile(self, cohort, *, failed=None):
        """Check the profile the UI will actually open, even on immediate rollback."""
        path=self.core_runtime/'wallet-core.json'
        if not path.exists():
            stage.require(not self.had_core and self.external_core is None, 'Original Core profile disappeared')
            return
        raw=stage._read_plain(path,32768)
        profile=stage._json(raw)
        stage.require(profile.get('genesis_hash')==self.store.context['genesis_hash'],'Core profile genesis differs')
        program=stage._plain_chain(profile['executable'])
        if self.external_core is not None:
            stage.require(self.external_core==dict(executable=str(program),executable_sha256=profile.get('executable_sha256'))
                          and not program.is_relative_to(cohort) and (failed is None or not program.is_relative_to(failed)),
                          'Core profile uses an unrelated installation')
            with program.open('rb') as stream:
                stage.require(hashlib.file_digest(stream,'sha256').hexdigest()==self.external_core['executable_sha256'],
                              'Configured external Core bytes changed')
            return
        if program==cohort/self.core_relative or program==self.fixed_core():
            return
        # A first launch can legitimately create a profile when none existed
        # at drain. Keep the newly selected data directory, wallet and ports.
        stage.require(failed is not None and not self.had_core and program==failed/self.core_relative,
                      'Core profile uses an unrelated installation')
        key=self.core_relative.casefold()
        stage.require(profile.get('executable_sha256')==inventory(failed)[1][key]['sha256'],
                      'Newly created Core profile differs from failed candidate')
        profile.update(executable=str(cohort/self.core_relative),executable_sha256=self.base_files[key]['sha256'])
        stage.require(stage._read_plain(path,32768)==raw,'New Core profile changed during restoration')
        _write(path,profile,32768)

    def start_and_verify(self,candidate, *, expected_inventory_sha256=None):
        self.rebind_profiles(candidate,expected_inventory_sha256=expected_inventory_sha256)
        self.check_core_profile(candidate)
        return self.launch(candidate,expected_inventory_sha256=expected_inventory_sha256)

    def restore_previous(self, previous, failed):
        if self.restored:return
        self.restored=True
        self.record('restoring_previous')
        if self.new_ui and not self.new_ui.exited():
            current=self.owner_path
            owned_core=None
            try:
                if current.exists():
                    o=stage._json(stage._read_plain(current,32768))
                    try:owned_core=self.own_process(int(o['pid']),o['executable'],o['executable_sha256'],o['birth'])
                    except ProcessAbsentError:pass
                self.graceful_drain(self.new_ui,owned_core)
            finally:
                if owned_core:owned_core.close()
        self.restore_profiles()
        if self.still_closing and not self.ui.exited():self.await_accepted_close()
        if self.ui.exited():
            self.check_core_profile(previous,failed=failed)
            # launch() records new_UI. Recovery expects the failed candidate
            # in the activation frame and the previous UI in a separate
            # receipt, even if the helper exits before its final write.
            self.journal=self.store.root/('recovery-'+self.journal_name)
            self.launch(previous)
        elif self.core is not None and self.core.exited():
            raise RuntimeError('Core stopped while previous UI is still closing; no duplicate process was launched')
        self.record('previous_restored')

    def restore_profiles(self):
        for path,raw in self.profiles.items():
            # Restore precisely the bytes read before rebind, atomically.
            # A crash can strand a partial copy. Use only our authenticated
            # rollback frame as input. Do not overwrite or trust old scratch.
            temporary=path.with_name('.update-restore-'+uuid.uuid4().hex+'.pending')
            stream=temporary.open('xb')
            try:
                with stream:
                    stream.write(raw);stream.flush();os.fsync(stream.fileno())
                os.replace(temporary,path)
            finally:temporary.unlink(missing_ok=True)

    def close(self):
        for process in (self.new_ui,self.core,self.ui):
            if process:process.close()
