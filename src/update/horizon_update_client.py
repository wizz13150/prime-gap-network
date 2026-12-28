"""Authenticate component discovery/downloads with python-tuf.

This module never launches a payload, changes installed code, controls a miner,
or accesses wallet files. Activation remains a separate lifecycle transaction.
The caller supplies the build-pinned bootstrap root, not a downloaded trust key.
"""
import base64
import hashlib
import errno
import json
import os
import shutil
import tempfile
import uuid
from contextlib import contextmanager
from datetime import date
from itertools import combinations
from pathlib import Path
import re
from urllib.parse import urlsplit

from tuf.api.metadata import Metadata, Targets
from tuf.ngclient import Updater
from tuf.ngclient._internal.trusted_metadata_set import TrustedMetadataSet
from tuf.ngclient.config import UpdaterConfig
from tuf.ngclient.fetcher import FetcherInterface
from tuf.api.exceptions import (DownloadError, DownloadLengthMismatchError,
                                LengthOrHashMismatchError, RepositoryError)
import stage_component_bundle as stage
import horizon_update_progress as progress
from horizon_update_bootstrap import REPOSITORIES

MAX_CATALOG = 128 * 1024
MAX_RELEASE_NOTES = 64 * 1024
RELEASE_VERSION = re.compile(r'(?:0|[1-9][0-9]{0,8})(?:\.(?:0|[1-9][0-9]{0,8})){0,3}\Z')
UPDATER_CONFIG = UpdaterConfig(max_root_rotations=32, max_delegations=1,
                              root_max_length=262144, timestamp_max_length=16384,
                              snapshot_max_length=262144, targets_max_length=1048576,
                              app_user_agent='PGN-Horizon-Updater')
# Signed metadata of the release a preparation used. TUF's own bounds apply to
# each part; the whole record stays far below this file bound.
MAX_EVIDENCE = 2 * 1024 * 1024
EVIDENCE_SCHEMA = 'PGN_RELEASE_EVIDENCE_V1'
# Retention target for disposable artifacts, not a lifetime or admission quota.
# Signed single-download/extraction bounds and actual disk-space admission are
# enforced separately. One in-flight update may need more than this target.
MAX_CACHE = 1024 * 1024 * 1024
MAX_TARGET = 512 * 1024 * 1024
SPACE_RESERVE = 16 * 1024 * 1024
MARKER = b'PGN_AUTHENTICATED_UPDATE_CACHE_V1\n'
NAME = re.compile(r'[A-Za-z0-9][A-Za-z0-9._-]{0,180}\Z')
COMPONENT_ARCHIVE = re.compile(r'components(?:-linux-x86_64)?(?:-(?:cli|headless)(?:-debian13)?)?-[0-9]+\.zip\Z')


def digest(data):
    return hashlib.sha256(data).hexdigest()


def release_notes_name(version, sequence):
    stage.require(type(version) is str and RELEASE_VERSION.fullmatch(version)
                  and stage._integer(sequence, 1, 2**53-1), 'Invalid release notes identity')
    return f'release-notes-{version}-{sequence}.json'


def parse_release_notes(raw, version):
    stage.require(len(raw) <= MAX_RELEASE_NOTES, 'Release notes exceed their byte limit')
    notes = stage._json(raw.decode('utf-8'))
    stage.require(type(notes) is list and 1 <= len(notes) <= 128, 'Invalid release notes history')

    def plain(text, maximum):
        stage.require(type(text) is str and text == text.strip() and 0 < len(text) <= maximum
                      and all(char.isprintable() or char in '\u00a0\u202f' for char in text),
                      'Invalid release notes text')

    previous = None
    for record in notes:
        stage._keys(record, 'version title date added improved fixed impact')
        label = record['version']
        stage.require(type(label) is str and RELEASE_VERSION.fullmatch(label), 'Invalid release notes version')
        order = tuple(int(part) for part in label.split('.'))
        order += (0,) * (4 - len(order))
        stage.require(previous is None or order < previous, 'Release notes history must decrease')
        previous = order
        plain(record['title'], 160)
        day = record['date']
        stage.require(type(day) is str and re.fullmatch(r'\d{4}-\d{2}-\d{2}', day)
                      and date.fromisoformat(day).isoformat() == day, 'Invalid release notes date')
        count = 0
        for section in ('added', 'improved', 'fixed'):
            lines = record[section]
            stage.require(type(lines) is list, 'Invalid release notes section')
            for text in lines:
                plain(text, 1024)
            count += len(lines)
        stage.require(count > 0, 'Release notes entry is empty')
        stage._keys(record['impact'], 'miner node light_miner')
        for text in record['impact'].values():
            plain(text, 1024)
    stage.require(notes[0]['version'] == version, 'Release notes describe a different release')
    return notes


def _keep_release_notes(receipt, signed, raw):
    stage._plain_chain(receipt)
    receipt.parent.mkdir(parents=True, exist_ok=True)
    record = dict(targets=base64.b64encode(signed).decode('ascii'),
                  notes=base64.b64encode(raw).decode('ascii'))
    pending = receipt.with_name('.pending-notes-' + uuid.uuid4().hex)
    try:
        with pending.open('x', encoding='ascii') as stream:
            json.dump(record, stream, separators=(',', ':'))
        os.replace(pending, receipt)
    finally:
        pending.unlink(missing_ok=True)


