"""Restore the exact recorded profile/code state after an interrupted native update.

Platform adapters provide exact process ownership and the same data lease as
its native UI. Recovery never mutates chain databases or wallet contents.
"""
from pathlib import Path
import hashlib
import stage_component_bundle as stage
from horizon_component_install import inventory
from horizon_cohort_lifecycle import await_accepted_close
from horizon_lifecycle import DrainDeadlineError, ProcessAbsentError


class AbsentProcess:
    def __init__(self,identity):self.saved=identity
    def exited(self):return True
    def close(self):pass
    def identity(self):return self.saved


class NativeRecovery:
    def __init__(self,store,activation=None):
        self.store=store;self.activation=activation;self.handles=[];self.life=None
        self.transaction=stage._json(stage._read_plain(store.root/'transaction.json',stage.MAX_MANIFEST))
        self.frame_raw=stage._read_plain(store.root/self.lifecycle_class.journal_name,stage.MAX_MANIFEST)
        self.frame=stage._json(self.frame_raw);frame=self.frame
        stage.require(frame.get('schema')==self.lifecycle_class.lifecycle_schema and
            frame.get('before')==self.transaction.get('before') and
            frame.get('activation_id')==self.transaction.get('activation_id'),
            'No matching native recovery frame; original files retained')
        store.activation_id=self.transaction.get('activation_id')
        self.data=stage._plain_chain(frame['data_root']);self.root=stage._plain_chain(frame['application_root'])
        protected={stage._plain_chain(path)for path in store.context['protected_roots']}
        stage.require(self.data in protected,'Recovery data directory is outside the approved scope')
        self.runtime=self.data/('testnet/ui-runtime'if store.context['network']=='testnet'else 'ui-runtime')
        self.core_runtime=stage._plain_chain(frame.get('core_runtime_directory',str(self.runtime)))
        code=Path(self.transaction['before']['cohort'])
        self.lifecycle_class.validate_data_scope(store,code,self.root,self.data)
        stage.require(self.core_runtime.is_absolute() and (self.core_runtime.is_relative_to(self.data)
                      or not self.core_runtime.is_relative_to(code)),
                      'Core recovery configuration must be separate from code')
        allowed={self.core_runtime/name for name in ('wallet-core.json','wallet-owned.json')}|{self.runtime/name for name in ('worker-stream.json','cpu-controllers.json')}
        self.profiles={}
        rows=frame.get('profiles');stage.require(type(rows)is list and len(rows)<=4,'Invalid recovery profile set')
        for row in rows:
            stage._keys(row,'path text');path=stage._plain_chain(row['path'])
            stage.require(path in allowed and path not in self.profiles and type(row['text'])is str,
                'Recovery may restore only the recorded application profiles')
            raw=row['text'].encode();stage.require(len(raw)<=32768,'Recovery profile exceeds bound')
            value=stage._json(raw)
            if path.name in ('wallet-core.json','wallet-owned.json'):
                stage.require(value.get('genesis_hash')==store.context['genesis_hash'],'Recovery profile belongs to another genesis')
            self.profiles[path]=raw

    def _external_core(self,previous,failed):
        original=self.frame.get('Core')
        pinned=self.frame.get('external_core')
        path=self.core_runtime/'wallet-core.json'
        had_core=self.frame.get('had_core')
        stage.require(had_core is None or type(had_core)is bool,'Invalid recorded Core profile state')
        # The UI's fixed Core copy (stable_core_program.h) is managed like the bundled path, never external.
        fixed=self.lifecycle_class.fixed_core_place(self.core_runtime)/'program'/self.lifecycle_class.core_relative
        managed=(previous/self.lifecycle_class.core_relative,fixed)
        if pinned is None:
            if not original or Path(original['executable']) in managed:
                # A legacy journal with no original process cannot identify
                # an external image. Only the original bundled path is known.
                raw=self.profiles.get(path)
                if raw is None and path.exists():raw=stage._read_plain(path,32768)
                if raw is not None:
                    profile=stage._json(raw)
                    if (had_core is False and path not in self.profiles and
                            Path(profile.get('executable',''))==failed/self.lifecycle_class.core_relative):
                        # No previous profile existed. The failed candidate can
                        # create its own first bundled profile during setup.
                        key=self.lifecycle_class.core_relative.casefold()
                        stage.require(profile.get('genesis_hash')==self.store.context['genesis_hash'] and
                                      profile.get('executable_sha256')==inventory(failed)[1][key]['sha256'],
                                      'Newly created Core profile differs from failed candidate')
                        return None
                    stage.require(profile.get('genesis_hash')==self.store.context['genesis_hash'] and
                                  Path(profile.get('executable','')) in managed,
                                  'Missing original external Core identity')
                else:
                    stage.require(had_core is not True,'Original Core profile disappeared')
                return None
            stage.require('external_core' not in self.frame,'External Core was not recorded before shutdown')
            # Legacy frames can only recover this identity with a corroborating
            # process receipt, retained in the journal or still in its old place.
            owner_path=self.core_runtime/'wallet-owned.json'
            raw=self.profiles.get(owner_path)
            if raw is None:raw=stage._read_plain(owner_path,32768)
            owner=stage._json(raw)
            stage.require(owner.get('genesis_hash')==self.store.context['genesis_hash'] and
                          str(owner.get('pid'))==str(original['pid']) and str(owner.get('birth'))==str(original['birth']),
                          'Original external Core owner differs')
            pinned=dict(executable=owner['executable'],executable_sha256=owner['executable_sha256'])
        stage._keys(pinned,'executable executable_sha256')
        profile=stage._json(stage._read_plain(path,32768))
        program=stage._plain_chain(pinned['executable'])
        digest=pinned['executable_sha256']
        stage.require(path not in self.profiles and Path(pinned['executable']).is_absolute() and
                      not program.is_relative_to(previous) and not program.is_relative_to(failed) and
                      (not original or Path(original['executable'])==program) and
                      profile.get('genesis_hash')==self.store.context['genesis_hash'] and
                      Path(profile.get('executable',''))==program and profile.get('executable_sha256')==digest and
                      type(digest)is str and stage.DIGEST.fullmatch(digest),
                      'Configured external Core differs from the original profile')
        with program.open('rb') as stream:
            stage.require(hashlib.file_digest(stream,'sha256').hexdigest()==digest,'External Core bytes changed')
        return program,digest

    def _process(self,identity,sha256):
        stage.require(type(identity)is dict and type(identity.get('pid'))is int and
            type(identity.get('birth'))is str and self.lifecycle_class.valid_birth(identity['birth']),'Invalid recorded process identity')
        try:process=self.own_process(identity['pid'],identity['executable'],sha256,identity['birth'])
        except ProcessAbsentError:return AbsentProcess(identity)
        self.handles.append(process);return process

    def _running_ui(self,previous,failed,old,new):
        """The Horizon the user opened again after the cut, which asks for this recovery."""
        activation=self.activation
        if activation is None:return None
        native=self.lifecycle_class
        stage._keys(activation,'schema ui_pid ui_birth application_root data_root')
        stage.require(activation['schema']==native.activation_schema,'Invalid native activation context')
        code=stage._plain_chain(self.store.context['protected_roots'][0])
        files={previous:old,failed:new}.get(code)
        stage.require(files is not None,'Running Horizon is outside the interrupted update')
        running=self._process(dict(pid=activation['ui_pid'],birth=activation['ui_birth'],executable=str(code/native.ui_relative)),
                              files[native.ui_relative.casefold()]['sha256'])
        if running.exited():return None
        state=self.ipc(running,'--inspect-owned')
        stage.require(state.get('pgn_update_genesis')==self.store.context['genesis_hash'] and
                      state.get('pgn_update_data_root')==self.data.as_posix(),'Running Horizon uses another network or data folder')
        return running

    def _close(self,ui,core):
        try:self.graceful_drain(ui,core)
        except DrainDeadlineError:
            # A mining round or a Core stop can outlast this deadline, and an accepted close cannot be cancelled.
            if not await_accepted_close(ui,self.ipc,self.lifecycle_class.closing_wait):raise

    def __call__(self,previous,failed):
        frame=self.frame;old=self.store.source_inventory(previous)[1];new=inventory(failed)[1]
        external=self._external_core(previous,failed)
        # A retry after the restored GUI became healthy must not stop it again.
        # Only a separate, matching recovery receipt can identify that GUI.
        recovery_journal=self.store.root/('recovery-'+self.lifecycle_class.journal_name)
        if recovery_journal.exists():
            saved=stage._json(stage._read_plain(recovery_journal,stage.MAX_MANIFEST))
            identity=saved.get('new_UI')
            if (saved.get('before')==self.transaction['before'] and
                    saved.get('activation_id')==self.transaction.get('activation_id') and
                    saved.get('state')in ('verifying_startup','healthy','previous_restored') and identity):
                stage.require(Path(identity['executable'])==previous/self.lifecycle_class.ui_relative,'Restored UI code path differs')
                restored=self._process(identity,old[self.lifecycle_class.ui_relative.casefold()]['sha256'])
                if not restored.exited():
                    state=self.ipc(restored,'--inspect-owned')
                    stage.require(state.get('pgn_update_genesis')==self.store.context['genesis_hash']and
                        state.get('pgn_update_data_root')==self.data.as_posix()and
                        (not(self.core_runtime/'wallet-core.json').exists()or state.get('pgn_core_link_state')=='ready'),
                        'Restored UI health is not confirmed; previous recovery receipt retained')
                    return True
        stage.require(Path(frame['UI']['executable'])==previous/self.lifecycle_class.ui_relative,'Original UI code path differs')
        original=self._process(frame['UI'],old[self.lifecycle_class.ui_relative.casefold()]['sha256'])
        updated=None
        if frame.get('new_UI'):
            stage.require(Path(frame['new_UI']['executable'])==failed/self.lifecycle_class.ui_relative,'Updated UI code path differs')
            updated=self._process(frame['new_UI'],new[self.lifecycle_class.ui_relative.casefold()]['sha256'])
        live=[p for p in (original,updated)if p is not None and not p.exited()]
        running=self._running_ui(previous,failed,old,new)
        if running is not None and all(p.identity()!=running.identity() for p in live):live.append(running)
        stage.require(len(live)<=1,'Multiple owned interfaces are active; recovery retained')
        owner_path=self.core_runtime/'wallet-owned.json';owner_raw=None;core=None;cores=[]
        core_relative=self.lifecycle_class.core_relative
        old_digest=old[core_relative.casefold()]['sha256']
        new_digest=new[core_relative.casefold()]['sha256']
        fixed=self.lifecycle_class.fixed_core_place(self.core_runtime)/'program'/core_relative
        permitted={previous/core_relative:{old_digest},failed/core_relative:{new_digest},
                   fixed:{old_digest,new_digest}}
        if external:permitted={external[0]:{external[1]}}
        if frame.get('Core'):
            original_core=Path(frame['Core']['executable'])
            stage.require(original_core in ({external[0]} if external else {previous/core_relative,fixed}),
                          'Original Core is outside the recorded code scope')
            digest=external[1] if external else old_digest
            core=self._process(frame['Core'],digest);cores.append(core)
        if owner_path.exists():
            owner_raw=stage._read_plain(owner_path,32768);owner=stage._json(owner_raw)
            stage.require(owner.get('genesis_hash')==self.store.context['genesis_hash'],'Current Core recovery genesis differs')
            program=Path(owner['executable']);digest=owner.get('executable_sha256')
            stage.require(type(digest)is str and digest in permitted.get(program,()),'Current Core is outside the recorded code scope')
            core=self._process(dict(pid=int(owner['pid']),birth=str(owner['birth']),executable=owner['executable']),owner['executable_sha256'])
            cores.append(core)
        if live:self._close(live[0],core if core and not core.exited()else None)
        stage.require(all(p.exited()for p in cores),'Close the owned Core before offline recovery; no foreign process was stopped')
        with self.scope_lease(self.data,self.store.context['genesis_hash']):
            stage.require(stage._read_plain(self.store.root/self.lifecycle_class.journal_name,stage.MAX_MANIFEST)==self.frame_raw,'Recovery frame changed')
            stage.require(self._external_core(previous,failed)==external,'External Core changed during recovery')
            # Current ownership is disposable only after exact process death.
            # Never restore a stale PID receipt from before the update.
            if owner_raw is not None:
                stage.require(stage._read_plain(owner_path,32768)==owner_raw,'Core ownership changed during recovery')
                owner_path.unlink()
            life=self.lifecycle_class.__new__(self.lifecycle_class);self.life=life
            life.store=self.store;life.current=self.transaction['before'];life.base=previous
            life.data=self.data;life.root=self.root;life.runtime=self.runtime;life.core_runtime=self.core_runtime
            life.explicit_root=bool(frame.get('explicit_root'));life.minimized=bool(frame.get('minimized'))
            life.profiles={p:raw for p,raw in self.profiles.items()if p.name!='wallet-owned.json'}
            life.ui=AbsentProcess(frame['UI']);life.core=None;life.new_ui=None
            life.base_files=old
            life.external_core=dict(executable=str(external[0]),executable_sha256=external[1]) if external else None
            life.started=False;life.restored=False;life.had_core=frame.get('had_core',(self.core_runtime/'wallet-core.json').exists())
            life.journal=recovery_journal
            life.record('restoring_profiles');life.restore_profiles()
            life.check_core_profile(previous,failed=failed)
            life.record('profiles_restored')
        # This launch verifies actual UI/genesis/data/Core readiness. It writes
        # a separate recovery journal and cannot destroy the original backups.
        return life.launch(previous)is True

    def close(self):
        if self.life:self.life.close()
        for process in self.handles:process.close()
