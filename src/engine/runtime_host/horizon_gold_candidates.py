"""Complete local Gold candidates, never a publication or a primality proof.

The signed report keeps its historical top-100 representation. The separate
scientific archive conserves every retained integer observation; this module
selects all qualifying pairs from it with the shared rational merit comparator.
The archive's storage budgets fail explicitly and preserve the source index.
They never turn a complete catalogue into a truncated successful result.
"""
from pathlib import Path
import gzip
import hashlib
import json

from horizon_scientific_gaps import (MAX_HEADER, MAX_ROW, canonical, checked_row,
                                     create, header, verify)
from pgn_retention_rule import minimum_gap_ratio
from pgn_session import atomic_bytes

MANIFEST = "gold-candidates.json"
SCHEMA = "PGN_LOCAL_GOLD_CANDIDATES_V1"
MEMBERSHIP_DOMAIN = b"PGN/GOLD-CANDIDATE-MEMBERSHIP/1\0"
REPORT_ROOT_DOMAIN = b"PGN/GOLD-SCIENTIFIC-ROOT/2\0"


def write_completed_report(store):
    """The public completion marker follows conservation of all source rows."""
    configuration = store.meta["configuration"]
    start, end = int(configuration["start"]), int(configuration["end"])
    if int(store.meta["positions"]) != end - start:
        raise ValueError("Complete Gold source requires the whole committed prefix")
    body = dict(schema="PGN_HORIZON_COMPUTED_REPORT_V1", ticket_id=configuration["ticket_id"],
                start=str(start), end=str(end), positions=str(end - start),
                policy_sha256=configuration["threshold_policy"]["sha256"],
                counts=[str(n) for n in store.gaps.policy_bin_counts("count", end)],
                best=[dict(gap=g, lower_prime=str(lo), upper_prime=str(lo + g))
                      for g, _, lo in store.gaps.policy_top("detail", end, 100)])
    report = dict(body=body, sha256=hashlib.sha256(canonical(body)).hexdigest(), network_accepted=False)
    report = attach_complete_source(store.folder, configuration, report)
    atomic_bytes(store.folder / "report.json", (json.dumps(report, indent=2) + "\n").encode())
    return report


def attach_complete_source(folder, configuration, report):
    """Called after COMPLETE commits, before report.json becomes observable."""
    source = dict(configuration=configuration, archive=create(folder, configuration))
    return dict(report, complete_gap_source=source)


def _target(target):
    values = []
    for key in ("numerator", "denominator"):
        value = target[key]
        if (type(value) is not str or not value.isascii() or not value.isdecimal()
                or str(int(value)) != value or not 0 < int(value) < 2**63):
            raise ValueError("Canonical positive rational Gold target required")
        values.append(int(value))
    return values


def _checked_source(folder, report, target=None):
    source = report.get("complete_gap_source")
    if source is None:
        raise ValueError("Legacy report has no complete Gold source")
    folder = Path(folder)
    body = report["body"]
    configuration, archive = source["configuration"], source["archive"]
    if (hashlib.sha256(canonical(body)).hexdigest() != report["sha256"]
            or report.get("network_accepted") is not False
            or body["schema"] != "PGN_HORIZON_COMPUTED_REPORT_V1"
            or folder.name != body["ticket_id"]
            or any(configuration[k] != body[k] for k in ("ticket_id", "start", "end"))
            or configuration["threshold_policy"]["sha256"] != body["policy_sha256"]
            or int(body["positions"]) != int(body["end"]) - int(body["start"])):
        raise ValueError("Complete Gold source differs from its computed report")
    policy = configuration["threshold_policy"]["policy_id"]
    retained = {"POINTWISE_RETAINED_MERIT_20_5": (41, 2),
                "POINTWISE_RETAINED_MERIT_21": (21, 1)}.get(policy)
    quote = _target(target) if target is not None else None
    if retained is None or (quote is not None and quote[0] * retained[1] < retained[0] * quote[1]):
        raise ValueError("Gold target lies below the complete collection policy")
    verify(folder, archive, configuration)
    return folder, body, configuration, archive, quote


def _source_pairs(folder, body, configuration, archive):
    observed = 0
    previous_upper = -1
    with gzip.open(folder / archive["path"], "rb") as source_file:
        if json.loads(source_file.readline(MAX_HEADER + 1)) != header(configuration):
            raise ValueError("Complete Gold source header differs")
        while True:
            raw = source_file.readline(MAX_ROW + 1)
            if not raw or len(raw) > MAX_ROW:
                raise ValueError("Complete Gold source is truncated")
            value = json.loads(raw)
            if type(value) is dict:
                if value != {"records": observed} or observed != archive["records"] or source_file.read(1):
                    raise ValueError("Complete Gold source footer differs")
                break
            lo_text, hi_text, gap, _, _, visible, _, _ = checked_row(value)
            lo, hi = int(lo_text), int(hi_text)
            if (visible != 1 or not int(body["start"]) <= lo < int(body["end"])
                    or lo < previous_upper or lo % 2 != 1 or gap % 2):
                raise ValueError("Complete Gold source has uncommitted, overlapping or unowned gaps")
            previous_upper = hi
            observed += 1
            yield lo, hi, gap


def iter_gold_candidates(folder, report, target):
    """Stream all distinct qualifying pairs at the caller's exact target."""
    folder, body, configuration, archive, quote = _checked_source(folder, report, target)
    for lo, hi, gap in _source_pairs(folder, body, configuration, archive):
        if gap >= minimum_gap_ratio(lo, *quote):
            yield dict(lower_prime=str(lo), upper_prime=str(hi), gap=gap)


def _integer(value):
    return int(value).to_bytes(32, "big")