# Shared OS lock also protects staging/installation writers across crashes.
locked_cache = stage.owned_lock

class WindowsCacheUpdater(Updater):
    def _update_root_symlink(self):
        # Windows shares can refuse root metadata links even when the cache
        # is writable. Keep TUF's verified root history and atomically write
        # the same current root to the conventional non-versioned path.
        version = self._trusted_set.root.version
        current = Path(self._dir, 'root_history', f'{version}.root.json')
        root = stage._read_plain(current, self.config.root_max_length)
        alias = Path(self._dir, 'root.json')
        if (alias.is_file() and not stage._linked(alias) and alias.stat().st_size == len(root)
                and stage._read_plain(alias, len(root)) == root):
            return
        self._persist_metadata('root', root)


class _NoNetwork(FetcherInterface):
    """Transport for checks that must never contact a server."""
    def _fetch(self, url):
        raise DownloadError('This check works offline and requested no download.')


class AuthenticatedUpdates:
    def __init__(self, cache, bootstrap, bootstrap_sha256, metadata_url,
                 target_url, context, context_sha256, *, fetcher=None, cache_wait_seconds=0):
        stage.require(type(bootstrap) is bytes and len(bootstrap) <= 262144
                      and stage.DIGEST.fullmatch(bootstrap_sha256)
                      and digest(bootstrap) == bootstrap_sha256,
                      'Build-pinned bootstrap root differs')
        for url in (metadata_url, target_url):
            parsed = urlsplit(url)
            stage.require(parsed.scheme == 'https' and parsed.hostname
                          and not parsed.username and not parsed.password
                          and not parsed.query and not parsed.fragment
                          and url.endswith('/'), 'Explicit HTTPS repository required')
        self.context, self.context_sha256 = context, context_sha256
        self.cache_wait_seconds = cache_wait_seconds
        self.cache_repairs = []
        self.cache_cleanup_warning = ''
        # Signed metadata and catalogue verified by the last online refresh.
        self.release_evidence = None
        self._pins = set()
        self.cache = stage._cache_path(cache, context)
        self._initialize_cache()
        self.bootstrap, self.bootstrap_sha256 = bootstrap, bootstrap_sha256
        self.metadata_url, self.target_url = metadata_url, target_url
        repository = REPOSITORIES.get(context['network'], {})
        self.github_ranges = (fetcher is None and target_url == repository.get('targets_url')
                              and urlsplit(target_url).hostname == 'github.com')
        self.fetcher = progress.ProgressFetcher(
            fetcher or progress.ResumableTargetFetcher(app_user_agent='PGN-Horizon-Updater')
        )
        namespace=self.cache/bootstrap_sha256[:20]
        stage._plain_chain(namespace);namespace.mkdir(parents=True,exist_ok=True)
        marker=namespace/'.bootstrap-sha256';expected=(bootstrap_sha256+'\n').encode()
        if not marker.exists():
            temporary=namespace/('.bootstrap-'+uuid.uuid4().hex+'.pending')
            try:
                with temporary.open('xb')as stream:stream.write(expected);stream.flush();os.fsync(stream.fileno())
                try:os.link(temporary,marker)
                except FileExistsError:pass
            finally:temporary.unlink(missing_ok=True)
        stage.require(stage._read_plain(marker,65)==expected,'Update cache namespace belongs to another full bootstrap root')
        self.metadata = namespace / 'metadata'
        self.targets = namespace / 'targets'
        stage._plain_chain(self.metadata)
        stage._plain_chain(self.targets)
        self.metadata.mkdir(parents=True, exist_ok=True)
        self.targets.mkdir(parents=True, exist_ok=True)

    def _initialize_cache(self):
        owner = self.cache / '.owner'
        if not os.path.lexists(owner):
            self.cache.parent.mkdir(parents=True, exist_ok=True)
            # Hold the lock outside the cache while an empty legacy cache is
            # replaced. Other Windows processes can see a delete-pending
            # directory as access denied until the replacement is published.
            with locked_cache(self.cache.parent, wait_seconds=5, lock_name='.pgn-cache-init.lock'):
                if not os.path.lexists(owner):
                    self._publish_cache()
        stage.require(stage._read_plain(owner, 128) == MARKER, 'Unowned update cache refused')

    def _publish_cache(self):
        # rmdir admits only a dedicated, empty legacy cache.
        try:
            self.cache.rmdir()
        except FileNotFoundError:
            pass
        except OSError as error:
            if os.path.lexists(self.cache / '.owner'):
                return
            raise stage.StageError('Unowned update cache refused') from error
        with tempfile.TemporaryDirectory(prefix='.pgn-cache-init-', dir=self.cache.parent) as folder:
            prepared = Path(folder) / 'cache'
            prepared.mkdir(mode=0o700)
            with (prepared / '.owner').open('xb') as stream:
                stream.write(MARKER)
                stream.flush()
                os.fsync(stream.fileno())
            try:
                os.rename(prepared, self.cache)
            except OSError:
                if not os.path.lexists(self.cache / '.owner'):
                    raise

    def _cache_size(self):
        # Validate the complete tree before a reclamation can remove anything.
        total, sizes = 0, {}
        for base, dirs, files in os.walk(self.cache, followlinks=False):
            for name in dirs + files:
                file = Path(base) / name
                if stage._linked(file):
                    # python-tuf7 intentionally maintains this ONE relative
                    # alias. Windows without symlink permission uses a hardlink.
                    # The target still undergoes TUF root-chain verification.
                    namespace = file.parent.parent
                    stage.require(file.name == 'root.json' and file.parent.name == 'metadata'
                                  and namespace.parent == self.cache and file.is_symlink()
                                  and re.fullmatch(r'[0-9a-f]{20}', namespace.name),
                                  'Linked update-cache entry')
                    marker = stage._read_plain(namespace/'.bootstrap-sha256', 65).decode().strip()
                    stage.require(stage.DIGEST.fullmatch(marker) and marker.startswith(namespace.name),
                                  'TUF root namespace binding differs')
                    link = os.readlink(file).replace('\\', '/')
                    stage.require(re.fullmatch(r'root_history/[1-9][0-9]{0,18}\.root\.json', link),
                                  'Unexpected TUF root alias')
                    target = stage._plain_chain(file.parent / link)
                    stage.require(target.is_file() and target.stat().st_size <= 262144,
                                  'TUF root alias target is unavailable or outside bounds')
            for name in files:
                file = Path(base)/name
                length = file.stat().st_size
                total += length
                relative = file.relative_to(self.cache)
                top = self.cache/relative.parts[0]
                sizes[top] = sizes.get(top, 0)+length
                sizes[file] = length
        return total, sizes

    def _discard_stage(self, path, *, interrupted_init=False):
        # Downloaded/extracted code only. Installed cohorts live in a different
        # owned store. The cache OS lock is held through stage consumption too.
        stage._plain_chain(path)
        stage.require(path.parent == self.cache and re.fullmatch(r's-[0-9a-f]{20}', path.name),
                      'Unowned cached stage refused')
        marker=path/'.pgn-stage-cache'
        raw=stage._read_plain(marker,64) if os.path.lexists(marker) else b''
        if raw!=stage.MARKER:
            # The exact signed-release namespace may have been interrupted
            # while creating its two markers. Never adopt unknown contents.
            initial={'.pgn-stage-cache':stage.MARKER,'.writer.lock':b'1'}
            stage.require(interrupted_init and all(p.name in initial and
                initial[p.name].startswith(stage._read_plain(p,64)) for p in path.iterdir()),
                'Unowned cached stage refused')
        receipts = self.cache/'receipts'
        receipt_bytes = 0
        if receipts.exists():
            stage._plain_chain(receipts)
            for receipt in receipts.iterdir():
                if re.fullmatch(path.name[2:]+r'[0-9a-f]{44}\.json', receipt.name):
                    stage._plain_chain(receipt)
                    receipt_bytes += receipt.stat().st_size
                    receipt.unlink()
        # A crash during removal leaves a recognizable, owned scratch tree.
        pending = self.cache/('.pending-gc-'+uuid.uuid4().hex)
        os.rename(path, pending)
        self._discard_interrupted_gc(pending)
        return receipt_bytes

    def _discard_interrupted_gc(self, path):
        stage.require(path.parent == self.cache and
                      re.fullmatch(r'\.pending-gc-[0-9a-f]{32}', path.name),
                      'Unsafe cache cleanup target')
        stage._plain_chain(path)
        # The complete tree was checked by _cache_size; no links may be followed.
        shutil.rmtree(path)

    def _unused_candidates(self):
        # Reclaim oldest derived artifacts, never TUF metadata/root history,
        # unknown files, installed programs, or a source currently being copied.
        candidates = []
        for path in self.cache.iterdir():
            if re.fullmatch(r'\.pending-gc-[0-9a-f]{32}', path.name) and path.is_dir():
                candidates.append((-1, 0, path, 'gc'))
            elif re.fullmatch(r's-[0-9a-f]{20}', path.name) and path.is_dir():
                marker=path/'.pgn-stage-cache'
                if marker.is_file() and stage._read_plain(marker,64)==stage.MARKER:
                    candidates.append((0, path.stat().st_mtime_ns, path, 'stage'))
        # Targets under previous build-pinned roots are expendable too. Keep
        # every root's trusted metadata, including its anti-rollback history.
        for namespace in self.cache.iterdir():
            if not re.fullmatch(r'[0-9a-f]{20}', namespace.name) or not namespace.is_dir():
                continue
            marker = namespace/'.bootstrap-sha256'
            if not marker.is_file():
                continue
            root_hash = stage._read_plain(marker, 65).decode().strip()
            if not stage.DIGEST.fullmatch(root_hash) or not root_hash.startswith(namespace.name):
                continue
            targets = namespace/'targets'
            if not targets.is_dir():
                continue
            for path in targets.iterdir():
                # Partial archives and verified selected files are kept for
                # the next attempt while they belong to the current release.
                if path.is_file() and (re.fullmatch(r'[0-9a-f]{64}-[A-Za-z0-9][A-Za-z0-9._-]{0,180}', path.name)
                                      or re.fullmatch(r'\.(?:partial|member)-[0-9a-f]{64}', path.name)
                                      or re.fullmatch(r'\.range-[0-9a-f]{64}-[0-9a-f]{1,8}-[0-9a-f]{1,8}', path.name)
                                      or re.fullmatch(r'\.pending-download-[0-9a-f]{32}', path.name)):
                    candidates.append((1, path.stat().st_mtime_ns, path, 'target'))
        return sorted(candidates)

    def storage_summary(self):
        """Inventory only; use the same ownership checks as actual reclamation."""
        total, sizes = self._cache_size()
        candidates = [(path, kind) for _, _, path, kind in self._unused_candidates()
                      if path not in self._pins]
        return dict(path=str(self.cache), total_bytes=total,
                    reclaimable_bytes=sum(sizes.get(path, 0) for path, _ in candidates),
                    candidate_count=len(candidates),
                    preserved='Trusted update history, unknown files and active preparations')

    def _quota(self, additional=0, *, discard_unused=False):
        total, sizes = self._cache_size()
        if not discard_unused and total + additional <= MAX_CACHE:
            return
        for _, _, path, kind in self._unused_candidates():
            if path in self._pins:
                continue
            if kind == 'stage':
                total -= self._discard_stage(path)
            elif kind == 'gc':
                self._discard_interrupted_gc(path)
            else:
                stage._plain_chain(path).unlink()
            # Charge one inventory walk, not a full rescan per old release.
            total -= sizes.get(path, 0)
            if not discard_unused and total + additional <= MAX_CACHE:
                return
        # Nothing disposable remains. Do not turn a retention target into an
        # inability to refresh or install a valid bounded update. In particular,
        # never erase trusted TUF history to satisfy this target. Download and
        # extraction still admit their real peak against available disk space.
        self.cache_budget_pressure = dict(retained_bytes=total,
                                          requested_bytes=additional,
                                          retention_target_bytes=MAX_CACHE)

    def _cleanup_unused(self):
        try:
            self._quota(discard_unused=True)
        except (OSError, stage.StageError):
            self.cache_cleanup_warning = ('Temporary update files could not be cleaned; '
                'the verified installation is retained. Cleanup will retry on a later update.')

    def _updater(self, fetcher=None):
        progress.report('metadata',force=True)
        updater = WindowsCacheUpdater if os.name == 'nt' else Updater
        return updater(str(self.metadata), self.metadata_url, str(self.targets),
                       self.target_url, fetcher=fetcher or self.fetcher, bootstrap=self.bootstrap,
                       config=UPDATER_CONFIG)

    def _signed_target(self, updater, name, maximum):
        stage.require(type(name) is str and NAME.fullmatch(name), 'Flat bounded target name required')
        target = updater.get_targetinfo(name)
        stage.require(target is not None and type(target.length) is int
                      and 0 < target.length <= maximum
                      and stage.DIGEST.fullmatch(target.hashes.get('sha256', '')),
                      'Signed target length/SHA256 unavailable or outside bounds')
        return target

    def partial_path(self, archive_sha256):
        """Where an interrupted package download waits for the next attempt."""
        stage.require(stage.DIGEST.fullmatch(archive_sha256), 'Invalid archive identity')
        return stage._plain_chain(self.targets / ('.partial-' + archive_sha256))

    def member_path(self, file_sha256):
        """A selected file received by range, named after its signed SHA-256."""
        stage.require(stage.DIGEST.fullmatch(file_sha256), 'Invalid file identity')
        return stage._plain_chain(self.targets / ('.member-' + file_sha256))

    def _target_url(self, updater, target):
        # Same address as python-tuf's download_target().
        path = target.path
        if updater._trusted_set.root.consistent_snapshot and updater.config.prefix_targets_with_hash:
            directory, separator, base = path.rpartition('/')
            path = f'{directory}{separator}{next(iter(target.hashes.values()))}.{base}'
        return self.target_url + path

    def _download_resumable(self, updater, target, destination, partial):
        """Fetch a package into a kept partial file, resuming where it stopped.

        Nothing is trusted before the complete file matches the signed length
        and SHA-256. A damaged resumed prefix is discarded and fetched once again.
        """
        url = self._target_url(updater, target)
        length = target.length
        for attempt in range(2):
            stage._plain_chain(partial)
            offset = partial.stat().st_size if partial.is_file() else 0
            if offset > length or (0 < offset < length and not self.fetcher.can_resume):
                offset = 0
            stage.require(shutil.disk_usage(self.targets).free >= length - offset + SPACE_RESERVE,
                          'Insufficient download disk space; free space and retry')
            progress.report('download', completed=offset, total=length, force=True)
            self.fetcher.target_length = length
            try:
                with partial.open('r+b' if partial.exists() else 'xb') as stream:
                    stream.seek(offset)
                    stream.truncate()
                    for chunk in self.fetcher.fetch_range(url, offset, length):
                        if stream.tell() + len(chunk) > length:
                            raise DownloadLengthMismatchError(
                                f'Downloaded {stream.tell() + len(chunk)} bytes exceeding the signed length {length}')
                        stream.write(chunk)
                    stream.flush()
                    os.fsync(stream.fileno())
            except DownloadLengthMismatchError:
                # The server sent more than was signed: nothing here is reusable.
                partial.unlink(missing_ok=True)
                raise
            except OSError as error:
                # Bytes already received stay for the next attempt.
                if error.errno in (errno.ENOSPC, getattr(errno, 'EDQUOT', -1)) or getattr(error, 'winerror', None) in (39,112):
                    raise stage.StageError('Insufficient download disk space; free space and retry') from error
                raise stage.StageError('Update download could not be written; check free space and folder access') from error
            finally:
                self.fetcher.target_length = 0
            if partial.stat().st_size < length:
                raise DownloadError('The connection closed before the whole update arrived. '
                                    'Try downloading again; it continues where it stopped.')
            try:
                with partial.open('rb') as stream:
                    target.verify_length_and_hashes(stream)
            except LengthOrHashMismatchError:
                partial.unlink()
                if offset and attempt == 0:
                    self.cache_repairs.append(target.path)
                    continue
                raise
            stage._publish_pending(partial, destination, lambda: False)
            return

    def _download(self, updater, name, maximum, *, reclaim=True, staged_bytes=0):
        target = self._signed_target(updater, name, maximum)
        destination = self.targets / (target.hashes['sha256'] + '-' + name)
        stage._plain_chain(destination)
        self._pins.add(destination)
        resumable = name.endswith('.zip')
        partial = self.partial_path(target.hashes['sha256']) if resumable else None
        received = 0
        if partial is not None:
            self._pins.add(partial)
            if partial.is_file():
                received = min(partial.stat().st_size, target.length)
        if reclaim:
            self._quota(0 if destination.exists() else target.length - received)
        if destination.exists():
            try:
                with destination.open('rb') as stream:
                    target.verify_length_and_hashes(stream)
            except LengthOrHashMismatchError:
                # Interrupted downloads are disposable derived code. Remove
                # only this exact plain cached target, then authenticate its
                # replacement normally; never relax the expected digest.
                stage._plain_chain(destination)
                destination.unlink()
                self.cache_repairs.append(name)
        cached = destination.exists()
        if staged_bytes:
            # At extraction the archive still occupies its target volume.
            # Use the signed payload size before any archive transfer. Stage
            # materialization rechecks actual free space and counts its metadata.
            archive_on_staging_volume = not cached and self.cache.stat().st_dev == self.targets.stat().st_dev
            required = staged_bytes + (target.length - received if archive_on_staging_volume else 0)
            stage.require(shutil.disk_usage(self.cache).free >= required + SPACE_RESERVE,
                          'Insufficient staging disk space; free space and retry')
        if not cached and resumable:
            self._download_resumable(updater, target, destination, partial)
        elif not cached:
            # TUF first downloads into its temporary volume, verifies that
            # file, then copies it into the cache. Two folders on one volume
            # therefore consume two target lengths at the peak, not one.
            volumes = {}
            for folder in (self.targets, Path(tempfile.gettempdir())):
                key = folder.stat().st_dev
                entry = volumes.setdefault(key, [0, shutil.disk_usage(folder).free])
                entry[0] += target.length
                entry[1] = min(entry[1], shutil.disk_usage(folder).free)
            for required, free in volumes.values():
                stage.require(free >= required + SPACE_RESERVE,
                              'Insufficient download disk space; free space and retry')
            self.fetcher.target_length = 0
            pending = self.targets / ('.pending-download-' + uuid.uuid4().hex)
            stage._plain_chain(pending)
            try:
                updater.download_target(target, filepath=str(pending))
                stage._plain_chain(pending)
                with pending.open('rb') as stream:
                    target.verify_length_and_hashes(stream)
                # Reuse the existing atomic, no-copy publication path. This
                # also works on update volumes without hardlink support.
                stage._publish_pending(pending, destination, lambda: False)
            except OSError as error:
                if error.errno in (errno.ENOSPC, getattr(errno, 'EDQUOT', -1)) or getattr(error, 'winerror', None) in (39,112):
                    raise stage.StageError('Insufficient download disk space; free space and retry') from error
                raise stage.StageError('Update download could not be written; check free space and folder access') from error
            finally:
                self.fetcher.target_length=0
                if pending.exists():
                    stage._plain_chain(pending)
                    pending.unlink()
        stage._plain_chain(destination)
        with destination.open('rb') as stream:
            target.verify_length_and_hashes(stream)
        if name.endswith('.zip'):progress.report('download',completed=target.length,total=target.length,force=True)
        return destination, target

    def _catalog_stem(self):
        stem = 'components' if self.context['platform'] == 'windows-x86_64' else 'components-linux-x86_64'
        edition = stage.edition_of(self.context)
        return f'{stem}-{edition}' if edition else stem

    def _catalog_name(self):
        return self._catalog_stem() + '.json'

    def _parse_catalog(self, raw, selected):
        catalog = stage._json(raw)
        stage._keys(catalog, 'schema bundle_target manifest')
        stage.require(catalog['schema'] == 'PGN_AUTHENTICATED_UPDATE_CATALOG_V1'
                      and type(catalog['bundle_target']) is str
                      and NAME.fullmatch(catalog['bundle_target'])
                      and catalog['bundle_target'].endswith('.zip'), 'Invalid authenticated catalogue')
        raw = json.dumps(catalog['manifest'], separators=(',', ':')).encode()
        manifest, components, files, chosen = stage._manifest(raw, self.context, selected)
        if 'ui' in chosen and stage.ui_deployment_entry(files, self.context) is None:
            base_descriptor = Path(self.context['protected_roots'][0]) / stage.DEPLOYMENT_DESCRIPTOR
            stage.require(not base_descriptor.exists(), 'UI update requires its deployment.json')
        bundle = catalog['bundle_target']
        if stage.edition_of(self.context) or COMPONENT_ARCHIVE.fullmatch(bundle):
            stage.require(bundle == f"{self._catalog_stem()}-{manifest['sequence']}.zip",
                          'Signed component archive name differs from the update edition, platform or sequence')
        return catalog, manifest, components, chosen

    def _catalog(self, updater, selected):
        updater.refresh()
        name=self._catalog_name()
        file, target = self._download(updater, name, MAX_CATALOG, reclaim=False)
        raw_catalog = stage._read_plain(file, MAX_CATALOG)
        catalog, manifest, components, chosen = self._parse_catalog(raw_catalog, selected)
        self._pin_current_preparation(updater, catalog['bundle_target'], components)
        self.release_evidence = self._capture_evidence(updater, name, raw_catalog)
        return catalog, manifest, components, chosen, target

    def _capture_evidence(self, updater, name, raw_catalog):
        """Keep the exact signed files this refresh trusted, for an offline install.

        python-tuf persists the metadata it verified. Bind each file to the
        version held in memory, so a mismatch only disables the offline path.
        """
        from tuf.api.metadata import Metadata
        trusted = updater._trusted_set
        limits = dict(timestamp=updater.config.timestamp_max_length,
                      snapshot=updater.config.snapshot_max_length,
                      targets=updater.config.targets_max_length)
        try:
            evidence = dict(schema=EVIDENCE_SCHEMA, catalog_name=name, catalog=raw_catalog.decode('utf-8'))
            for role, limit in limits.items():
                raw = stage._read_plain(self.metadata / (role + '.json'), limit)
                if Metadata.from_bytes(raw).signed.version != trusted[role].version:
                    return None
                evidence[role] = raw.decode('utf-8')
        except Exception:
            # Evidence is optional: without it, installation re-checks online.
            return None
        return evidence

    def verify_release_evidence(self, evidence, selected):
        """Authenticate a kept release offline: signatures, versions and expiry.

        The root chain comes from this cache's verified history, starting at
        the build-pinned root. Timestamp, snapshot and targets are verified by
        python-tuf exactly as at download time, including their expiry dates.
        No download is possible here. Returns (manifest, chosen components).
        """
        stage.require(type(evidence) is dict and set(evidence) == {
            'schema', 'catalog_name', 'catalog', 'timestamp', 'snapshot', 'targets'}
            and evidence['schema'] == EVIDENCE_SCHEMA
            and all(type(evidence[key]) is str for key in evidence), 'Invalid release evidence')
        name = self._catalog_name()
        stage.require(evidence['catalog_name'] == name, 'Release evidence belongs to another platform')
        with locked_cache(self.cache, wait_seconds=self.cache_wait_seconds):
            self._cache_size()
            updater = self._updater(fetcher=_NoNetwork())
            trusted = updater._trusted_set
            history = Path(updater._dir) / 'root_history'
            lower = trusted.root.version + 1
            for version in range(lower, lower + updater.config.max_root_rotations):
                path = history / f'{version}.root.json'
                if not path.is_file():
                    break
                trusted.update_root(stage._read_plain(path, updater.config.root_max_length))
            trusted.update_timestamp(evidence['timestamp'].encode('utf-8'))
            trusted.update_snapshot(evidence['snapshot'].encode('utf-8'))
            trusted.update_delegated_targets(evidence['targets'].encode('utf-8'), 'targets', 'root')
            raw_catalog = evidence['catalog'].encode('utf-8')
            self._signed_target(updater, name, MAX_CATALOG).verify_length_and_hashes(raw_catalog)
            catalog, manifest, _, chosen = self._parse_catalog(raw_catalog, selected)
            self._signed_target(updater, catalog['bundle_target'], MAX_TARGET)
            return manifest, chosen

    def _prepared_key(self, archive_sha256, selection):
        return digest(json.dumps([self.context_sha256, archive_sha256, selection]).encode())

    def _pin_current_preparation(self, updater, bundle, components):
        artifact = updater.get_targetinfo(bundle)
        archive_sha256 = artifact.hashes.get('sha256', '') if artifact is not None else ''
        if not stage.DIGEST.fullmatch(archive_sha256):
            return

        # Preserve the authenticated download and only the most recent
        # prepared selection for this bundle and installation context.
        self._pins.add(self.targets / (archive_sha256 + '-' + bundle))
        # Interrupted downloads of this release continue on the next attempt.
        self._pins.add(self.targets / ('.partial-' + archive_sha256))
        self._pins.update(self.targets.glob(f'.range-{archive_sha256}-*'))
        for component in components.values():
            for row in component['files']:
                self._pins.add(self.targets / ('.member-' + row['sha256']))
        prepared = []
        ordered = sorted(components)
        for count in range(1, len(ordered) + 1):
            for selection in combinations(ordered, count):
                key = self._prepared_key(archive_sha256, selection)
                receipt = self.cache / 'receipts' / (key + '.json')
                folder = self.cache / ('s-' + key[:20])
                if receipt.is_file() and folder.is_dir():
                    prepared.append((receipt.stat().st_mtime_ns, folder))
        if prepared:
            self._pins.add(max(prepared, key=lambda item: item[0])[1])

    def refresh(self, selected):
        with locked_cache(self.cache):
            self._pins.clear()
            self._cache_size()  # Validate paths without reclaiming the current target yet.
            updater = self._updater()
            catalog, manifest, components, chosen, target = self._catalog(updater, selected)
            # Also retire leftovers from old helper versions on the first
            # successful check. Keep this authenticated catalogue pinned, so
            # ordinary subsequent checks need not fetch an unchanged copy.
            self._cleanup_unused()
            artifact = updater.get_targetinfo(catalog['bundle_target'])
            sizes = getattr(artifact, 'custom', None)
            compressed = sizes.get('component_compressed_bytes') if type(sizes) is dict else None
            bundle_bytes = getattr(artifact, 'length', None)
            if not stage._integer(bundle_bytes, 1, MAX_TARGET):
                bundle_bytes = None
            if (bundle_bytes is None or type(compressed) is not dict
                    or set(compressed) != set(components)
                    or not all(stage._integer(size, 1, bundle_bytes) for size in compressed.values())
                    or sum(compressed.values()) > bundle_bytes):
                compressed = {}
            rows = []
            for component in chosen:
                record = components[component]
                row = {key: record[key] for key in ('id', 'version', 'abi', 'dependencies')}
                row['payload_bytes'] = sum(file['bytes'] for file in record['files'])
                if component in compressed:
                    row['compressed_bytes'] = compressed[component]
                rows.append(row)
            return dict(schema='PGN_AUTHENTICATED_COMPONENT_VIEW_V1',
                        publisher_authenticated=True, bootstrap_sha256=self.bootstrap_sha256,
                        catalog_sha256=target.hashes['sha256'],
                        network=manifest['network'], genesis=manifest['genesis_hash'],
                        sequence=manifest['sequence'], release_version=manifest['release_version'],
                        components=rows,
                        bundle_download_bytes=bundle_bytes,
                        bundle_target=catalog['bundle_target'], installation_performed=False,
                        warning=self.cache_cleanup_warning)

    def _notes_root(self):
        # A local copy of the trusted root set. Notes cannot update the cache's
        # anti-rollback state or take its writer lock during a network request.
        config = UPDATER_CONFIG
        trusted = TrustedMetadataSet(self.bootstrap, config.envelope_type)
        history = self.metadata / 'root_history'
        lower = trusted.root.version + 1
        for version in range(lower, lower + config.max_root_rotations):
            path = history / f'{version}.root.json'
            if not path.is_file():
                break
            trusted.update_root(stage._read_plain(path, config.root_max_length))
        return trusted

    @staticmethod
    def _notes_target(targets, name):
        target = targets.targets.get(name)
        stage.require(target is not None and type(target.length) is int
                      and 0 < target.length <= MAX_RELEASE_NOTES
                      and stage.DIGEST.fullmatch(target.hashes.get('sha256', '')),
                      'Release notes are absent or exceed their signed size limit')
        return target

    def _load_kept_notes(self, receipt, trusted, name):
        # Expired snapshots do not invalidate historical display. Still verify
        # the targets-role signature with the current cached trust root and the
        # exact release's target name, length and hashes on every read.
        kept = json.loads(stage._read_plain(receipt, 2 * UPDATER_CONFIG.targets_max_length))
        stage._keys(kept, 'targets notes')
        stage.require(all(type(value) is str for value in kept.values()), 'Invalid release notes evidence')
        targets = Metadata.from_bytes(base64.b64decode(kept['targets'], validate=True))
        stage.require(type(targets.signed) is Targets, 'Invalid release notes evidence')
        trusted.root.verify_delegate('targets', targets.signed_bytes, targets.signatures)
        target = self._notes_target(targets.signed, name)
        raw = base64.b64decode(kept['notes'], validate=True)
        target.verify_length_and_hashes(raw)
        return raw

    def _fetch_release_notes(self, trusted, name):
        config = UPDATER_CONFIG
        trusted.update_timestamp(stage._read_plain(self.metadata/'timestamp.json', config.timestamp_max_length))
        trusted.update_snapshot(stage._read_plain(self.metadata/'snapshot.json', config.snapshot_max_length))
        signed = stage._read_plain(self.metadata/'targets.json', config.targets_max_length)
        targets = trusted.update_delegated_targets(signed, 'targets', 'root')
        target = self._notes_target(targets, name)
        path = f'{target.hashes["sha256"]}.{name}' if trusted.root.consistent_snapshot else name
        with self.fetcher.download_file(self.target_url + path, target.length) as stream:
            target.verify_length_and_hashes(stream)
            stream.seek(0)
            raw = stream.read(target.length)
        return signed, raw

    def release_notes(self, version, sequence):
        name = release_notes_name(version, sequence)
        # Optional files live outside the update cache scanned by preparation.
        receipt = self.cache.parent / 'release-notes' / self.bootstrap_sha256 / name
        unavailable = (OSError, stage.StageError, ValueError, RecursionError, DownloadError, RepositoryError)
        result = dict(schema='PGN_RELEASE_NOTES_VIEW_V1', publisher_authenticated=False,
                      release_version=version, sequence=sequence, release_notes=[])
        try:
            trusted = self._notes_root()
        except unavailable:
            return result
        try:
            if receipt.is_file():
                raw = self._load_kept_notes(receipt, trusted, name)
                notes = parse_release_notes(raw, version)
                return dict(result, publisher_authenticated=True, release_notes=notes)
        except unavailable:
            pass
        try:
            signed, raw = self._fetch_release_notes(trusted, name)
            notes = parse_release_notes(raw, version)
        except unavailable:
            return result
        try:
            _keep_release_notes(receipt, signed, raw)
        except (OSError, stage.StageError):
            # A full or read-only cache must still allow the current display.
            pass
        return dict(result, publisher_authenticated=True, release_notes=notes)

    def prepare(self, selected):
        # Returned paths are cache entries. Installation must use prepared()
        # so reclamation cannot race its source-file reads.
        with self.prepared(selected) as receipt:
            return receipt

    @contextmanager
    def prepared(self, selected, *, discard_after=False):
        """Pin and lock staged code until its consumer finishes copying it."""
        with locked_cache(self.cache, wait_seconds=self.cache_wait_seconds):
            self._pins.clear()
            yield self._prepare_locked(selected)
            if discard_after:
                # A verified independent cohort now owns the required code.
                # Remove temporary copies promptly, not just under pressure.
                # Cleanup failure must never invalidate that prepared cohort.
                self._pins.clear()
                self._cleanup_unused()

    @contextmanager
    def authenticated_manifest(self,selected):
        with locked_cache(self.cache,wait_seconds=self.cache_wait_seconds):
            self._pins.clear()
            self._cache_size()
            updater=self._updater()
            catalog,manifest,_,chosen,_=self._catalog(updater,selected)
            self._signed_target(updater,catalog['bundle_target'],MAX_TARGET)
            yield manifest,chosen

    @contextmanager
    def selected_windows_components(self, selected):
        from horizon_update_ranges import GitHubRangeSource
        with locked_cache(self.cache,wait_seconds=self.cache_wait_seconds):
            self._pins.clear()
            self._cache_size()
            updater=self._updater()
            catalog,manifest,_,chosen,_=self._catalog(updater,selected)
            bundle=catalog["bundle_target"]
            artifact=self._signed_target(updater,bundle,MAX_TARGET)
            url=self.target_url+artifact.hashes["sha256"]+"."+bundle
            identity=digest(json.dumps(manifest,separators=(",",":"),sort_keys=True).encode())
            receipt=dict(publisher_authenticated=True,context_sha256=self.context_sha256,
                archive_sha256=artifact.hashes["sha256"],manifest_sha256=identity,selection=chosen)
            source=GitHubRangeSource(url,artifact.length)
            source.partial_path=lambda start,stop:self.targets/f'.range-{receipt["archive_sha256"]}-{start:x}-{stop:x}'
            yield receipt,manifest,source

    def release_prepared_downloads(self):
        with locked_cache(self.cache,wait_seconds=0):
            self._pins.clear()
            self._cleanup_unused()

    def _prepare_locked(self, selected):
        self._cache_size()
        updater = self._updater()
        catalog, manifest, components, chosen, target = self._catalog(updater, selected)
        bundle_name = catalog['bundle_target']
        artifact = self._signed_target(updater, bundle_name, MAX_TARGET)
        selection = sorted(set(selected))
        key = self._prepared_key(artifact.hashes['sha256'], selection)
        stage_cache = self.cache / ('s-'+key[:20])
        self._pins.add(stage_cache)
        receipt_file = self.cache / 'receipts' / (key + '.json')
        stage._plain_chain(receipt_file)
        if receipt_file.exists():
            old = stage._json(stage._read_plain(receipt_file, MAX_CATALOG))
            folder = stage._plain_chain(old['stage'])
            stage.require(folder.parent == stage_cache, 'Retained stage escaped its namespace')
            plan = stage.verify_stage(folder, old['manifest_sha256'], self.context, self.context_sha256)
            # Current signed metadata still names this exact archive. The
            # stage's inventory and catalogue are rechecked independently.
            stage.require(plan['archive_sha256'] == artifact.hashes['sha256']
                          and plan['requested'] == selection, 'Retained stage binding changed')
        else:
            staged_bytes = sum(f['bytes'] for c in chosen for f in components[c]['files'])
            # A crash may leave a complete extraction without its receipt.
            # Rebuild that disposable extraction under the cache lock; do
            # not mistake an orphan directory for a prepared installation.
            if stage_cache.exists():
                self._discard_stage(stage_cache,interrupted_init=True)
            self._quota(staged_bytes + 2 * MAX_CATALOG)
            archive, _ = self._download(updater, bundle_name, MAX_TARGET, staged_bytes=staged_bytes)
            if not stage_cache.exists():
                stage_cache.parent.mkdir(parents=True, exist_ok=True)
                stage.init_cache(stage_cache, self.context)
            folder, plan = stage.stage_bundle(archive, artifact.hashes['sha256'],
                                             self.context, self.context_sha256,
                                             stage_cache, selection,progress=progress.report,
                                             verified_catalog=manifest if self.context['platform']=='windows-x86_64' else None)
        raw = stage._read_plain(folder / 'component-bundle.json', MAX_CATALOG)
        stage.require(stage._json(raw) == manifest,
                      'Signed catalogue and downloaded bundle describe different components')
        receipt = dict(schema='PGN_AUTHENTICATED_STAGE_RECEIPT_V1',
                    publisher_authenticated=True, bootstrap_sha256=self.bootstrap_sha256,
                    catalog_sha256=target.hashes['sha256'],
                    archive_sha256=artifact.hashes['sha256'],
                    manifest_sha256=plan['manifest_sha256'], context_sha256=self.context_sha256,
                    stage=str(folder), selection=plan['selected_with_dependencies'],
                    installation_performed=False, process_control_performed=False)
        receipt_file.parent.mkdir(parents=True, exist_ok=True)
        temporary = receipt_file.with_suffix('.pending')
        with temporary.open('wb') as stream:
            stream.write((json.dumps(receipt, sort_keys=True) + '\n').encode())
            stream.flush()
            os.fsync(stream.fileno())
        os.replace(temporary, receipt_file)
        self._quota()
        return receipt
