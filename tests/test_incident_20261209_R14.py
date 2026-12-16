"""R14. Cross two real RCC collections at the UI staging and Qt loading boundaries."""
from pathlib import Path
import os
import shutil
from xml.etree import ElementTree
import subprocess
import tempfile
import unittest

import incident_native
from incident_qt_package_probe import compile_probe, check_resources
import test_component_staging as staging


AUDIT = 'audit-animation.rcc'
LENS = 'number-lens.rcc'
SCENE = 'audit_network_scene.mjs'
CONTROLLER = 'audit_network_controller.js'


def samples(letter):
    audit = incident_native.ROOT/'assets/audit3d'
    files = {key: (audit/key).read_bytes() + b'\n// revision ' + letter + b'\n'
             for key in (SCENE, CONTROLLER)}
    files['network-animation.html'] = (audit/'network-animation.html').read_bytes()
    return {AUDIT: files, LENS: {'number-lens.html': b'<!doctype html><title>' + letter + b'</title>'}}


def build_pair(root, env):
    """Run the release's two Windows RCC rules twice on an inert C++ target."""
    env = env.copy()
    if os.name == 'nt' and not all(shutil.which(x,path=env["PATH"]) for x in ("cmake","ninja")):
        # A normal Visual Studio Build Tools install omits both tools from PATH.
        for key in ("ProgramFiles(x86)", "ProgramFiles"):
            if not os.environ.get(key):
                continue
            vs = Path(os.environ[key]) / "Microsoft Visual Studio"
            for kit in sorted(vs.glob("*/*/Common7/IDE/CommonExtensions/Microsoft/CMake"),reverse=True):
                dirs = (kit/"CMake/bin",kit/"Ninja")
                if (dirs[0]/"cmake.exe").is_file() and (dirs[1]/"ninja.exe").is_file():
                    env["PATH"] += os.pathsep + os.pathsep.join(map(str,dirs))
                    break
    source = incident_native.ROOT
    cmake = (source/"CMakeLists.txt").read_text(encoding="utf-8-sig")
    start = cmake.index("if((WIN32 OR TARGET Qt6::WebEngineWidgets)")
    end = cmake.index("target_include_directories(PGN-Horizon PRIVATE", start)
    recipe = cmake[start:end]
    prefix = incident_native.qt_prefix()
    rcc = next((p for p in (prefix/"share/qt6/bin/rcc.exe", prefix/"lib/qt6/libexec/rcc",
                            prefix/"libexec/rcc") if p.is_file()), shutil.which("rcc", path=env["PATH"]))
    if not rcc:
        raise RuntimeError("Qt resource compiler required")
    project = """cmake_minimum_required(VERSION 3.21)
project(RccStaging LANGUAGES CXX)
add_executable(Qt6::rcc IMPORTED)
set_property(TARGET Qt6::rcc PROPERTY IMPORTED_LOCATION "RCC_LOCATION")
add_executable(PGN-Horizon empty.cpp)
set_target_properties(PGN-Horizon PROPERTIES OUTPUT_NAME "inert-rcc-target")
set(WIN32 TRUE)
""".replace("RCC_LOCATION", Path(rcc).as_posix())
    (root/"CMakeLists.txt").write_text(project + recipe, encoding="utf-8")
    (root/"empty.cpp").write_text("int main(){return 0;}\n")
    loader = root/"third_party/webview2/x64/WebView2Loader.dll"
    loader.parent.mkdir(parents=True)
    loader.write_bytes(b"fixture for copy only")
    assets = root/"assets"
    assets.mkdir()
    files = {}
    for name in (AUDIT, LENS):
        qrc = Path(name).with_suffix(".qrc")
        shutil.copyfile(source/"assets"/qrc, assets/qrc)
        files[name] = {node.attrib["alias"]: assets/node.text
                       for node in ElementTree.parse(assets/qrc).iter("file")}

    def write(version):
        subset = samples(version)
        for name, entries in files.items():
            for alias, path in entries.items():
                path.parent.mkdir(exist_ok=True, parents=True)
                body = subset[name].get(alias, b"unchanged fixture data")
                if not path.exists() or path.read_bytes() != body:
                    path.write_bytes(body)

    executable=shutil.which("cmake",path=env["PATH"])
    if not executable:
        raise RuntimeError("CMake required for the resource staging check")

    def invoke(*args):
        p = subprocess.run([executable, *args], env=env, cwd=root, capture_output=True, timeout=90)
        if p.returncode:
            raise RuntimeError((p.stdout+p.stderr)[-2300:].decode(errors="replace"))

    def deployed():
        invoke("--build", "build", "--parallel", "1")
        result = {}
        for name in (AUDIT, LENS):
            raw = (root/"build"/"assets"/name).read_bytes()
            if raw != (root/"build"/"audit-artifacts"/name).read_bytes():
                raise AssertionError(f"Stale deployed asset {name}")
            result[name] = raw
        return result

    write(b"A")
    invoke("-S", ".", "-B", "build", "-G", "Ninja")
    first = deployed()
    write(b"B")
    return first, deployed()