def _candidate_leaf(lower, gap):
    return hashlib.sha256(b"\x00" + _integer(lower) + _integer(gap)).digest()


def _parent(left, right):
    return hashlib.sha256(b"\x01" + left + right).digest()


def _membership_root(body, count, tree):
    return hashlib.sha256(MEMBERSHIP_DOMAIN + bytes.fromhex(body["ticket_id"]) + _integer(body["start"])
                          + _integer(body["end"]) + count.to_bytes(8, "big") + tree).hexdigest()


def combined_scientific_root(legacy_root, membership_root):
    """Bind the existing rosette commitment and full Gold tree before audits."""
    parts = [bytes.fromhex(root) for root in (legacy_root, membership_root)]
    if any(len(part) != 32 or not any(part) for part in parts):
        raise ValueError("Both scientific commitments are required")
    return hashlib.sha256(REPORT_ROOT_DOMAIN + b"".join(parts)).hexdigest()


def _retained_pair_tree(body, pairs, quote=None, wanted=(), *, first_qualified=False, record_gaps=False):
    """Hash each retained pair once and collect the requested inclusion paths."""
    peaks = []
    proofs = {}
    count = 0
    matches = 0
    # Header targets never exceed 64 (pgn_native_contract.encode_target_q16).
    # Once even that target is covered, no later row can become first.
    record = 0
    maximum = minimum_gap_ratio(int(body["end"]), 64, 1) if record_gaps else 0

    def combine(left, right):
        left_height, left_hash, left_selected = left
        _, right_hash, right_selected = right
        if left_selected:
            sibling = right_hash.hex()
            for lower in left_selected:
                proofs[lower]["siblings"].append(sibling)
        if right_selected:
            sibling = left_hash.hex()
            for lower in right_selected:
                proofs[lower]["siblings"].append(sibling)
        return left_height + 1, _parent(left_hash, right_hash), left_selected + right_selected

    for lower, _, gap in pairs:
        qualifies = quote is not None and gap >= minimum_gap_ratio(lower, *quote)
        selected = ()
        # _source_pairs strictly increases lower. For every fixed admission
        # target the required gap is nondecreasing, so a tie cannot win later.
        improvement = qualifies and record < maximum and gap > record
        if improvement:
            record = gap
        if lower in wanted or (first_qualified and qualifies and matches == 0) or improvement:
            proofs[lower] = {"index": count, "gap": gap, "siblings": []}
            selected = (lower,)
        count += 1
        matches += qualifies
        node = (0, _candidate_leaf(lower, gap), selected)
        while peaks and peaks[-1][0] == node[0]:
            node = combine(peaks.pop(), node)
        peaks.append(node)

    node = peaks.pop() if peaks else (0, hashlib.sha256(b"").digest(), ())
    while peaks:
        node = combine(peaks.pop(), node)
    root = _membership_root(body, count, node[1])
    return dict(root=root, count=count), matches, proofs


def prove_gold_candidates(folder, report, lowers):
    """Return the requested paths with one verified read of the retained pairs."""
    wanted = {int(lower) for lower in lowers}
    if not wanted:
        return {}
    folder, body, configuration, archive, _ = _checked_source(folder, report)
    tree, _, paths = _retained_pair_tree(body, _source_pairs(folder, body, configuration, archive), wanted=wanted)
    return {lower: {**tree, **path} for lower, path in paths.items()}


def prove_gold_candidate(folder, report, lower):
    """Return one bounded path in the pre-audit retained-pair commitment."""
    lower = int(lower)
    return prove_gold_candidates(folder, report, (lower,)).get(lower)


def first_qualified_gold(folder, report, target):
    """Select the earliest qualifying gap and prove its membership in one scan."""
    folder, body, configuration, archive, quote = _checked_source(folder, report, target)
    tree, _, paths = _retained_pair_tree(body, _source_pairs(folder, body, configuration, archive),
                                        quote=quote, first_qualified=True)
    if not paths:
        return None, tree
    (lower, path), = paths.items()
    return {"lower_prime": str(lower), "gap": str(path["gap"])}, {**tree, **path}


def qualified_gold_frontier(folder, report, target):
    """Prove every possible first Gold for a raised target in one catalogue scan."""
    folder, body, configuration, archive, quote = _checked_source(folder, report, target)
    tree, _, paths = _retained_pair_tree(body, _source_pairs(folder, body, configuration, archive),
                                        quote=quote, record_gaps=True)
    for lower, path in paths.items():
        yield {"lower_prime": str(lower), "gap": str(path["gap"])}, {**tree, **path}


def retain_gold_candidates(folder, report, target):
    """Retain the full source and a bounded, replaceable selection descriptor.

    No data is truncated or duplicated for each target. The manifest is only a
    derived cache: after crash, concurrent selection or retarget the source can
    reconstruct it. It never authorizes publication. Legacy summaries return
    unavailable explicitly. No signer, wallet, reward or consensus API is used.
    """
    source = report.get("complete_gap_source")
    if source is None:
        return None
    folder, body, configuration, archive, quote = _checked_source(folder, report, target)
    membership, count, _ = _retained_pair_tree(body, _source_pairs(folder, body, configuration, archive), quote)
    descriptor = dict(schema=SCHEMA, ticket_id=report["body"]["ticket_id"],
                      report_sha256=report["sha256"], source=source["archive"],
                      target=dict(numerator=str(quote[0]), denominator=str(quote[1])),
                      membership=dict(root=membership["root"], count=membership["count"]),
                      records=count, stage="local_candidates_not_primality_or_consensus_proofs",
                      network_accepted=False)
    atomic_bytes(Path(folder) / MANIFEST, canonical(descriptor) + b"\n")
    return descriptor
