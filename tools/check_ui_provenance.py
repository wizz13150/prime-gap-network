"""Offline pre-signing check for a Horizon Windows/Ubuntu UI release.

The publisher supplies the intended full Git commit and UI version separately
from the two original build records. The Windows build log and Ubuntu recu.json
are trusted inputs kept outside the packages. Matching the recorded binaries
does not qualify application behavior or authenticate the build machines.
"""
import argparse
from dataclasses import dataclass
import hashlib
import json
from pathlib import Path
import re
import zipfile

import stage_component_bundle as stage

WINDOWS = "windows-x86_64"
LINUX = "linux-x86_64"
AUDIT_RCC = "assets/audit-animation.rcc"
LENS_RCC = "assets/number-lens.rcc"
PROGRAM = {WINDOWS: "payload/ui/PGN-Horizon.exe", LINUX: "payload/ui/PGN-Horizon"}


@dataclass(frozen=True)
class UiRelease:
    commit: str
    version: str
    windows_log: Path
    linux_receipt: Path


def require(condition, reason):
    stage.require(condition, "UI provenance: " + reason)


def _windows_record(path):
    # The build script prints the full checkout before compiling and the
    # successful revision after all tests. Reject merged / incomplete logs.
    raw = stage._read_plain(path, stage.MAX_MANIFEST)
    text = raw.decode("utf-8-sig", errors="replace").replace("\r\n", "\n")

    def field(pattern, name):
        values = re.findall("^" + pattern + "$", text, re.MULTILINE)
        require(len(values) == 1, "expected one Windows " + name)
        return values[0]

    commit = field(r"source (\S+)", "checkout")
    genesis = field(r"PGN_GOLD_TESTNET_GENESIS:\w+=([a-f0-9]{64})", "network")
    fingerprint = field(r"([a-f0-9]{64}) [* ](?:[^\r\n]*[/\\])?PGN-Horizon\.exe", "image digest")
    success = field(r"CONSTRUCTION ET TESTS REUSSIS : ([a-f0-9]{7,64})(?: .*)?", "success marker")
    require(commit.startswith(success), "Windows checkout and completed build differ")
    resources = {}
    for name in (AUDIT_RCC, LENS_RCC):
        pattern = r"^([a-f0-9]{64}) [* ](?:[^\r\n]*[/\\])?assets[/\\]" + re.escape(Path(name).name) + "$"
        matches = re.findall(pattern, text, re.MULTILINE)
        require(len(matches) <= 1, "duplicate Windows RCC digest for " + name)
        if matches:
            resources[name] = (matches[0], None)
    return commit, genesis, fingerprint, resources


def _pins(release, genesis):
    require(type(release) is UiRelease, "missing independent Windows and Ubuntu build records")
    require(type(release.commit) is str and re.fullmatch(r"[a-f0-9]{40}(?:[a-f0-9]{24})?", release.commit),
            "expected the full release source commit")
    stage._version(release.version)
    commit, network, windows_digest, windows_rcc = _windows_record(release.windows_log)
    ubuntu = stage._json(stage._read_plain(release.linux_receipt, stage.MAX_MANIFEST))
    require(isinstance(ubuntu, dict) and isinstance(ubuntu.get("fichiers"), dict),
            "missing Ubuntu build files")
    require(commit == release.commit == ubuntu.get("commit"),
            "Windows and Ubuntu must both match commit " + release.commit)
    require(network == genesis == ubuntu.get("genese"), "build network differs")
    image = ubuntu["fichiers"].get("PGN-Horizon")
    require(isinstance(image, dict) and stage._integer(image.get("octets"), 1, stage.MAX_FILE)
            and type(image.get("sha256")) is str and stage.DIGEST.fullmatch(image["sha256"]),
            "invalid Ubuntu UI file record")
    linux_rcc = {}
    if AUDIT_RCC in ubuntu["fichiers"]:
        item = ubuntu["fichiers"][AUDIT_RCC]
        require(isinstance(item, dict) and stage._integer(item.get("octets"), 1, stage.MAX_FILE)
                and isinstance(item.get("sha256"), str) and stage.DIGEST.fullmatch(item["sha256"]),
                "invalid Ubuntu RCC file record")
        linux_rcc[AUDIT_RCC] = (item["sha256"], item["octets"])
    return {WINDOWS: (windows_digest, None, windows_rcc), LINUX: (image["sha256"], image["octets"], linux_rcc)}


