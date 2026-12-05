
"""Build the signed Beta 54 rosette correction on the published Beta 53."""
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
import sys

HERE = Path(__file__).resolve().parent
PROJECT = HERE.parents[1]
sys.path.insert(0, str(PROJECT / "genesis-7fb1c946a860bba3"))
import stage_verified_names_release as stage

stage.BASE = stage.NAS / "unsigned-seq72-work-recovery"
stage.OUTPUT = stage.NAS / "unsigned-seq73-rosette-repair"
stage.SEQUENCE = 73
stage.RELEASE = "54"
stage.COMPONENT_VERSIONS.update(gpu="1.0.30", ui="1.0.34")

def assemble(platform, existing):
    ext, pin = ((".exe", "8033b132be216ceaba10597178f4d1df14d6525515e59a1695b3215e0997af89")
                if platform else ("", "13b6481e4ec44756cfe0bb0277b138ff4bda42b8a5f1d09af961cea39b6d1587"))
    worker = HERE / ("pgn-light-worker-final" + ext)
    return stage.assemble(platform, existing, {
        "payload/gpu/EngineRuntime/light/pgn-light-worker" + ext: (worker, pin)
    })

if __name__ == "__main__":
    root_bytes, signing_root, previous = stage.load_base()
    stage.OUTPUT.mkdir(exist_ok=True)
    if sys.argv[1:] == ["--sign-prepared"]:
        stage.sign(root_bytes, signing_root, stage.prepared_targets())
    else:
        assert not sys.argv[1:]
        with ThreadPoolExecutor(max_workers=2) as pool:
            list(pool.map(lambda platform: assemble(platform, previous), (True, False)))

