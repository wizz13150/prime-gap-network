"""M15. Offline case runner. Use banc-non-regression/lancer.sh [source] [--incidents].
Exit 2 = reproduced defects, 1 = incomplete, unexpected result or harness error.
--reprise reuses successful evidence from this checkout only, keyed by source.
"""
import io, tarfile, tempfile, traceback
from datetime import datetime
import hashlib, json, os, re, subprocess, sys, shutil, time
from concurrent.futures import ThreadPoolExecutor, as_completed

# Cap this process and its test children, even if a library would use all cores.
if sys.platform == 'win32':
    import ctypes as c
    api = c.WinDLL('kernel32', use_last_error=True)
    mask, system = c.c_size_t(), c.c_size_t()
    proc = c.c_void_p(-1)
    if not api.GetProcessAffinityMask(proc, c.byref(mask), c.byref(system)):
        raise c.WinError(c.get_last_error())
    first = mask.value & -mask.value
    rest = mask.value ^ first
    if not api.SetProcessAffinityMask(proc, c.c_size_t(first | (rest & -rest))):
        raise c.WinError(c.get_last_error())
elif hasattr(os, 'sched_getaffinity'):
    os.sched_setaffinity(0, sorted(os.sched_getaffinity(0))[:2])
from pathlib import Path

here = Path.cwd()
root = Path(sys.argv[1]).resolve(strict=True)
tests = root / 'tests'
out = here / 'resultats-M15'
out.mkdir(exist_ok=True)
(out/'VERDICTS.md').write_text('# Exécution en cours, résultats précédents non validés\n', encoding='utf8')
tmp = here / 'tmp15'
tmp.mkdir(exist_ok=True)
# Each test process gets its own imports, argv and temporary state. No global installation.
env = os.environ.copy()
if (here / 'deps14').is_dir():
    env['PGN_ACT_DEPS'] = str(here / 'deps14')
env.update(TMP=str(tmp), TEMP=str(tmp), TMPDIR=str(tmp),
           PGN_GOLD_SOURCE=str(root/'src/engine/gold'), PGN_OVERLAP_SOURCE=str(root))
env['PYTHONPATH'] = os.pathsep.join(map(str, (tests, root/'src/engine/gold', root/'src/protocol',
                                           root/'src/engine/runtime_host', here/'deps14')))
fixture = Path(env.get('PGN_WIZZ_DB', here.parent/'tirage/base-wizz-1940.sqlite'))
local_db = tmp / 'historique-1940.sqlite'
if fixture.is_file() and fixture.resolve() != local_db.resolve():
    shutil.copyfile(fixture, local_db)
env['PGN_WIZZ_DB'] = str(local_db if fixture.is_file() else fixture)
# Historical acceptance list plus new suites. A deleted module must not turn green.
base = (here / 'base-62031cb.txt').read_text(encoding='utf-8-sig')
incidents = (here / 'INCIDENTS.md').read_text(encoding='utf-8-sig')
if hashlib.sha256((here / 'base-62031cb.txt').read_bytes()).hexdigest() != '6413836669bdb514f86bd6a6806c0e4a3a8fda76d64d37c17bbb92f5e88ab517':
    sys.exit('Le relevé 62031cb a changé')
inventory = {s.split()[0] for s in base.splitlines() if s.strip()}
if len(inventory) != 272:
    sys.exit('Relevé de référence absent ou incomplet')
