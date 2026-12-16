"""Offline updates from inert program files. TUF verifies all metadata and downloads."""
from contextlib import contextmanager
from copy import deepcopy
import io
import json
from pathlib import Path
import sys
import unittest
from unittest.mock import patch
import zipfile

ROOT = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(ROOT / "tools"), str(ROOT / "src/update")]
import test_authenticated_updates as signed
import horizon_update_cli as cli
import horizon_component_install as installer
from build_component_bundle import PRIMARY, COMPONENT_PREFIX
from horizon_update_client import digest
from tuf.api.metadata import Metadata, MetaFile, TargetFile
from tuf.ngclient._internal import proxy

HELPER = "UpdateRuntime/horizon-updater.exe"
DESCRIPTOR = "UpdateRuntime/deployment.json"


def entry(path, data):
    return dict(path=path, bytes=len(data), sha256=digest(data))


def ui_files(header, tag, *, mismatch=False):
    helper = header + tag
    descriptor = dict(schema="PGN_UPDATE_DEPLOYMENT_V1", network="testnet",
                      helper=HELPER, sha256=digest(header + b"old" if mismatch else helper))
    return {PRIMARY["ui"]: header + tag, HELPER: helper, DESCRIPTOR: json.dumps(descriptor).encode()}


class UpdatePath(unittest.TestCase):
    def setUp(self):
        # The repository's TUF fixture uses disposable in-memory signing material.
        self.f = f = signed.UpdateTests()
        f.setUp()
        self.addCleanup(f.tearDown)
        self.old = f.root / "old"
        self.store = f.root / "store"
        self.profile = f.root / "profile"
        self.profile.mkdir()
        (self.profile / "selection.ini").write_bytes(b"cpu=on")
        self.ctx = deepcopy(f.context)
        self.ctx["protected_roots"] = [str(self.old), str(self.profile)]
        rows = []
        for name in ("ui", "core", "gpu", "cpu"):
            files = ui_files(f.pe, b"old") if name == "ui" else {PRIMARY[name]: f.pe}
            listed = []
            for rel, content in files.items():
                target = self.old / rel
                target.parent.mkdir(parents=True, exist_ok=True)
                target.write_bytes(content)
                listed.append(entry(rel.removeprefix(COMPONENT_PREFIX[name]), content))
            rows.append(dict(id=name, version="1.0.0", files=listed))
            self.ctx["installed"].append(dict(id=name, version="1.0.0", abi="qa.1"))
        image = dict(schema="PGN_COMPONENT_MANIFEST_V1", network="testnet", release_version="1.0.0",
                     published=True, components=rows)
        (self.old / "components.json").write_text(json.dumps(image))
        self.old_digest = installer.inventory(self.old)[2]
        self.repositories = {"testnet": dict(root=f.bootstrap.decode(), root_sha256=digest(f.bootstrap),
                                 genesis_hash=self.ctx["genesis_hash"], compatibility_set="qa.cohort",
                                 metadata_url=f.base, targets_url=f.target)}
        self.release()
        self.events = []

    def release(self, sequence=2, *, ui=False, mismatch=False):
        f = self.f
        self.kind = "ui" if ui else "cpu"
        files = ui_files(f.pe, b"new", mismatch=mismatch) if ui else {PRIMARY["cpu"]: f.pe+b"next"}
        prefix = "payload/" + self.kind + "/"
        version = f"{sequence}.0.0"
        f.manifest.update(sequence=sequence, release_version=version)
        f.manifest["components"] = [dict(id=self.kind, version=version, abi="qa.1", dependencies=[],
            primary=prefix+PRIMARY[self.kind], files=[entry(prefix+p, raw) for p, raw in files.items()])]
        f.publish(version=sequence)
        # Seal an actual multiple-file UI ZIP (the stock fixture emits one member).
        stream = io.BytesIO()
        with zipfile.ZipFile(stream, "w") as archive:
            archive.writestr("component-bundle.json", json.dumps(f.manifest))
            for path, data in files.items():
                archive.writestr(prefix+path, data)
        repo = f.transport.files
        repo[f.target+"components.zip"] = data = stream.getvalue()
        targets = Metadata.from_bytes(repo[f.base+"targets.json"])
        targets.signed.targets["components.zip"] = TargetFile.from_data("components.zip", data, ["sha256"])
        repo[f.base+"targets.json"] = data = f.raw(targets, "targets")
        snapshot = Metadata.from_bytes(repo[f.base+"snapshot.json"])
        snapshot.signed.meta["targets.json"] = MetaFile.from_data(sequence, data, ["sha256"])
        repo[f.base+"snapshot.json"] = data = f.raw(snapshot, "snapshot")
        timestamp = Metadata.from_bytes(repo[f.base+"timestamp.json"])
        timestamp.signed.snapshot_meta = MetaFile.from_data(sequence, data, ["sha256"])
        repo[f.base+"timestamp.json"] = f.raw(timestamp, "timestamp")

    def request(self, action):
        value = dict(schema="PGN_UPDATE_REQUEST_V1", action=action, selected=[self.kind],
                     context=self.ctx, cache=str(self.f.root / "cache"))
        if action in ("install", "prepare_install"):
            value.update(base_cohort=str(self.old), installation_store=str(self.store))
        if action == "install":
            value.update(activation=dict(profile=str(self.profile)))
        return value

    def unchanged(self):
        self.assertEqual(installer.inventory(self.old)[2], self.old_digest)
        self.assertEqual((self.profile / "selection.ini").read_bytes(), b"cpu=on")
        if (self.store / "current.json").exists():
            pointer = json.loads((self.store / "current.json").read_bytes())
            self.assertEqual(Path(pointer["cohort"]), self.old)
            self.assertEqual(pointer["inventory_sha256"], self.old_digest)

    @contextmanager
    def inert_processes(self):
        import horizon_runtime_preflight as runtime
        test = self

        class Lifecycle:
            def __init__(self, store, old, activation):
                test.assertEqual(old, test.old)
                test.assertEqual(activation["profile"], str(test.profile))
                test.events.append("open")

            def drain(self):
                test.events.append("drain")
                return True

            def start_and_verify(self, path, *, expected_inventory_sha256):
                test.assertEqual(installer.inventory(path)[2], expected_inventory_sha256)
                test.assertEqual((test.profile / "selection.ini").read_bytes(), b"cpu=on")
                test.events.append("restart")
                return True

            def close(self):
                test.events.append("close")

            def restore_previous(self, *args):
                test.fail("unexpected rollback")

        def loader(command, **kwargs):
            test.events.append(command[1])
            return runtime.subprocess.CompletedProcess(command, 0)

        from types import SimpleNamespace
        module = SimpleNamespace(WindowsCohortLifecycle=Lifecycle)
        with patch.dict(sys.modules, {"horizon_windows_install": module}), \
             patch.object(runtime.subprocess, "run", loader):
            yield

    def call(self, action, *, fetch=True, helper=cli):
        return helper.run(self.request(action), repositories=self.repositories,
                          fetcher=self.f.transport if fetch else None)

    @contextmanager
    def wire(self, connect):
        from urllib3 import PoolManager
        from urllib3.response import HTTPResponse
        from urllib.parse import urlsplit
        pool = PoolManager()
        repo = self.f.transport.files
        requests = []

        def send(method, url, **kwargs):
            self.assertEqual(method, "GET")
            self.assertEqual((urlsplit(url).scheme, urlsplit(url).hostname), ("https", "updates.invalid"))
            requests.append(url)
            connect(pool, url, kwargs["timeout"].connect_timeout)
            return HTTPResponse(body=io.BytesIO(repo.get(url, b"")), preload_content=False,
                                status=200 if url in repo else 404)

        with patch.object(proxy, "getproxies", return_value={}), \
             patch.object(proxy.ProxyEnvironment, "get_pool_manager", return_value=pool), \
             patch.object(pool, "request", send):
            yield requests
