"""Where a miner keeps the receipt of each Gold report, and how that file is read."""
import json

from report_commitment import hash_text


def compact_report_path(root, request):
    return root / "compact-audits" / f"{hash_text(request)}.json"


def read_state(path):
    with path.open("rb") as stream:
        raw = stream.read(16385)
    if len(raw) > 16384:
        raise ValueError("Active compact report exceeds its local bound")
    return json.loads(raw)