incident = set(re.findall(r'(test_\w+)\.py::', incidents))
# These reproductions belong to unmerged variants, not to this branch.
other_branches = {'test_autonomous_witness_proto', 'test_autonomous_audits'}
present = {p.stem for p in tests.glob('test_*.py')}
# Coverage also belongs to modules whose names do not say 'audit', 'ticket' or 'update'.
# Keep an explicit list so that deletion of the file cannot turn the next run green.
cross = set("""test_bounded_proof_transport test_catchup_budget_flow test_cpu_only_source test_s71_cpu_control
test_audit_close_window test_audit_same_draw_recovery test_release_contacts
test_open_delivery_reassignment test_open_delivery_retention test_external_core_transition
test_number_lens_views test_updater_startup_warmup test_light_owned_progress
test_rosette_restart test_update_continuity test_update_core_identity
test_update_core_repair_dialog test_update_ui_provenance
test_deferred_complement test_fresh_status_stream test_gpu_cycle_retirement
test_gpu_resume_liveness test_hourly_runtime_target test_inactive_cpu_cycles
test_light_wallet_history test_light_wallet_worker_checks test_loopback_http_parser
test_loopback_owned_routes test_neighbour_relay test_network_lane
test_orphaned_signed_request test_physical_binding_recovery test_preparation_resolver
test_public_attribution test_queue_anchor_advancement test_range_award_files
test_runtime_network_readiness test_scientific_backup test_scientific_backup_set
test_testnet_admission test_gpu_pause_ack test_gpu_control_resume
test_runtime_peer_relay test_plan_roster test_cpu_complete_delivery
test_stop_storage_failure test_runtime_diagnostics test_linux_runtime_builder""".split())
# The pillar regex below misses modules named for a mission, a format or a
# journal. Require them explicitly, even when a file disappears from a build.
production = set("""test_release_contacts test_update_continuity test_update_core_identity
test_signed_opening_priority test_signed_opening_restart test_signed_opening_branches
test_returning_opening_preview test_returning_answer_draw
test_r110a_interruption test_request_id_never_reissued
test_d40_reprise test_last_opening_peer test_ad0_wait_after_progress
test_opening_retry test_gateway_clean_exit
test_opening_locked_restart test_gateway_warning_bounds test_gold_recovery_preview
test_atlas_compat test_gpu_after_prior_refusal test_update_ui_provenance
test_update_c18_metadata test_c18_synthetic_zip test_work_cycle_c09_controls
test_rosette_late test_rosette_budget test_dispatch_recovery test_reservation_dispatch
test_pillar_registry_probe test_pillar_verdict test_regular_audit_priority
test_h22_archived_places test_h22_report_dialogue test_h22_late_neighbour test_ticket_h22_relay
test_h22_restart test_h22_gap
test_lab_audit_unavailable test_lab_audit_reopen
test_submitted_ticket_view
test_gr_ordinary_receipt test_gr_page test_gr_perte_accuse test_gr_signed_late
test_m20_autonomous test_m20_deposit test_m20_legacy test_m20_production
test_m21_catalogue test_m21_quotes test_m21_window test_m21_worker
test_autonomous_opening_proto test_autonomous_template test_autonomous_witness_proto test_ack_ordinary
test_autonomous_audits""".split())
names = cross | production | (incident - (other_branches - present)) | {'test_settled_draw', 'test_expired_self_reports'}
pillar = re.compile('audit|ticket|reserv|update|install|component|report|rosette|gold|work_cycle|'
                    'work_peer|work_relay|work_duty|work_transport|publication|reassign|archive|'
                    'outbox|epoch|issuer|lease|gateway|cycle_execution|self_draw|claims|'
                    'core_outage|runtime_preflight|certificate|receipt|claim_signed|cpu_normal|'
                    'mining_flow|engine_host_builder|light_door|light_owned|light_miner|'
                    'preseal|draw_journal|coordination|tirage|rebase|handoff|first_contacts|'
                    'linux_lifecycle|network_startup|ready_admission|storage_retry')
# CTest executable pairs (not Python-only tests). Operators run them with CMake.
native = {'test_gold_native_transport', 'test_cpu_composite_overlay', 'test_gap_proof_reuse',
          'test_psp_batch', 'test_preparation_queue', 'test_semiprime_producer',
          'test_rcc_reproducible'}
names.update(name for name in inventory | present if pillar.search(name) and name not in native and not name.startswith('test_incident_'))

from incident_native import qt_prefix
if os.name=='nt':
    env['PGN_QT_PREFIX']=str(qt_prefix())
env.update(QT_QPA_PLATFORM='offscreen',PGN_TEST_CACHE=str(tmp))
env.pop('PGN_HORIZON_LIGHT_PROFILE',None)
env.pop('PGN_HORIZON_WORK_ORIGIN',None)
env.pop('PGN_AUDIT_UI_CAPTURE',None)
options=set(sys.argv[2:])
if options - {'--complet','--incidents','--reprise'}:
    sys.exit('lancer.sh [source] [--incidents] [--reprise] [--references]')
rows={re.search(r'\*\*(\w+)\*\*',s)[1]:s for s in incidents.splitlines()
      if s.startswith('| ') and re.search(r'\| \*\*(\w+)\*\*',s)}
if len(rows)<307:
    sys.exit("Registre d'incidents incomplet")