def _check_rcc(archive, ui, platform, pins):
    # A partial repack may regenerate the inventory around stale resources.
    # Their expected bytes must come from the same build records as the UI.
    prefix = "payload/ui/"
    def resource(path):
        return path.startswith(prefix + "assets/") and path.lower().endswith(".rcc")
    names = [name for name in archive.namelist() if resource(name)]
    files = [row for row in ui["files"] if resource(row["path"])]
    if not (pins or names or files):
        return
    required = {AUDIT_RCC, LENS_RCC} if platform == WINDOWS else {AUDIT_RCC}
    require(set(pins) == required, "missing independent RCC build records")
    expected = sorted(prefix + key for key in pins)
    require(sorted(names) == sorted(row["path"] for row in files) == expected, "RCC inventory differs")
    for row in files:
        name = row["path"]
        digest, size = pins[name.removeprefix(prefix)]
        require(row["sha256"] == digest and 0 < archive.getinfo(name).file_size == row["bytes"] <= stage.MAX_FILE
                and (size is None or size == row["bytes"]), "RCC inventory differs from build: " + name)
        with archive.open(name) as stream:
            require(hashlib.file_digest(stream, "sha256").hexdigest() == digest,
                    "RCC bytes differ from build: " + name)


def check_ui(archive, manifest, release):
    """Match the exact compressed member to build evidence, independently of its label."""
    return _check_ui(archive, manifest, release, None)


def _check_ui(archive, manifest, release, records):
    rows = [part for part in manifest["components"] if part["id"] == "ui"]
    names = [name for name in archive.namelist() if name in PROGRAM.values()]
    if not rows and not names:
        return None
    platform = manifest["platform"]
    require(platform in PROGRAM and len(rows) == 1 and names == [PROGRAM[platform]],
            "missing, duplicate or wrong-platform UI")
    if records is None:
        records = _pins(release, manifest["genesis_hash"])
    digest, size, resources = records[platform]
    ui = rows[0]
    require(ui.get("primary") == names[0] and ui.get("version") == release.version,
            "primary or version differs from the intended UI")
    _check_rcc(archive, ui, platform, resources)
    return _check_image(archive, ui, digest, size)


def _check_image(archive, ui, digest, size):
    records = [row for row in ui["files"] if row["path"] == ui["primary"]]
    info = archive.getinfo(ui["primary"])
    require(len(records) == 1 and records[0]["sha256"] == digest
            and 0 < info.file_size == records[0]["bytes"] <= stage.MAX_FILE
            and (size is None or size == info.file_size), "UI inventory differs from the build")
    with archive.open(info) as stream:
        require(hashlib.file_digest(stream, "sha256").hexdigest() == digest,
                "UI payload fingerprint differs from the build")
    return digest


def check_pair(windows, linux, release):
    """Validate both final component ZIPs without extracting files or launching code."""
    identity = None
    images = {}
    for platform, path in ((WINDOWS, windows), (LINUX, linux)):
        path = stage._plain_chain(path)
        require(path.is_file() and path.stat().st_size <= stage.MAX_ARCHIVE, "expected a bounded bundle")
        with path.open("rb") as stream:
            stage._zip_preflight(stream)
            with zipfile.ZipFile(stream) as archive:
                index = stage._zip_index(archive)
                manifest = stage._json(archive.read(index["component-bundle.json"]))
                require(manifest.get("schema") == "PGN_COMPONENT_STAGE_BUNDLE_V1"
                        and manifest.get("platform") == platform, "component bundle platform differs")
                labels = {key: manifest[key] for key in
                          ("network", "genesis_hash", "release_version", "sequence", "compatibility_set")}
                # Read one set of records for the whole release, even if a
                # subsequent build replaces a log between the two archives.
                if identity is None:
                    identity = labels
                    records = _pins(release, labels["genesis_hash"])
                else:
                    require(identity == labels, "different releases across platforms")
                images[platform] = _check_ui(archive, manifest, release, records)
                require(images[platform] is not None, "expected a UI in each archive")
    return dict(identity, ui_version=release.version, ui_source_commit=release.commit,
                ui_sha256=images, scope="Build provenance only. No UI was launched.")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--windows-zip", type=Path, required=True)
    parser.add_argument("--linux-zip", type=Path, required=True)
    parser.add_argument("--windows-log", type=Path, required=True)
    parser.add_argument("--linux-receipt", type=Path, required=True)
    parser.add_argument("--source-commit", required=True)
    parser.add_argument("--ui-version", required=True)
    args = parser.parse_args()
    release = UiRelease(args.source_commit, args.ui_version, args.windows_log, args.linux_receipt)
    try:
        result = check_pair(args.windows_zip, args.linux_zip, release)
    except (OSError, KeyError, TypeError, ValueError, zipfile.BadZipFile) as error:
        parser.exit(1, str(error) + "\n")
    print(json.dumps(result, sort_keys=True))


if __name__ == "__main__":
    main()
