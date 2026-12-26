"""Replay mutations discovered at runtime in the helper's authenticated CLI.

Run directly with an optional slice, e.g. --mode kill --start 0 --limit 20.
The installer and TUF are real. Native processes are inert, durable stand-ins.
"""

import argparse
import base64
from collections import Counter
from concurrent.futures import ThreadPoolExecutor
import errno
import io
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
from importlib.util import module_from_spec, spec_from_file_location

import test_update_kept_download as fixtures
import horizon_component_install as installation
import horizon_update_cli as cli
import stage_component_bundle as stage
from test_authenticated_updates import Transport


MUTATIONS = {'write', 'truncate', 'flush', 'fsync', 'mkdir', 'rename', 'replace',
             'link', 'symlink', 'unlink', 'rmdir', 'chmod'}
CUT = 49
INJECTED = 50


class WatchedWrites:
    def __init__(self, mode, index=None):
        self.mode = mode
        self.index = index
        self.events = []

    def __call__(self, frame, event, operation):
        expected = 'c_call' if self.mode == 'full' else 'c_return'
        if event != expected or getattr(operation, '__name__', '') not in MUTATIONS:
            return
        recipient = getattr(operation, '__self__', None)
        if not (isinstance(recipient, io.IOBase) or recipient is sys.modules[os.name]):
            return
        # Ignore stdout and operations outside the updater, its TUF client,
        # and the stand-in used for process transitions.
        owner = frame
        while owner is not None:
            name = Path(owner.f_code.co_filename).name
            if (name.startswith('horizon_') or name in ('stage_component_bundle.py', 'updater.py')
                    or owner.f_code.co_name == 'runtime_state'):
                break
            if owner.f_code.co_name == 'run_trial':
                return
            owner = owner.f_back
        if owner is None:
            return
        if self.mode == 'full' and operation.__name__ in ('unlink', 'rmdir'):
            return
        value = owner.f_locals.get('value')
        state = value.get('state', '') if isinstance(value, dict) else ''
        path = owner.f_locals.get('path')
        target = path.name if isinstance(path, Path) and state else ''
        label = f'{name}:{owner.f_lineno} {operation.__name__} {target} {state}'.strip()
        self.events.append(label)
        if len(self.events) - 1 == self.index:
            if self.mode != 'full':
                os._exit(CUT)
            raise OSError(errno.ENOSPC, 'SOL-22 injected full volume')


def run_trial(folder, config, mode, index=None):
    plan = json.loads(config.read_bytes())
    official = plan['request']['base_cohort']
    store = folder / 'installation'
    cache = folder / 'cache'
    process = folder / 'active-runtime.json'
    request = dict(plan['request'], installation_store=str(store), cache=str(cache))
    transport = Transport()
    transport.files = {url: base64.b64decode(raw) for url, raw in plan['responses'].items()}

    def runtime_state(state, cohort):
        installation._write(process, dict(state=state, cohort=str(cohort)))

    class Lifecycle:
        @staticmethod
        def verify_running_base(store, base, activation):
            state = json.loads(process.read_bytes()) if process.exists() else {'cohort': official}
            stage.require(state['cohort'] == str(base) and state.get('state') != 'drained',
                          'Running base is no longer active')

        def __init__(self, _, before, activation):
            self.before = before

        def drain(self):
            runtime_state('drained', self.before)
            return True

        def start_and_verify(self, path):
            healthy = mode != 'rollback-cut'
            runtime_state('healthy' if healthy else 'startup-failed', path)
            return healthy

        def restore_previous(self, previous, failed):
            runtime_state('restored', previous)

        def close(self):
            pass

    class Recovery:
        def __init__(self, _):
            pass

        def __call__(self, previous, failed):
            runtime_state('restored', previous)
            return True

        def close(self):
            pass

    # Keep the portable-baseline check in the same simulated process model as
    # drain/start. The real CLI uses a different adapter for that check.
    cli._native_lifecycle = lambda _: Lifecycle

    def run(payload):
        return cli.run(payload, repositories=plan['repositories'], fetcher=transport,
                       lifecycle_factory=Lifecycle, recovery_factory=Recovery)

    def selected():
        selector = store / 'current.json'
        if not selector.exists():
            return official
        value = json.loads(selector.read_bytes())
        _, _, digest, _ = installation.inventory(Path(value['cohort']))
        assert value['inventory_sha256'] == digest
        return value['cohort']

    if mode == 'resume':
        active = selected()
        if (store / 'transaction.json').exists():
            journal = json.loads((store / 'transaction.json').read_bytes())
            if journal['state'] != 'committed':
                recover = {k: request[k] for k in ('schema', 'installation_store', 'cache', 'context')}
                run(dict(recover, action='recover'))
        if selected() != official:
            running = json.loads(process.read_bytes())
            assert active == selected() == running['cohort'] and running['state'] == 'healthy'
            return 'new'

    watch = WatchedWrites(mode, index)
    if mode != 'resume':
        sys.setprofile(watch)
    try:
        prepared = run(request)['candidate']
        result = run(dict(request, action='install', activation={}, prepared={key: prepared[key]
                          for key in ('cohort', 'inventory_sha256', 'sequence')}))
    except Exception:
        if mode != 'full' or index is None or len(watch.events) <= index:
            raise
        return INJECTED
    finally:
        sys.setprofile(None)
    running = json.loads(process.read_bytes())
    if mode == 'rollback-cut':
        assert not result['installation_committed'] and selected() == official
        assert running == dict(state='restored', cohort=official)
    else:
        assert result['installation_committed'] and selected() == prepared['cohort']
        assert running == dict(state='healthy', cohort=selected())
    if mode == 'resume':
        return 'old→new'
    if index is not None:
        assert mode == 'full' and len(watch.events) > index
        return INJECTED  # A non-essential write may fail after commit.
    return watch.events