targets=set()
for token in """F20-23 R01 R02 F16-19 C02 D05 F11-15 F36 D01-04 E05 E14-19 F10
 A66 A290 AJ3 C12-15 C35 D06-08 D41 D17 E20-22 AB AB201 AB202 D09-11 D25 D36-38
 A60-63 AUP1-8 D27-32 F01 G18 ATLS A81I C31 D24 F02 F07 A55 AGA E28-30 G01-17
 A46T A89 C16 D18-23 E23-24 F03-06 F24-35 R03 R04 D13 D16 D42 E26 E27 A28 A29 C11 C23
 A11U C10 C01 R18 E31 D26 D34 D35 E02 E03 E04 C07 C08
 A10-15 A18 A20 AD400 A503 C33 C22""".split():
    if '-' not in token:
        targets.add(token)
    else:
        prefix,a,z=re.fullmatch(r'([A-Z]+)(\d+)-(\d+)',token).groups()
        targets.update(prefix+str(i).zfill(len(a)) for i in range(int(a),int(z)+1))
if targets-rows.keys():
    sys.exit(str(targets-rows.keys()))
refs={k:[(Path(f).name,n) for f,n in re.findall(r'([\w./-]+\.(?:py|cpp))::([\w.]+)',s)] for k,s in rows.items()}
# These controls isolate the observable sequence. Neither trace establishes
# which event originally stopped the machine. Keep that limit in the report.
refs['AD0'].append(('test_gpu_after_prior_refusal.py',
    'RetryAfterSuccess.test_old_503_covering_first_ticket_does_not_hide_the_reason_for_the_next_wait'))
refs['C18'].append(('test_c18_synthetic_zip.py',
    'C18SyntheticZip.test_interruption_then_finish_the_verified_ui_only_preparation'))
refs['C09'].extend(('test_work_cycle_c09_controls.py','InterruptedSearch.'+key) for key in (
    'test_head_read_interrupted_only','test_pause_resume_after_head_change',
    'test_engine_exit_and_requested_resume_after_head_change'))
refs['D39'].extend(('test_migration_switch_receipt.py','InterruptedSwitch.test_'+key) for key in (
    'data_rename','chain_rename','wallet_rename','profile_committed','receipt_write_error',
    'chain_rename_error','later_profile_revision','legacy_copying_receipt_with_final_names',
    'existing_unreadable_receipt_preserves_new_progress','profile_launch_in_progress','missing_path_bindings'))
origins={'test_autonomous_audits':'93073c9','test_autonomous_witness_proto':'e860e52'}
patches={'test_update_continuity':'06-','test_release_contacts':'06b-','test_update_core_identity':'06c-'}
aliases={'Recovery.test_paid_at_this_head_keeps_files_but_frees_the_work_page':
         'Recovery.test_recent_payment_keeps_files_and_consults_the_current_draw',
         'Recovery.test_open_job_can_start_before_the_next_ticket':
         'Recovery.test_solo_job_comes_from_the_first_exchange_of_the_next_round'}
