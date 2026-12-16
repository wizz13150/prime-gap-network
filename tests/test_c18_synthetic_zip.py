"""C18: synthetic Linux four-component preparation. No original archive or native launch."""
from copy import deepcopy
from pathlib import Path
from types import SimpleNamespace
from unittest.mock import patch
import json
import os
import unittest
import zipfile

import test_linux_authenticated_updates as linux
import horizon_component_install as store
import horizon_update_cli as cli
from horizon_update_client import digest

OLD = {'ui': '1.0.66', 'core': '1.0.21', 'gpu': '1.0.51', 'cpu': '1.0.0'}
NEW = dict(OLD, ui='1.0.67')


class Cutoff(Exception):
    pass


class C18SyntheticZip(unittest.TestCase):
    def setUp(self):
        fixture = linux.LinuxCatalogTests()
        fixture.setUp()
        self.addCleanup(fixture.tearDown)
        self.f = f = fixture.f
        self.base = f.root/'manual'
        self.store = f.root/'store'
        self.programs = store.primary_programs(f.context['platform'])
        self.files = {}
        local, remote = [], []
        self.ctx = dict(f.context, minimum_sequence=112,
                        protected_roots=[str(self.base), str(f.install)])
        self.ctx['installed'] = []
        executable = set()
        original_stat, chmod = Path.stat, Path.chmod

        def identity(path):
            info = original_stat(path)
            return info.st_dev, info.st_ino

        def get_mode(path, *args, **kwargs):
            info = original_stat(path, *args, **kwargs)
            if (info.st_dev, info.st_ino) in executable:
                return SimpleNamespace(**{key:getattr(info, key) for key in dir(info)
                                           if key.startswith('st_') and key != 'st_mode'},
                                       st_mode=info.st_mode | 0o100)
            return info

        def set_mode(path, mode, *args, **kwargs):
            chmod(path, mode, *args, **kwargs)
            if mode & 0o100:
                executable.add(identity(path))
            else:
                executable.discard(identity(path))

        if os.name == 'nt':
            self.enterContext(patch.object(Path, 'stat', get_mode))
            self.enterContext(patch.object(Path, 'chmod', set_mode))
        for name, old_version in OLD.items():
            program = self.programs[name]
            path = self.base/program
            path.parent.mkdir(parents=True, exist_ok=True)
            data = f.pe + name.encode()
            path.write_bytes(data)
            path.chmod(0o755)
            installed = dict(id=name, version=old_version, abi='qa.abi')
            self.ctx['installed'].append(installed)
            rel = program.removeprefix(store.COMPONENT_PREFIX[name])
            local.append(dict(id=name, version=old_version,
                              files=[dict(path=rel, bytes=len(data), sha256=digest(data))]))
            target = f'payload/{name}/{program}'
            updated = data + b'-next' if name == 'ui' else data
            self.files[target] = updated
            remote.append(dict(installed, version=NEW[name], dependencies=[], primary=target,
                               files=[dict(path=target, bytes=len(updated), sha256=digest(updated))]))
        (self.base/'components.json').write_text(json.dumps(dict(schema='PGN_COMPONENT_MANIFEST_V1',
            published=True, network='testnet', platform=f.context['platform'], release_version='1.0.91',
            components=local)), encoding='utf-8')
        self.original = store.inventory(self.base)[2]
        f.manifest.update(sequence=113, release_version='1.0.92', components=remote)
        f.pe = self.files[remote[0]['primary']]
        other_members = list(self.files.items())[1:]

        class FourMembers(zipfile.ZipFile):
            def __exit__(self, *args):
                for member, data in other_members:
                    self.writestr(member, data)
                return super().__exit__(*args)

        # Extend only the fixture publisher. The regular TUF client authenticates all bytes.
        with patch.object(zipfile, 'ZipFile', FourMembers):
            f.publish(version=113)
        self.repositories = {'testnet': dict(root=f.bootstrap.decode(), root_sha256=digest(f.bootstrap),
            genesis_hash=f.context['genesis_hash'], compatibility_set=f.context['compatibility_set'],
            metadata_url=f.base, targets_url=f.target)}
        self.offsets = []
        self.archive = f.transport.files[f.target+'components.zip']

        def fetch_target(url, offset, length):
            self.assertEqual((url, length), (f.target+'components.zip', len(self.archive)))
            self.offsets.append(offset)
            if len(self.offsets) == 1:
                yield self.archive[:101]
                raise Cutoff()
            yield self.archive[offset:]

        f.transport.fetch_target = fetch_target

    def request(self, action):
        context = deepcopy(self.ctx)
        req = dict(schema='PGN_UPDATE_REQUEST_V1', cache=str(self.f.root/'cache'),
                   action=action, context=context)
        if action == 'check':
            context['installed'] = []
            req.update(selected=list(OLD))
        else:
            self.assertEqual(action, 'prepare_install')
            req.update(selected=['ui'], base_cohort=str(self.base), installation_store=str(self.store))
        return cli.run(req, repositories=self.repositories, fetcher=self.f.transport)

    def test_interruption_then_finish_the_verified_ui_only_preparation(self):
        check = self.request('check')
        self.assertTrue(check['publisher_authenticated'])
        self.assertEqual(check['sequence'], 113)
        self.assertEqual({row['id']:row['version'] for row in check['components']}, NEW)
        self.assertEqual(self.offsets, [])
        with self.assertRaises(Cutoff):
            self.request('prepare_install')
        self.assertEqual(self.offsets, [0])
        self.assertFalse((self.store/'cohorts').exists())
        result = self.request('prepare_install')
        self.assertEqual(self.offsets, [0, 101])
        self.assertTrue(result['publisher_authenticated'])
        self.assertFalse(result['installation_performed'] or result['process_control_performed'])
        candidate = result['candidate']
        self.assertEqual((candidate['sequence'], candidate['selected']), (113, ['ui']))
        folder = Path(candidate['cohort'])
        manifest, _, signature, _ = store.inventory(folder)
        self.assertEqual(signature, candidate['inventory_sha256'])
        self.assertEqual({row['id']:row['version'] for row in manifest['components']}, NEW)
        for name, path in self.programs.items():
            self.assertEqual((folder/path).read_bytes(), self.files[f'payload/{name}/{path}'])
        self.assertEqual(store.inventory(self.base)[2], self.original)
        self.assertEqual(Path(json.loads((self.store/'current.json').read_bytes())['cohort']), self.base)
        self.assertEqual(self.request('prepare_install')['candidate'], candidate)
        self.assertEqual(self.offsets, [0, 101])


if __name__ == '__main__':
    unittest.main()