class R14(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        tmp = tempfile.TemporaryDirectory()
        cls.addClassCleanup(tmp.cleanup)
        home = Path(tmp.name)
        cls.probe, cls.env = compile_probe(home)
        cls.first, cls.second = build_pair(home, cls.env)
        cls.expected = samples(b'B')


    def setUp(self):
        f = self.case = staging.ComponentStageTests()
        f.setUp()
        self.addCleanup(f.tearDown)
        f.add_component('ui')

    def make_ui(self, files):
        f = self.case
        component = f.manifest['components'][-1]
        component['files'] = component['files'][:1]
        for name, raw in files.items():
            path = 'payload/ui/assets/' + name
            f.payloads[path] = raw
            component['files'].append(dict(path=path, bytes=len(raw), sha256=staging.stage.sha(raw)))
        f.make_zip()

    def prepare(self):
        f = self.case
        folder, plan = f.prepare(('ui',))
        self.assertEqual(staging.stage.verify_stage(folder, plan['manifest_sha256'],
                                                    f.context, f.context_hash), plan)
        return folder/'payload/ui/assets'

    def test_crossed_rcc_rejected_and_retry_loads_the_new_scene_and_controller(self):
        f = self.case
        self.make_ui(self.first)
        first = self.prepare()
        check_resources(self.probe, self.env, first, samples(b'A'))
        f.manifest['sequence'] += 1
        f.manifest['components'][-1]['version'] = '1.0.1'
        self.make_ui(self.second)
        pristine = sorted(f.cache.iterdir())
        for name in (AUDIT, LENS):
            with self.subTest(old=name):
                self.assertEqual(len(self.first[name]), len(self.second[name]))
                self.assertNotEqual(self.first[name], self.second[name])
                key = 'payload/ui/assets/' + name
                f.payloads[key] = self.first[name]
                f.make_zip()
                with self.assertRaisesRegex(staging.stage.StageError, 'Payload SHA256 mismatch'):
                    f.prepare(('ui',))
                self.assertEqual(sorted(f.cache.iterdir()), pristine)
                f.payloads[key] = self.second[name]
        f.make_zip()
        second = self.prepare()
        check_resources(self.probe, self.env, second, self.expected)
        check_resources(self.probe, self.env, first, samples(b'A'))

    def test_recomputed_manifest_requires_independent_source_check(self):
        # If packaging itself took stale inputs, staging necessarily accepts their new hashes.
        self.make_ui(self.first)
        assets = self.prepare()
        for name, key in ((AUDIT, SCENE), (AUDIT, CONTROLLER), (LENS, "number-lens.html")):
            with self.subTest(alias=key), self.assertRaisesRegex(ValueError, key):
                check_resources(self.probe, self.env, assets, {name: {key: self.expected[name][key]}})

    def test_build_rejects_reinventoried_stale_rcc_before_delivery(self):
        import json
        import sys
        sys.path.insert(0, str(incident_native.ROOT/"tools"))
        self.addCleanup(sys.path.pop, 0)
        import build_component_bundle as builder
        import check_ui_provenance as provenance
        from stage_component_bundle import StageError, sha

        root = self.case.root
        version, commit = "1.0.75", "a"*40
        windows = staging.pe()
        linux = bytearray(256)
        linux[:6], linux[18:20] = b"\x7fELF\x02\x01", b"\x3e\x00"
        genesis = self.case.context["genesis_hash"]
        log, receipt = root/"windows.log", root/"ubuntu.json"
        # Save trusted build bytes before re-assembling the candidate inventory.
        hashes = "".join(f"{sha(raw)} *assets/{name}\n" for name, raw in self.second.items())
        log.write_text(f"source {commit}\nPGN_GOLD_TESTNET_GENESIS:STRING={genesis}\n"
                       f"{sha(windows)} *PGN-Horizon.exe\n{hashes}CONSTRUCTION ET TESTS REUSSIS : {commit[:7]}\n")
        receipt.write_text(json.dumps(dict(commit=commit, genese=genesis, fichiers={
            "PGN-Horizon": dict(octets=len(linux), sha256=sha(linux)),
            "assets/"+AUDIT: dict(octets=len(self.second[AUDIT]), sha256=sha(self.second[AUDIT]))})))
        release = provenance.UiRelease(commit, version, log, receipt)

        def package(platform, assets):
            folder = root/platform
            (folder/"assets").mkdir(parents=True, exist_ok=True)
            data = {builder.primary_programs(platform)["ui"]: windows if platform == provenance.WINDOWS else linux}
            data.update({"assets/"+name: raw for name, raw in assets.items()})
            files = []
            for name, raw in data.items():
                (folder/name).write_bytes(raw)
                files.append(dict(path=name, bytes=len(raw), sha256=sha(raw)))
            inventory = dict(schema="PGN_COMPONENT_MANIFEST_V1", network="testnet", platform=platform,
                             components=[dict(id="ui", version=version, files=files)])
            (folder/"components.json").write_text(json.dumps(inventory))
            context = root/"context-ui.json"
            context.write_text(json.dumps(dict(self.case.context, platform=platform)))
            return builder.build_in_memory(folder, context, 136, version, "qa.abi", ui_release=release)

        zips = {}
        for platform, resources in ((provenance.WINDOWS, (AUDIT, LENS)), (provenance.LINUX, (AUDIT,))):
            fresh = {key: self.second[key] for key in resources}
            for old in [*[(key,) for key in resources], *([resources] if len(resources)>1 else [])]:
                with self.subTest(platform=platform, stale=old):
                    mixed = {name: self.first[name] if name in old else raw for name, raw in fresh.items()}
                    with self.assertRaisesRegex(StageError, "RCC"):
                        package(platform, mixed)
            with self.subTest(platform=platform, current=True):
                blob, _ = package(platform, fresh)
                self.assertTrue(blob)
                zips[platform] = root/(platform+".zip")
                zips[platform].write_bytes(blob)
        windows_zip, linux_zip = zips[provenance.WINDOWS], zips[provenance.LINUX]
        self.assertEqual(provenance.check_pair(windows_zip, linux_zip, release)["ui_source_commit"], commit)
        windows_record = log.read_text()
        log.write_text(windows_record.replace(hashes, ""))
        with self.assertRaisesRegex(StageError, "RCC"):
            provenance.check_pair(windows_zip, linux_zip, release)
        log.write_text(windows_record)

        # The independent check must inspect the compressed member too.
        from zipfile import ZipFile
        changed = root/"other.zip"
        with ZipFile(windows_zip) as src, ZipFile(changed, "w") as out:
            for name in src.namelist():
                body = self.first[LENS] if name.endswith("/"+LENS) else src.read(name)
                out.writestr(name, body)
        with self.assertRaisesRegex(StageError, "RCC bytes"):
            provenance.check_pair(changed, linux_zip, release)
