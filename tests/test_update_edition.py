"""Signed update repositories with inert binaries and a simulated lifecycle."""

from datetime import datetime, timedelta, timezone
import io
from itertools import permutations
import json
import os
from pathlib import Path
import tempfile
import unittest
from unittest.mock import Mock, patch
import zipfile

from test_authenticated_updates import Transport
from test_component_staging import pe
from test_update_resume import MemorySource, RangedClient
from securesystemslib.signer import CryptoSigner
from tuf.api.metadata import MetaFile, Metadata, Root, Snapshot, TargetFile, Targets, Timestamp

from build_component_bundle import COMPONENT_PREFIX, primary_programs
from horizon_component_install import CohortStore, inventory
import horizon_update_cli as cli
import horizon_update_ranges as ranges
import stage_component_bundle as stage


WORKTREE = Path(__file__).resolve().parents[1]
EDITIONS = (None, 'cli', 'headless')
PLATFORMS = ('windows-x86_64', 'linux-x86_64')
SEQUENCE = 172
GENESIS = '5' * 64
COMPATIBILITY = 'qa.cohort'
ABI = 'qa.1'
DEPLOYMENT = 'UpdateRuntime/deployment.json'
METADATA_URL = 'https://updates.invalid/metadata/'
TARGETS_URL = 'https://updates.invalid/targets/'


def json_bytes(value):
    return json.dumps(value, separators=(',', ':')).encode()


def file_row(path, data):
    return dict(path=path, bytes=len(data), sha256=stage.sha(data))


def package_payload(platform, edition, version):
    if platform == 'windows-x86_64':
        image = pe()
        helper = 'UpdateRuntime/horizon-updater.exe'
    else:
        image = bytearray(64)
        image[:6] = b'\x7fELF\x02\x01'
        image[18:20] = b'\x3e\x00'
        image = bytes(image)
        helper = 'UpdateRuntime/horizon-updater'
    image += version.encode()
    files = {identity: {path: image}
             for identity, path in primary_programs(platform).items()}
    deployment = dict(schema='PGN_UPDATE_DEPLOYMENT_V1', network='testnet', genesis_hash=GENESIS,
                      compatibility_set=COMPATIBILITY, abi=ABI, helper=helper,
                      sha256=stage.sha(image), owned_update_protocol=1)
    if edition is not None:
        deployment['edition'] = edition
    files['ui'].update({helper: image, DEPLOYMENT: json_bytes(deployment)})
    return files


def write_base(path, platform, edition):
    version = '153.0'
    components = []
    for identity, files in package_payload(platform, edition, version).items():
        rows = []
        for name, data in files.items():
            file = path / name
            file.parent.mkdir(parents=True, exist_ok=True)
            file.write_bytes(data)
            if platform == 'linux-x86_64':
                file.chmod(0o755)
            rows.append(file_row(name.removeprefix(COMPONENT_PREFIX[identity]), data))
        components.append(dict(id=identity, version=version, files=rows))
    inventory = dict(schema='PGN_COMPONENT_MANIFEST_V1', network='testnet',
                     release_version=version, published=True, components=components)
    if platform == 'linux-x86_64':
        inventory['platform'] = platform
    (path / 'components.json').write_bytes(json_bytes(inventory))
    return [dict(id=component['id'], version=version, abi=ABI) for component in components]


def tree_snapshot(path):
    if not path.exists():
        return None
    return {entry.relative_to(path): None if entry.is_dir() else entry.read_bytes()
            for entry in path.rglob('*')}