suite = r"""
import importlib, json, sys, unittest, types
name,origin,outfile,refnames=sys.argv[1:]
sys.argv=[name+'.py']
if origin.endswith('.patch'):
    from pathlib import Path
    import re
    source=Path(origin).read_text(encoding='utf-8-sig').split('+++ b/tests/'+name+'.py\n')[1]
    lines=source.splitlines()
    size=int(re.match(r'@@ -0,0 \+1,(\d+) @@',lines[0])[1])
    assert len(lines)>size and all(s.startswith('+') for s in lines[1:size+1])
    code='\n'.join(s[1:] for s in lines[1:size+1])
    module=sys.modules[name]=types.ModuleType(name)
    module.__file__=str(Path.cwd()/(name+'.py'))
    exec(compile(code,module.__file__,'exec'),module.__dict__)
    cases=unittest.defaultTestLoader.loadTestsFromNames(json.loads(refnames),module)
else:
    module=importlib.import_module(name)
    cases=unittest.defaultTestLoader.loadTestsFromModule(module)
events={}
class Results(unittest.TextTestResult):
    def addSuccess(self,t):
        events[t.id()]=['OK','']
        super().addSuccess(t)
    def addExpectedFailure(self,t,e):
        msg=self._exc_info_to_string(e,t)
        expected=any(x in t.id().lower() for x in ('open','xfail','expected','ouvert','defaut'))
        events[t.id()]=['XFAIL' if expected and isinstance(e[1],AssertionError) else 'ERREUR',msg]
        super().addExpectedFailure(t,e)
        print(msg,flush=True)
    def addSkip(self,t,reason):
        events[t.id()]=['SAUT',reason]
        super().addSkip(t,reason)
    def addUnexpectedSuccess(self,t):
        events[t.id()]=['XPASS','']
        super().addUnexpectedSuccess(t)
    def addFailure(self,t,e):
        events[t.id()]=['ÉCHEC',self._exc_info_to_string(e,t)]
        super().addFailure(t,e)
    def addError(self,t,e):
        events[t.id()]=['ERREUR',self._exc_info_to_string(e,t)]
        super().addError(t,e)
r=unittest.TextTestRunner(verbosity=2,resultclass=Results).run(cases)
with open(outfile,'w',encoding='utf-8') as fp:
    json.dump(events,fp,ensure_ascii=False)
sys.exit(0 if r.testsRun and r.wasSuccessful() and len(events)==r.testsRun else 1)
"""
def stage(name,folder,local):
    if (tests/(name+'.py')).exists():
        return tests,'courant'
    if name in production:
        raise FileNotFoundError("Required production replay missing: " + name)
    if name in patches:
        path=next((here.parent/'codex-pgn').glob(patches[name]+'*.patch'))
        expected={
            'test_update_continuity':'dcf6dcf8122bd65f88d52cf3e240209ebb582119af2047df1042516d7c61d989',
            'test_release_contacts':'8a6af13eef9e9bc18b51fb77dbef4fed2ac7cb1698c7c013a4ce42471d03e7d6',
            'test_update_core_identity':'f6c385da672699c0fa17b9adb0378b12642121edb96384ca7bfcd24201c67c60'}
        if digest(path)!=expected[name]:
            raise ValueError("Le témoin historique a changé : "+path.name)
        return tests,str(path.resolve())
    commit=origins[name]
    data=subprocess.check_output(['git','archive',commit,'src/engine/gold','tests/test_autonomous*.py'],cwd=root)
    with tarfile.open(fileobj=io.BytesIO(data)) as archive:
        for member in archive:
            dest=(folder/member.name).resolve()
            if member.isfile() and dest.suffix=='.py' and dest.is_relative_to(folder):
                dest.parent.mkdir(parents=True,exist_ok=True)
                dest.write_bytes(archive.extractfile(member).read())
    local['PYTHONPATH']=os.pathsep.join([str(folder/'src/engine/gold'),
                  str(root/'wallet/riecoin-core-upstream-v2606/test/functional'),env['PYTHONPATH']])
    return folder/'tests',commit
def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()
rev=subprocess.check_output(['git','rev-parse','HEAD'],cwd=root,text=True).strip()
# Stage only in the bench directory. No cache persists between independent runs.
cache=tempfile.TemporaryDirectory(dir=tmp)
env['PGN_TEST_CACHE']=cache.name
gpu112_path=env.pop('PGN_OVERLAP_BASELINE_FLOW', None)
gpu112=Path(gpu112_path) if gpu112_path else (
    here/'suivis/gpu112-original/gpu112/src/engine/runtime_host/horizon_mining_flow.py')
gpu112_hash=None
if gpu112_path or gpu112.is_file():
    # Historical negative control only. Keep the existing skip if absent, never
    # execute a different file supplied as the reference or reuse its verdict.
    gpu112_hash='2d3ddd7180e3040e127a10e808bd35df37a2e0a532e0301f5e7d9daf8bd9f6ec'
    if not gpu112.is_file() or gpu112.stat().st_size != 84985:
        sys.exit('AUP2: source GPU112 absente ou tronquée')
    raw=gpu112.read_bytes()
    if hashlib.sha256(raw).hexdigest()!=gpu112_hash:
        sys.exit('AUP2: témoin GPU112 différent du bordereau')
    gpu112_copy=Path(cache.name)/'reference_gpu112.py'
    gpu112_copy.write_bytes(raw)
    env['PGN_OVERLAP_BASELINE_FLOW']=str(gpu112_copy)
def signature(file):
    paths=[tests/file] if (tests/file).exists() else []
    if file.endswith('.cpp'):
        paths.append(tests/'incident_native.py')
    if file.startswith('test_incident_'):
        paths.extend(p for p in sorted(tests.glob('incident_*')) if p.is_file() and p.name not in {'incident_runner.py','incident_verdict.py'})
    if Path(file).stem in patches:
        paths.extend((here.parent/'codex-pgn').glob(patches[Path(file).stem]+'*.patch'))
    control=[gpu112_hash] if file=='test_extra_publication_overlap.py' else []
    return [rev,sys.version,sys.platform,suite_hash,*control,*map(digest,paths)]
suite_hash=hashlib.sha256(suite.encode()).hexdigest()
if '--reprise' in options:
    # Never carry a clean result across a production-code or fixture change.
    dirty=subprocess.check_output(['git','-c','core.quotepath=false','diff','--name-only','HEAD'],cwd=root,text=True)
    extra=subprocess.check_output(['git','ls-files','--others','--exclude-standard'],cwd=root,text=True)
    if any(not f.startswith(('tests/test_incident_', 'tests/incident_')) for f in (dirty+extra).splitlines()):
        print("Sources locales modifiées, réexécution complète.")
        options.remove('--reprise')
