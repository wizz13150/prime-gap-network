"""Verify optional notes and legacy staging without a node, network or signing key.

Set PGN_SIGNED_RELEASE_FIXTURES to the directory containing the local signed
Horizon qualification releases to also run the exact historical reader replay.
The notes target is introduced after TUF metadata verification in that replay.
"""
import importlib.util
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
from types import SimpleNamespace
import unittest
from unittest.mock import Mock, patch
from urllib.parse import unquote, urlsplit


ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT/'tools'), str(ROOT/'src/update')]
from tuf.api.exceptions import DownloadError, DownloadHTTPError, UnsignedMetadataError
from tuf.api.metadata import Metadata, TargetFile, Targets
from tuf.ngclient.fetcher import FetcherInterface
import horizon_update_client as update
import stage_component_bundle as stage
from horizon_update_bootstrap import REPOSITORIES


class FixtureFetcher(FetcherInterface):
    def __init__(self, targets=()):
        self.files = dict(targets)
        self.requests = []
        self.offline = False

    def _fetch(self, url):
        basename = unquote(urlsplit(url).path.rsplit('/', 1)[-1])
        self.requests.append(basename)
        if self.offline:
            raise DownloadError('Fixture network disconnected')
        data = self.files.get(basename)
        if data is None:
            raise DownloadHTTPError('Fixture target absent', 404)
        if isinstance(data, Path):
            with data.open('rb') as stream:
                while chunk := stream.read(1024 * 1024):
                    yield chunk
        else:
            yield data


def sample_notes(*versions):
    return json.dumps([
        dict(version=version, title=f'Horizon Beta {version}', date='2026-12-25',
             added=[], improved=['La mise à jour est visible avant le téléchargement.'], fixed=[],
             impact=dict(miner='Mineur.', node='Nœud.', light_miner='Light Miner.'))
        for version in versions
    ], ensure_ascii=False).encode()