def replay(mode, start, limit):
    fixture = fixtures.KeptDownloadTests()
    fixture.setUp()
    try:
        with tempfile.TemporaryDirectory(prefix='sol22-') as name:
            root = Path(name)
            layout = root / 'fixture.json'
            layout.write_text(json.dumps(dict(request=fixture.request, repositories=fixture.repositories,
                responses={url: base64.b64encode(raw).decode() for url, raw in fixture.fixture.transport.files.items()})))

            def child(folder, operation, index=None):
                command = [sys.executable, '-B', '-X', 'utf8', __file__, '--child', str(folder), str(layout), operation]
                if index is not None:
                    command.append(str(index))
                return subprocess.run(command, capture_output=True, encoding='utf-8', timeout=20)

            if mode == 'race':
                shared = root / 'concurrent'
                shared.mkdir()
                with ThreadPoolExecutor(max_workers=2) as pool:
                    attempts = list(pool.map(lambda _: child(shared, 'kill'), range(2)))
                assert sorted(attempt.returncode for attempt in attempts) == [0, 1]
                failed, = (attempt.stderr for attempt in attempts if attempt.returncode)
                assert any(reason in failed.splitlines()[-1] for reason in
                           ('changed', 'RecoveryRequired', 'base', 'older', 'shown', 'selected')), failed
                resumed = child(shared, 'resume')
                assert resumed.returncode == 0 and json.loads(resumed.stdout) == 'new'
                print('Deux processus, une activation, cohorte complète après relance')
                return False

            reference = root / 'reference'
            reference.mkdir()
            trace = child(reference, mode)
            if trace.returncode:
                raise RuntimeError(trace.stderr)
            events = json.loads(trace.stdout)
            end = min(len(events), start + limit)
            print(f'{mode} {start}:{end}/{len(events)}', flush=True)
            failures = []
            counts = Counter()

            def measure(index):
                folder = root / f'trial-{index}'
                folder.mkdir()
                trial = child(folder, mode, index)
                resumed = child(folder, 'resume')
                outcome = json.loads(resumed.stdout) if not resumed.returncode else resumed.stderr.splitlines()[-1]
                ok = trial.returncode == (INJECTED if mode == 'full' else CUT) and not resumed.returncode
                return index, outcome, ok

            with ThreadPoolExecutor(max_workers=2) as pool:
                for index, outcome, ok in pool.map(measure, range(start, end)):
                    if ok:
                        counts[outcome] += 1
                    else:
                        failures.append(index)
                    print(f'{index:03d} {events[index]} | {outcome} | {"OK" if ok else "FAIL"}', flush=True)
            print(json.dumps(dict(counts=counts, failures=failures), ensure_ascii=False), flush=True)
            return bool(failures)
    finally:
        fixture.doCleanups()


def historical_stores(directory):
    versions = {95: 'sources-63507cf', 136: 'sources-b28f5e7f', 149: 'sources-notes-149'}
    fixture = fixtures.KeptDownloadTests()
    fixture.setUp()
    try:
        source = fixture.base
        for version, tree in versions.items():
            path = directory/tree/'src/update/horizon_component_install.py'
            spec = spec_from_file_location(f'sol22_historical_{version}', path)
            old = module_from_spec(spec)
            spec.loader.exec_module(old)
            root = fixture.store.parent/f'from-{version}'
            if version == 95:
                # The historical implementation creates the directory and
                # owner marker before its first selector write.
                def stop_at_selector(*args):
                    raise OSError('historical first selector interrupted')
                old._write = stop_at_selector
            try:
                old.CohortStore.initialize(
                    root, source.base, source.context, source.context_sha, running_base=source.base)
            except OSError:
                if version != 95 or not (root/'.owner').is_file() or (root/'current.json').exists():
                    raise
            request = dict(fixture.request, installation_store=str(root))
            candidate = fixture.run_request(request, fixture.fixture.transport)['candidate']
            request = fixture.install_request(candidate)
            request['installation_store'] = str(root)
            result = fixture.run_request(request, fixture.fixture.transport)
            assert result['installation_committed'] and result['current']['cohort'] == candidate['cohort']
            installation.inventory(Path(candidate['cohort']))
            print(f'{version} {tree}: préparation + activation validées')
    finally:
        fixture.doCleanups()


if __name__ == '__main__':
    if len(sys.argv) > 1 and sys.argv[1] == '--child':
        folder, config, mode = sys.argv[2:5]
        result = run_trial(Path(folder), Path(config), mode, int(sys.argv[5]) if len(sys.argv) > 5 else None)
        if result == INJECTED:
            raise SystemExit(INJECTED)
        print(json.dumps(result, ensure_ascii=False))
    else:
        parser = argparse.ArgumentParser(description=__doc__)
        parser.add_argument('--mode', choices=('kill', 'full', 'rollback-cut', 'race'), default='kill')
        parser.add_argument('--start', type=int, default=0)
        parser.add_argument('--limit', type=int, default=20)
        parser.add_argument('--legacy-dir', type=Path)
        args = parser.parse_args()
        if args.legacy_dir:
            historical_stores(args.legacy_dir)
        else:
            raise SystemExit(replay(args.mode, args.start, args.limit))
