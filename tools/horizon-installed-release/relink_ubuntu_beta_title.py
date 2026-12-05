
"""Relink the Beta 53 Ubuntu title using its existing package entry point."""
import json
import os
from pathlib import Path
import shutil
import subprocess
import tempfile

from relink_ubuntu_light_identity import GENESIS, display
from wallet_identity_restart_delta import patch_wallet_header

HERE = Path(__file__).resolve().parent
ranking = HERE / "ranking-release"
release = ranking / "ubuntu"
aligned = HERE / "horizon-installed-release-windows/platform-aligned"
canonical = HERE.parent / "public-epoch-20261204/social-display-69/canonical-names/src"
patch = HERE / "horizon-installed-release.patch"

with tempfile.TemporaryDirectory(prefix="pgn-beta-title-",dir="/mnt/wsl") as tmp:
    scratch = Path(tmp)
    display.genesis = GENESIS
    os.environ["TMPDIR"] = tmp
    legacy, _ = display.display_main_sources(scratch)
    overlay = scratch / "title"
    for folder in ("app", "ui", "update"):
        (overlay / folder).mkdir(parents=True, exist_ok=True)
    source = canonical / "app/main.cpp"
    title = overlay / "app/main.cpp"
    original = source.read_text()
    old = ' if(goldOnlyTestnet)window.setWindowTitle(QStringLiteral("PGN Horizon · GOLD TESTNET"));'
    new = "\n".join(line[1:] for line in patch.read_text().splitlines() if line.startswith("+") and not line.startswith("+++"))
    title.write_text(display.unique(original, old, new))
    wallet = display.support / "src/app/horizon_light_wallet.h"
    (overlay / "app/horizon_light_wallet.h").write_text(patch_wallet_header(wallet.read_text()))
    header = aligned / "frozen-windows-header/ui/component_versions_dialog.h"
    shutil.copyfile(header, overlay / "ui" / header.name)
    catalogue = aligned / "src/update/component_catalog.h"
    shutil.copyfile(catalogue, overlay / "update" / catalogue.name)
    headers = (overlay, ranking/"src", canonical, legacy, display.display.with_name("ticket-timer"), *display.includes)
    main = display.build_unit("PGN-Horizon","app/main.cpp",title,scratch/"main.cpp.o",headers,public_main=True)
    versions = display.build_unit("pgn-wallet-view","ui/component_versions_dialog.cpp",
                                  aligned/"src/ui/component_versions_dialog.cpp",
                                  scratch/"component_versions_dialog.o",headers)
    direct = release/"reference_direct_objects"
    order=("audit_animation_view.o","ticket-progress.o","core_runtime.cpp.o","wallet_core_view.cpp.o","mining_results_view.o")
    libs={x.name:x for x in (release/"reference_libraries").glob("*.a")}
    libs["libpgn-social-view.a"]=release/"libpgn-social-view.a"
    candidate=scratch/"PGN-Horizon"
    display.ranking.link(candidate,main,[versions,*[direct/name for name in order]],libs)
    assert json.loads(subprocess.check_output([candidate,"--build-network"],timeout=20))["gold_testnet_genesis"]==GENESIS
    output=HERE/"horizon-installed-release-ubuntu"
    output.mkdir(exist_ok=True)
    shutil.copyfile(candidate,output/"PGN-Horizon")
    proof=dict(genesis=GENESIS,ui_sha256=display.sha(candidate),base_ui_sha256=display.sha(release/"PGN-Horizon"))
    (output/"ubuntu-title-candidate.json").write_text(json.dumps(proof)+"\n")
    print(json.dumps(proof),flush=True)