class ReleaseNotesTests(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.version = '148'
        self.sequence = 166
        self.name = update.release_notes_name(self.version, self.sequence)
        self.raw = sample_notes('148', '147', '145', '143.1')
        self.client = object.__new__(update.AuthenticatedUpdates)
        self.client.metadata = Path(folder.name)
        self.client.cache = Path(folder.name)/'cache'
        self.client.bootstrap_sha256 = '0'*64
        self.client.target_url = 'https://fixtures.invalid/releases/'
        self.fetch = FixtureFetcher()
        self.client.fetcher = self.fetch
        self.receipt = self.client.cache.parent / 'release-notes' / self.client.bootstrap_sha256 / self.name
        for role in ('timestamp', 'snapshot', 'targets'):
            (self.client.metadata/(role+'.json')).write_bytes(role.encode())
        self.trust = Mock()
        self.trust.root.consistent_snapshot = True
        self.client._notes_root = Mock(return_value=self.trust)
        self.trust.update_delegated_targets.return_value = Targets(
            targets={self.name: TargetFile.from_data(self.name, self.raw)})
        self.download_name = update.digest(self.raw) + '.' + self.name
        self.fetch.files[self.download_name] = self.raw

    def notes(self, version=None, sequence=None):
        return self.client.release_notes(version or self.version, sequence or self.sequence)

    def assert_unavailable(self, result):
        self.assertFalse(result['publisher_authenticated'])
        self.assertEqual(result['release_notes'], [])
        self.assertFalse(self.receipt.exists())

    def test_present_and_version_skipped(self):
        result = self.notes()
        self.assertTrue(result['publisher_authenticated'])
        self.assertEqual([row['version'] for row in result['release_notes']],
                         ['148', '147', '145', '143.1'])
        self.assertEqual(self.fetch.requests, [self.download_name])
        self.assertTrue(self.receipt.is_file())
        self.trust.update_delegated_targets.assert_called_once_with(b'targets', 'targets', 'root')

    def test_absence_does_not_attempt_download(self):
        self.trust.update_delegated_targets.return_value = Targets(targets={})
        self.assert_unavailable(self.notes())
        self.assertEqual(self.fetch.requests, [])

    def test_metadata_signature_rejection_never_fetches_notes(self):
        self.trust.update_delegated_targets.side_effect = UnsignedMetadataError('Fixture signature rejected')
        self.assert_unavailable(self.notes())
        self.assertEqual(self.fetch.requests, [])

    def test_invalid_downloaded_bytes_are_not_exposed(self):
        self.fetch.files[self.download_name] = b'!' + self.raw[1:]
        self.assert_unavailable(self.notes())

    def test_note_length_over_signed_budget_is_never_downloaded(self):
        self.trust.update_delegated_targets.return_value = Targets(targets={
            self.name: TargetFile.from_data(self.name, b' ' * (update.MAX_RELEASE_NOTES + 1))})
        self.assert_unavailable(self.notes())
        self.assertEqual(self.fetch.requests, [])

    def test_unreadable_signed_target_is_not_exposed(self):
        raw = b'[\x80]'
        self.trust.update_delegated_targets.return_value = Targets(
            targets={self.name: TargetFile.from_data(self.name, raw)})
        self.fetch.files[update.digest(raw)+'.'+self.name] = raw
        self.assert_unavailable(self.notes())

    def test_other_sequence_cannot_be_substituted_after_rollback(self):
        self.assert_unavailable(self.notes('148', 165))
        self.assert_unavailable(self.notes('147', 165))
        self.assertEqual(self.fetch.requests, [])
        wrong = sample_notes('147', '145')
        with self.assertRaisesRegex(stage.StageError, 'different release'):
            update.parse_release_notes(wrong, '148')

    def test_disconnected_network_is_optional(self):
        self.fetch.offline = True
        self.assert_unavailable(self.notes())
        self.assertEqual(self.fetch.requests, [self.download_name])

    def test_reopening_authenticates_retained_notes_offline(self):
        targets = Metadata(Targets(targets={self.name: TargetFile.from_data(self.name, self.raw)}))
        (self.client.metadata/'targets.json').write_bytes(targets.to_bytes())
        first = self.notes()
        self.fetch.offline = True
        self.assertEqual(self.notes(), first)
        self.trust.root.verify_delegate.assert_called_once()
        self.assertEqual(self.fetch.requests, [self.download_name])

    def test_corrupted_retained_notes_are_discarded(self):
        targets = Metadata(Targets(targets={self.name: TargetFile.from_data(self.name, self.raw)}))
        (self.client.metadata/'targets.json').write_bytes(targets.to_bytes())
        self.notes()
        update._keep_release_notes(self.receipt, targets.to_bytes(), b'!' + self.raw[1:])
        self.fetch.offline = True
        result = self.notes()
        self.assertEqual(result['release_notes'], [])
        self.assertFalse(result['publisher_authenticated'])

    def test_real_history_is_valid_and_newest_first(self):
        history = ROOT/'data/release-notes/release-notes-158-176.json'
        notes = update.parse_release_notes(history.read_bytes(), '158')
        self.assertEqual([row['version'] for row in notes if int(row['version'].split('.')[0]) > 144],
                         ['158', '157', '156', '155', '154', '153', '152', '151', '150', '149', '148', '147', '146', '145'])


class ReferenceTufNotesTests(unittest.TestCase):
    def test_signed_notes_and_notes_outage_before_authenticated_preparation(self):
        from test_authenticated_updates import UpdateTests

        fixture = UpdateTests()
        fixture.setUp()
        self.addCleanup(fixture.tearDown)
        name = update.release_notes_name('1.0.0', 2)
        raw = sample_notes('1.0.0')
        fixture.publish(extra={name: raw})
        client = fixture.client()
        client.refresh(['cpu'])
        del fixture.transport.files[fixture.target + name]
        self.assertFalse(client.release_notes('1.0.0', 2)['publisher_authenticated'])
        self.assertTrue(client.prepare(['cpu'])['publisher_authenticated'])
        fixture.transport.files[fixture.target + name] = raw
        self.assertTrue(client.release_notes('1.0.0', 2)['publisher_authenticated'])


@unittest.skipUnless(os.environ.get('PGN_SIGNED_RELEASE_FIXTURES'), 'Local signed fixture directory not set')
class LegacyReleaseNotesTests(unittest.TestCase):
    fixtures = {
        '143.1': ('521e7d8c', '1.0.30', '1.0.90', '1.0.94'),
        '144': ('c3e741c7', '1.0.31', '1.0.91', '1.0.95'),
        '145': ('4d15c0b9', '1.0.31', '1.0.91', '1.0.96'),
        '146': ('91c7b2f4', '1.0.32', '1.0.91', '1.0.96'),
        '147': ('813f7ade', '1.0.32', '1.0.91', '1.0.97'),
    }

    def test_existing_tuf_chain_and_target_bytes_are_verified_without_notes(self):
        release = Path(os.environ['PGN_SIGNED_RELEASE_FIXTURES'])/'gold-551f12d3-beta147-seq165'
        metadata = release/'metadata'
        channel = REPOSITORIES['testnet']
        catalogue_name = 'components-linux-x86_64.json'
        catalogue_target = Metadata.from_file(str(metadata/'targets.json')).signed.targets[catalogue_name]
        catalogue = release / (catalogue_target.hashes['sha256']+'.'+catalogue_name)
        transport = FixtureFetcher({**{path.name: path for path in metadata.iterdir()},
                                    catalogue.name: catalogue})
        with tempfile.TemporaryDirectory() as work:
            root = Path(work)
            context, sha = stage.context_from_bytes(json.dumps(dict(
                schema='PGN_COMPONENT_STAGE_CONTEXT_V1', platform='linux-x86_64', network='testnet',
                genesis_hash=channel['genesis_hash'], compatibility_set=channel['compatibility_set'],
                minimum_sequence=165, protected_roots=[str(root/'installed')], installed=[]
            )).encode())
            client = update.AuthenticatedUpdates(root/'cache', channel['root'].encode(),
                                                channel['root_sha256'], channel['metadata_url'],
                                                channel['targets_url'], context, sha, fetcher=transport)
            view = client.refresh(['ui'])
            self.assertTrue(view['publisher_authenticated'])
            self.assertGreater(view['bundle_download_bytes'], 0)
            self.assertGreater(view['components'][0]['payload_bytes'], 0)
            _, authenticated = client._fetch_release_notes(client._notes_root(), catalogue_name)
            self.assertEqual(authenticated, catalogue.read_bytes())
            with self.assertRaisesRegex(stage.StageError, 'Invalid release notes history'):
                update.parse_release_notes(authenticated, '147')
            self.assertFalse(client.release_notes('147', 165)['publisher_authenticated'])
            print('linux-x86_64: original TUF chain and Linux catalogue verified; no signed notes in Beta 147')

    def test_actual_legacy_reader_stages_with_an_extra_target(self):
        base = Path(os.environ['PGN_SIGNED_RELEASE_FIXTURES'])
        published_148 = base/'gold-551f12d3-beta148-seq166'
        version, sequence = ('148', 166) if published_148.is_dir() else ('147', 165)
        available = base/f'gold-551f12d3-beta{version}-seq{sequence}'
        channel = REPOSITORIES['testnet']
        client_blobs = {
            subprocess.check_output(['git', 'rev-parse', commit+':src/update/horizon_update_client.py'],
                                    cwd=ROOT, text=True).strip()
            for commit, *_ in self.fixtures.values()
        }
        self.assertEqual(len(client_blobs), 1)
        with tempfile.TemporaryDirectory() as work:
            work = Path(work)
            source = work/'historical_update_client.py'
            source.write_bytes(subprocess.check_output(
                ['git', 'cat-file', 'blob', client_blobs.pop()], cwd=ROOT))
            spec = importlib.util.spec_from_file_location('historical_update_client', source)
            old = importlib.util.module_from_spec(spec)
            spec.loader.exec_module(old)
            metadata = available/'metadata'
            published = Metadata.from_file(str(metadata/'targets.json')).signed.targets
            for platform, suffix in (('windows-x86_64', ''), ('linux-x86_64', '-linux-x86_64')):
                catalog_name = 'components'+suffix+'.json'
                catalog_target = published[catalog_name]
                catalog = available / (catalog_target.hashes['sha256']+'.'+catalog_name)
                catalogue = json.loads(catalog.read_bytes())
                archive_name = catalogue['bundle_target']
                package_versions = {row['id']: row['version'] for row in catalogue['manifest']['components']}
                archive_target = published[archive_name]
                archive = available / archive_name
                transport = FixtureFetcher({
                    **{path.name: path for path in metadata.iterdir()},
                    catalog.name: catalog,
                    archive_target.hashes['sha256']+'.'+archive_name: archive,
                })
                proof = update.release_notes_name(version, sequence)
                def allow_optional_target(updater):
                    refresh = updater.refresh
                    def refresh_with_optional_target():
                        refresh()
                        updater._trusted_set.targets.targets.setdefault(
                            proof, TargetFile.from_data(proof, sample_notes(version)))
                    updater.refresh = refresh_with_optional_target
                    return updater
                for installed, (_, core, gpu, ui) in self.fixtures.items():
                    installed_versions = dict(core=core, gpu=gpu, ui=ui, cpu='1.0.0')
                    selected = [identity for identity, available_version in package_versions.items()
                                if available_version != installed_versions[identity]]
                    selection = selected or ['ui']  # Same-release staging exercises the exact reader too.
                    context, sha = stage.context_from_bytes(json.dumps(dict(
                        schema='PGN_COMPONENT_STAGE_CONTEXT_V1', platform=platform, network='testnet',
                        genesis_hash=channel['genesis_hash'], compatibility_set=channel['compatibility_set'],
                        minimum_sequence=sequence, protected_roots=[str(work/'running')],
                        installed=[dict(id=component, version=number, abi='pgn.gold-testnet.v1')
                                   for component, number in installed_versions.items()]
                    )).encode())
                    client = old.AuthenticatedUpdates(work/('cache-'+platform), channel['root'].encode(),
                                                     channel['root_sha256'], channel['metadata_url'],
                                                     channel['targets_url'], context, sha, fetcher=transport)
                    original = client._updater
                    with patch.object(client, '_updater', side_effect=lambda: allow_optional_target(original())):
                        result = client.refresh(selection)
                        self.assertEqual((result['release_version'], result['sequence']), (version, sequence))
                        self.assertTrue(result['publisher_authenticated'])
                        with client.prepared(selection) as prepared:
                            self.assertTrue(prepared['publisher_authenticated'])
                            self.assertEqual(prepared['archive_sha256'], archive_target.hashes['sha256'])
                    self.assertFalse(any(proof in request for request in transport.requests))
                    components = ', '.join(selection)
                    print(f'{platform}: {installed} -> {version}, signed staging ({components}); optional notes untouched')


if __name__ == '__main__':
    unittest.main()