def execute(file):
    name=Path(file).stem
    path=out/(name+'.json')
    log=out/(name+'.log')
    sig=signature(file)
    if '--reprise' in options and path.is_file():
        last=json.loads(path.read_text(encoding='utf8'))
        if last['signature']==sig and last['verdict'] in ('OK','XFAIL','SAUT'):
            return last
    local=env.copy()
    start=time.monotonic()
    record=dict(file=file,signature=sig,verdict='ERREUR',events={},origin='courant',cmd=[])
    with log.open('wb') as stream, tempfile.TemporaryDirectory(dir=tmp) as d:
        try:
            direct=name=='test_network_audit_lifecycle'
            cpp=file.endswith('.cpp')
            cwd,origin=(tests,'courant') if cpp else stage(name,Path(d),local)
            record['origin']=origin
            outfile=Path(d)/'events.json'
            keys=[key for pairs in refs.values() for f,key in pairs if f==file]
            args=['incident_native.py',file] if cpp else [file] if direct else [
                '-c',suite,name,origin,str(outfile),json.dumps(sorted(set(keys)))]
            record['cmd']=[sys.executable,'-B','-u',*['<unittest>' if s==suite else s for s in args]]
            rc=subprocess.run([sys.executable,'-B','-u',*args],cwd=cwd,env=local,
                stdout=stream,stderr=subprocess.STDOUT,timeout=int(os.getenv('PGN_TEST_TIMEOUT','1200'))).returncode
            record['exit']=rc
            stream.flush()
            if outfile.exists():
                record['events']=json.loads(outfile.read_text(encoding='utf8'))
            elif direct and rc==0:
                with log.open('rb') as fp:
                    fp.seek(max(0,log.stat().st_size-32768))
                    assert json.loads(fp.read().splitlines()[-1])['PASS'] is True
                record['events'][name]=['OK','']
            elif cpp:
                record['events'][name+'.main']=['OK',''] if not rc else ['ERREUR','Voir '+log.name]
            if not rc and record['events']:
                states={v[0] for v in record['events'].values()}
                record['verdict']=next(x for x in ('ERREUR','XFAIL','SAUT','OK') if x in states)
            elif any(x[0]=='XPASS' for x in record['events'].values()):
                record['verdict']='XPASS'
            elif any(x[0]=='ÉCHEC' for x in record['events'].values()):
                record['verdict']='ÉCHEC'
        except Exception:
            stream.write(traceback.format_exc().encode('utf-8'))
    record['seconds']=round(time.monotonic()-start,2)
    raw=path.with_suffix('.tmp')
    raw.write_text(json.dumps(record,ensure_ascii=False,indent=1),encoding='utf-8')
    raw.replace(path)
    print(file,record['verdict'],record['seconds'],flush=True)
    return record

files={n+'.py' for n in (names if '--incidents' not in options else set())}
files.update(f for pairs in refs.values() for f,_ in pairs)
by_id={}
for path in tests.glob('test_incident_*.py'):
    m=re.fullmatch(r'test_incident_(\d{8})_(\w+)\.py',path.name)
    if not m or m[2] not in rows or m[2] in by_id:
        sys.exit('Identifiant manquant ou ambigu '+path.name)
    if not m[1].startswith('202612') or not rows[m[2]].split('|')[1].strip().startswith(m[1][-2:]):
        sys.exit('Date non conforme au registre '+path.name)
    by_id[m[2]]=path.name
files.update(by_id.values())
files.add("public_work_merge_unissued_test.cpp")
print(datetime.now().astimezone().isoformat(),rev,sys.argv,len(files),len(targets))
# Start shared Qt probes early. Each module gets its own interpreter.
def heavy(f):
    return f.endswith('.cpp') or f.startswith('test_incident_') and f.split('_')[-1].split('.')[0] in {
        'A46T','A55','A62','AUP3','AUP7','D17','D23','C13','F24','F27','F29','F20','G01',
        'R03','R04','D16','D42','E26','E27','A28','A29','C11','C23','D26','D34','D35'}
queue=sorted(files,key=lambda f:(not f.startswith("test_incident_"),not heavy(f),f))
with ThreadPoolExecutor(max_workers=2) as pool:
    records={r['file']:r for r in pool.map(execute,queue)}
cache.cleanup()
from incident_verdict import report
sys.exit(report(out,records,rows,refs,by_id,targets,aliases,rev,base,native,here,tests))
