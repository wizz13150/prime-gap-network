
"""Build Beta 55 with the verified installed-release title on both platforms."""
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
import sys
import stage_verified_names_release as stage

HERE = Path(__file__).resolve().parent
stage.BASE = stage.NAS / "unsigned-seq73-rosette-repair"
stage.OUTPUT = stage.NAS / "unsigned-seq74-installed-version"
stage.SEQUENCE = 74
stage.RELEASE = "55"
stage.COMPONENT_VERSIONS.update(gpu="1.0.30", ui="1.0.35")

def assemble(windows, targets):
    if windows:
        name, pin = ("PGN-Horizon.exe", "3941b3c3a18cc05ff6fc7cd91df96a7b96cb54627d037ba1228487cdf1d74851")
        image = HERE / "horizon-installed-release-windows/platform-aligned/PGN-Horizon-with-beta-title.exe"
    else:
        name, pin = ("PGN-Horizon", "3f78e91fd56cf77050e7b0e9f8c699f8c9a503d121710952ba6626c5f652ff4e")
        image = HERE / "horizon-installed-release-ubuntu/PGN-Horizon"
    return stage.assemble(windows, targets, {"payload/ui/" + name: (image, pin)})

if __name__ == "__main__":
    root_bytes, signing_root, previous = stage.load_base()
    stage.OUTPUT.mkdir(exist_ok=True)
    if sys.argv[1:] == ["--sign-prepared"]:
        stage.sign(root_bytes, signing_root, stage.prepared_targets())
    else:
        assert not sys.argv[1:]
        with ThreadPoolExecutor(max_workers=2) as pool:
            list(pool.map(lambda platform: assemble(platform, previous), (True, False)))

