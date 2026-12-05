"""Prepare the Core audit payment reader on the authenticated Beta 55 bundles."""

from concurrent.futures import ThreadPoolExecutor
import argparse
import json
from pathlib import Path

import stage_verified_names_release as stage


stage.BASE = stage.NAS / "unsigned-seq74-installed-version"
stage.OUTPUT = stage.NAS / "unsigned-seq75-audit-payments"
stage.SEQUENCE = 75
stage.RELEASE = "56"
stage.COMPONENT_VERSIONS.update(core="1.0.12", gpu="1.0.30", ui="1.0.35")


def assemble(windows, targets, qualification):
    platform = "windows" if windows else "ubuntu"
    receipt = json.loads((qualification / f"{platform}-native-recurring-replay.json").read_bytes())
    assert receipt["historical_certificate_match_byte_for_byte"] and receipt["restart_verified"]
    name = "pgn-core.exe" if windows else "pgn-core"
    candidate = qualification / ("windows-relink" if windows else "ubuntu-candidate") / name
    return stage.assemble(windows, targets, {
        "payload/core/Core/" + name: (candidate, receipt["binary_sha256"]),
    })


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("qualification", type=Path)
    parser.add_argument("--platform", choices=("windows", "ubuntu"))
    parser.add_argument("--sign-prepared", action="store_true")
    args = parser.parse_args()
    root_bytes, signing_root, previous = stage.load_base()
    stage.OUTPUT.mkdir(exist_ok=True)
    if args.sign_prepared:
        stage.sign(root_bytes, signing_root, stage.prepared_targets())
        return
    if args.platform:
        assemble(args.platform == "windows", previous, args.qualification)
        return
    with ThreadPoolExecutor(max_workers=2) as pool:
        list(pool.map(lambda platform: assemble(platform, previous, args.qualification), (True, False)))


if __name__ == "__main__":
    main()