class UpdateEditionTests(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory(prefix='edition-test-', dir=WORKTREE)
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.expiry = datetime.now(timezone.utc) + timedelta(days=2)
        self.signers = {role: CryptoSigner.generate_ed25519()
                        for role in ('root', 'targets', 'timestamp', 'snapshot')}
        trust = Metadata(Root(expires=self.expiry, consistent_snapshot=False))
        for role, signer in self.signers.items():
            trust.signed.add_key(signer.public_key, role)
        bootstrap = self.sign(trust, 'root')
        self.repositories = {'testnet': dict(root=bootstrap.decode(), root_sha256=stage.sha(bootstrap),
            genesis_hash=GENESIS, compatibility_set=COMPATIBILITY,
            metadata_url=METADATA_URL, targets_url=TARGETS_URL)}

    def sign(self, metadata, role):
        metadata.sign(self.signers[role])
        return metadata.to_bytes()

    def repository(self, platform, requested_edition, candidate_edition, *,
                   sequence=SEQUENCE, version='154.0', metadata_version=1, with_update_runtime=True):
        prefix = {'windows-x86_64': 'components', 'linux-x86_64': 'components-linux-x86_64'}[platform]
        if requested_edition:
            prefix += '-' + requested_edition
        bundle_name = f'{prefix}-{sequence}.zip'
        files = package_payload(platform, candidate_edition, version)
        if not with_update_runtime:
            files['ui'] = {name: data for name, data in files['ui'].items()
                           if not name.startswith('UpdateRuntime/')}
        payload = {}
        components = []
        for identity, paths in files.items():
            rows = []
            for path, data in paths.items():
                member = f'payload/{identity}/{path}'
                payload[member] = data
                rows.append(file_row(member, data))
            primary = f'payload/{identity}/{primary_programs(platform)[identity]}'
            components.append(dict(id=identity, version=version, abi=ABI, primary=primary,
                                   dependencies=[], files=rows))
        manifest = dict(schema='PGN_COMPONENT_STAGE_BUNDLE_V1', bundle_id='qa.edition',
                        sequence=sequence, release_version=version, network='testnet',
                        genesis_hash=GENESIS, platform=platform, compatibility_set=COMPATIBILITY,
                        components=components)
        archive = io.BytesIO()
        with zipfile.ZipFile(archive, 'w') as bundle:
            bundle.writestr('component-bundle.json', json_bytes(manifest))
            for path, data in payload.items():
                bundle.writestr(path, data)
        artifacts = {prefix + '.json': json_bytes(dict(schema='PGN_AUTHENTICATED_UPDATE_CATALOG_V1',
                     bundle_target=bundle_name, manifest=manifest)), bundle_name: archive.getvalue()}
        targets = Metadata(Targets(version=metadata_version, expires=self.expiry))
        targets.signed.targets = {name: TargetFile.from_data(name, data, ['sha256'])
                                  for name, data in artifacts.items()}
        raw_targets = self.sign(targets, 'targets')
        snapshot = Metadata(Snapshot(version=metadata_version, expires=self.expiry))
        snapshot.signed.meta['targets.json'] = MetaFile.from_data(metadata_version, raw_targets, ['sha256'])
        raw_snapshot = self.sign(snapshot, 'snapshot')
        timestamp = Metadata(Timestamp(version=metadata_version, expires=self.expiry))
        timestamp.signed.snapshot_meta = MetaFile.from_data(metadata_version, raw_snapshot, ['sha256'])
        transport = Transport()
        transport.files = {METADATA_URL + 'targets.json': raw_targets,
                           METADATA_URL + 'snapshot.json': raw_snapshot,
                           METADATA_URL + 'timestamp.json': self.sign(timestamp, 'timestamp'),
                           **{TARGETS_URL + name: data for name, data in artifacts.items()}}
        return transport, files

    def request(self, case, platform, edition, base_edition):
        base = case / 'base'
        data = case / 'data'
        data.mkdir(parents=True)
        (data / 'preferences.json').write_bytes(b'{"shared":true}')
        installed = write_base(base, platform, base_edition)
        context = dict(schema='PGN_COMPONENT_STAGE_CONTEXT_V1', network='testnet', genesis_hash=GENESIS,
                       platform=platform, compatibility_set=COMPATIBILITY, minimum_sequence=SEQUENCE-1,
                       installed=installed, protected_roots=[str(base), str(data)])
        if edition is not None:
            context['edition'] = edition
        return dict(schema='PGN_UPDATE_REQUEST_V1', action='prepare_install', context=context,
                    selected=list(primary_programs(platform)), cache=str(case / 'update' / 'cache'),
                    installation_store=str(case / 'update' / 'installation'), base_cohort=str(base))

    def install(self, request, transport, candidate):
        lifecycle = Mock()
        lifecycle.drain.return_value = True
        lifecycle.start_and_verify.return_value = True
        identity = {key: candidate[key] for key in ('cohort', 'inventory_sha256', 'sequence')}
        request = dict(request, action='install', activation={}, prepared=identity)
        installed = cli.run(request, repositories=self.repositories, fetcher=transport,
                            lifecycle_factory=Mock(return_value=lifecycle))
        self.assertTrue(installed['installation_committed'])
        actual = Path(installed['current']['cohort'])
        lifecycle.start_and_verify.assert_called_once_with(actual)
        return actual

    def test_signed_matching_editions_install_exact_bytes(self):
        # Windows does not provide executable mode bits for Linux binaries.
        installable = PLATFORMS if os.name != 'nt' else ('windows-x86_64',)
        for platform in installable:
            for edition in EDITIONS:
                with self.subTest(platform=platform, edition=edition):
                    case = self.root / f'{platform}-{edition}'
                    request = self.request(case, platform, edition, edition)
                    transport, files = self.repository(platform, edition, edition)
                    prepared = cli.run(request, repositories=self.repositories, fetcher=transport)
                    self.assertTrue(prepared['publisher_authenticated'])
                    candidate = prepared['candidate']
                    self.assertEqual(candidate['sequence'], SEQUENCE)

                    actual = self.install(request, transport, candidate)
                    for paths in files.values():
                        for name, data in paths.items():
                            self.assertEqual((actual / name).read_bytes(), data)
                    self.assertEqual((case / 'data' / 'preferences.json').read_bytes(), b'{"shared":true}')

    def test_signed_matching_linux_catalogues_stage_exact_bytes(self):
        platform = 'linux-x86_64'
        for edition in EDITIONS:
            with self.subTest(edition=edition):
                request = self.request(self.root / f'linux-{edition}', platform, edition, edition)
                del request['base_cohort'], request['installation_store']
                request['action'] = 'prepare'
                transport, files = self.repository(platform, edition, edition)
                prepared = cli.run(request, repositories=self.repositories, fetcher=transport)
                self.assertTrue(prepared['publisher_authenticated'])
                payload = Path(prepared['stage']) / 'payload'
                for component, paths in files.items():
                    for name, data in paths.items():
                        self.assertEqual((payload / component / name).read_bytes(), data)

    def test_signed_ranged_replay_uses_the_prepared_ui_deployment(self):
        platform, edition = 'windows-x86_64', 'cli'
        case = self.root / 'ranged'
        request = self.request(case, platform, edition, edition)
        transport, _ = self.repository(platform, edition, edition)
        prepared = cli.run(request, repositories=self.repositories, fetcher=transport)
        current = self.install(request, transport, prepared['candidate'])
        request['base_cohort'] = str(current)
        context = request['context']
        context['protected_roots'][0] = str(current)
        context['minimum_sequence'] = SEQUENCE
        for component in context['installed']:
            component['version'] = '154.0'

        sequence = SEQUENCE + 1
        transport, files = self.repository(platform, edition, edition, sequence=sequence,
                                           version='155.0', metadata_version=2)
        archive = transport.files.pop(f'{TARGETS_URL}components-cli-{sequence}.zip')
        expected = files['ui'][DEPLOYMENT]
        self.assertNotEqual((current / DEPLOYMENT).read_bytes(), expected)
        reads = []
        with patch.object(cli, 'AuthenticatedUpdates', RangedClient):
            with patch.object(ranges, 'GitHubRangeSource',
                              side_effect=lambda url, length: MemorySource(archive, reads, None)):
                prepared = cli.run(request, repositories=self.repositories, fetcher=transport)
                self.assertTrue(reads)
                self.assertEqual((Path(prepared['candidate']['cohort']) / DEPLOYMENT).read_bytes(), expected)
                reads.clear()
                again = cli.run(request, repositories=self.repositories, fetcher=transport)
        self.assertEqual(reads, [])
        self.assertEqual(again['candidate'], prepared['candidate'])

    def test_signed_foreign_ui_is_refused_before_installation_changes(self):
        for platform in PLATFORMS:
            for edition, foreign in permutations(EDITIONS, 2):
                with self.subTest(platform=platform, edition=edition, foreign=foreign):
                    case = self.root / f'{platform}-{edition}-{foreign}'
                    request = self.request(case, platform, edition, edition)
                    # The foreign payload is correctly signed under this edition's catalogue name.
                    transport, _ = self.repository(platform, edition, foreign)
                    before = {name: tree_snapshot(case / name) for name in ('base', 'data')}
                    factory = Mock()
                    request.update(action='install', activation={})
                    with self.assertRaisesRegex(stage.StageError, '(?i)edition'):
                        cli.run(request, repositories=self.repositories, fetcher=transport,
                                lifecycle_factory=factory)
                    factory.assert_not_called()
                    self.assertFalse(Path(request['installation_store']).exists())
                    self.assertEqual({name: tree_snapshot(case / name) for name in before}, before)
                    cache = Path(request['cache'])
                    self.assertFalse(list(cache.rglob('component-bundle.json')))
                    self.assertFalse(list((cache / 'receipts').glob('*.json')))

    def test_signed_foreign_ui_keeps_existing_selector_byte_for_byte(self):
        platform = 'windows-x86_64'
        case = self.root / 'existing'
        request = self.request(case, platform, 'cli', 'cli')
        transport, _ = self.repository(platform, 'cli', 'headless')
        store = Path(request['installation_store'])
        base = Path(request['base_cohort'])
        store.parent.mkdir()
        context, context_sha = stage.context_from_bytes(json_bytes(request['context']))
        CohortStore.initialize(store, base, context, context_sha, running_base=base)
        with stage.owned_lock(store):
            pass
        before = tree_snapshot(store)
        request.update(action='install', activation={})
        factory = Mock()
        with self.assertRaisesRegex(stage.StageError, '(?i)edition'):
            cli.run(request, repositories=self.repositories, fetcher=transport,
                    lifecycle_factory=factory)
        factory.assert_not_called()
        self.assertEqual(tree_snapshot(store), before)

    def test_signed_graphical_candidate_cannot_remove_the_running_update_runtime(self):
        platform = 'windows-x86_64'
        case = self.root / 'missing-update-runtime'
        request = self.request(case, platform, None, None)
        request['selected'] = ['ui']
        transport, _ = self.repository(platform, None, None, with_update_runtime=False)
        transport._fetch = Mock(wraps=transport._fetch)
        with self.assertRaisesRegex(stage.StageError, r'requires its deployment\.json'):
            cli.run(request, repositories=self.repositories, fetcher=transport)
        self.assertFalse(Path(request['installation_store']).exists())
        self.assertNotIn(f'{TARGETS_URL}components-{SEQUENCE}.zip',
                         [call.args[0] for call in transport._fetch.call_args_list])

    def test_rollback_refuses_an_intact_previous_cohort_of_another_edition(self):
        platform = 'windows-x86_64'
        case = self.root / 'rollback'
        request = self.request(case, platform, 'cli', 'cli')
        store = Path(request['installation_store'])
        base = Path(request['base_cohort'])
        store.parent.mkdir()
        context, context_sha = stage.context_from_bytes(json_bytes(request['context']))
        installation = CohortStore.initialize(store, base, context, context_sha, running_base=base)
        previous = store / 'cohorts' / ('a' * 20)
        write_base(previous, platform, 'headless')
        current = installation.selector()
        current['previous'] = dict(schema=current['schema'], network=current['network'],
            genesis_hash=current['genesis_hash'], cohort=str(previous),
            inventory_sha256=inventory(previous)[2], sequence=SEQUENCE-2)
        with stage.owned_lock(store):
            (store / 'current.json').write_bytes(json_bytes(current))
        before = tree_snapshot(case)

        del request['selected']
        request.update(action='rollback', activation={})
        factory = Mock()
        with self.assertRaisesRegex(stage.StageError, '(?i)edition'):
            cli.run(request, repositories=self.repositories, lifecycle_factory=factory)
        factory.assert_not_called()
        self.assertEqual(tree_snapshot(case), before)

    def test_foreign_running_base_is_refused_without_writes(self):
        for platform in PLATFORMS:
            for edition, foreign in permutations(EDITIONS, 2):
                with self.subTest(platform=platform, edition=edition, foreign=foreign):
                    case = self.root / f'{platform}-{edition}-{foreign}'
                    request = self.request(case, platform, edition, foreign)
                    transport, _ = self.repository(platform, edition, edition)
                    transport._fetch = Mock(wraps=transport._fetch)
                    before = tree_snapshot(case)
                    with self.assertRaisesRegex(stage.StageError, '(?i)edition'):
                        cli.run(request, repositories=self.repositories, fetcher=transport)
                    transport._fetch.assert_not_called()
                    self.assertEqual(tree_snapshot(case), before)


if __name__ == '__main__':
    unittest.main()
