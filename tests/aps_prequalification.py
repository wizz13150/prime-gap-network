"""Read-only APS preflight for a local extracted EngineRuntime. Never boots a worker."""
from pathlib import Path
import argparse
import json
import sys

from incident_native import ROOT
sys.path[:0] = [str(ROOT / sub) for sub in ("src/engine/runtime_host",
                                            "src/engine/shared_composite", "src/protocol")]
import horizon_scientific_bundle as bundle


def inspect_source(root, architecture):
    """Absence, rejection and admission are distinct. None proves execution."""
    root = Path(root)
    status = dict(architecture=architecture, descriptor=bundle.DESCRIPTOR,
                  worker_executed=False, effective_rejection_tested=False)
    if not root.is_dir():
        return dict(status, loader="root_missing")
    try:
        selected = bundle.load(root, architecture)
    except bundle.UnsupportedScientificArchitecture as exc:
        return dict(status, loader="unsupported_architecture", reason=str(exc))
    except (OSError, ValueError, TypeError, KeyError) as exc:
        return dict(status, loader="rejected", reason=str(exc)[:300])
    if selected is None:
        return dict(status, loader="descriptor_absent",
                    warning="No scoped pseudoprime source selected. Complement untested.")
    return dict(status, loader="admitted", worker=selected.worker.name,
                table=selected.table.name, producer=selected.producer.name,
                warning="Component identity only. Native execution still unverified.")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("engine_runtime", type=Path)
    args = parser.parse_args()
    for arch in (86, 120):
        print(json.dumps(inspect_source(args.engine_runtime, arch), sort_keys=True))
