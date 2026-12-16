"""Scientific witness of one centile: its ordered list of retained gaps.

The engine already keeps every gap it counts (session-index.sqlite3, table gaps). The witness
is a digest of that list, so a miner commits it without any further computation, and an auditor
who searches the same centile obtains the same digest. A count alone is too easy to guess.

The list is read once the report is sealed and compared with the counts of that report. Any
difference refuses the witness: a wrong deposit can never be repaired after its inclusion.
"""
from contextlib import closing
from hashlib import sha256
from pathlib import Path
import sqlite3

from gold_audit_proof import PARTITION_COUNT

DOMAIN = b"PGN/GOLD/RETAINED-GAPS/1\0"
INDEX = "session-index.sqlite3"
MAX_GAPS = 1 << 20


def centile_bounds(start, end, index):
    """The interval a drawn auditor searches (calculate_audit_slot). Seams belong to the lower prime."""
    if type(index) is not int or not 0 <= index < PARTITION_COUNT or not 0 <= start < end:
        raise ValueError("Invalid centile")
    return (start + (end - start) * index // PARTITION_COUNT,
            start + (end - start) * (index + 1) // PARTITION_COUNT)


def trace(lower, upper, gaps):
    """(count, digest) of the retained gaps whose lower prime lies in [lower, upper)."""
    digest = sha256(DOMAIN + lower.to_bytes(16, "big") + upper.to_bytes(16, "big"))
    digest.update(len(gaps).to_bytes(8, "big"))
    previous = lower - 1
    for prime, gap in gaps:
        if not previous < prime < upper or not 0 < gap < 1 << 63:
            raise ValueError("Retained gaps are not an ordered list of this centile")
        digest.update(prime.to_bytes(16, "big") + gap.to_bytes(8, "big"))
        previous = prime
    return len(gaps), digest.digest()


def archived_gaps(folder):
    """The same list, read from the exact export a finished ticket keeps once Horizon has archived it.

    The archive lane deletes session-index.sqlite3 as soon as the ticket is sealed, often before its
    report is deposited. Its scientific-gaps.jsonl.gz holds every row of that index (16 Dec, block 1
    of 1b003fb5): it is fully verified against the ticket archive before a single row is read.
    """
    import gzip
    import json
    from horizon_ticket_archive import load
    import horizon_scientific_gaps as exported

    body = load(folder)
    if body is None or "scientific_gap_archive" not in body:
        raise ValueError("The retained gaps of this ticket are missing")
    descriptor = exported.verify(folder, body["scientific_gap_archive"], body["configuration"])
    result, footer = [], None
    with gzip.open(Path(folder) / exported.NAME, "rb") as stream:
        stream.readline(exported.MAX_HEADER + 1)
        for raw in stream:
            value = json.loads(raw)
            if type(value) is dict:
                footer = value
                break
            low, high, gap, _, _, visible, count_ok, _ = exported.checked_row(value)
            if visible == 1 and count_ok == 1:
                if len(result) == MAX_GAPS:
                    raise ValueError("Too many retained gaps")
                result.append((int(low), gap))
    if footer != {"records": descriptor["records"]}:
        raise ValueError("The archived gaps of this ticket are incomplete")
    return result


def retained_gaps(folder):
    """Every counted gap of one finished native ticket, ordered by lower prime. Read only."""
    path = Path(folder) / INDEX
    if path.is_symlink() or not path.is_file():
        return archived_gaps(folder)
    try:
        with closing(sqlite3.connect(path.resolve().as_uri() + "?mode=ro", uri=True, timeout=5)) as db:
            rows = db.execute("SELECT lo,hi,gap FROM gaps WHERE visible=1 AND count_ok=1 ORDER BY lo LIMIT ?",
                              (MAX_GAPS + 1,)).fetchall()
    except sqlite3.Error as error:
        # The archive lane may delete the index between the check above and this read (Astra B157).
        if path.is_symlink() or not path.is_file():
            return archived_gaps(folder)
        raise ValueError("The retained gaps of this ticket cannot be read") from error
    if len(rows) > MAX_GAPS:
        raise ValueError("Too many retained gaps")
    result = []
    for low, high, gap in rows:
        if type(low) is not bytes or type(high) is not bytes or len(low) != 16 or len(high) != 16:
            raise ValueError("Malformed retained gap")
        prime = int.from_bytes(low, "big")
        if type(gap) is not int or int.from_bytes(high, "big") - prime != gap:
            raise ValueError("Malformed retained gap")
        result.append((prime, gap))
    return result


def ticket_witnesses(folder, start, end, counts):
    """The 100 (count, digest) samples of a sealed ticket, checked against its counts."""
    if len(counts) != PARTITION_COUNT:
        raise ValueError("Expected 100 centiles")
    gaps = retained_gaps(folder)
    samples, position = [], 0
    for index, expected in enumerate(counts):
        lower, upper = centile_bounds(start, end, index)
        first = position
        while position < len(gaps) and gaps[position][0] < upper:
            position += 1
        sample = trace(lower, upper, gaps[first:position])
        if sample[0] != int(expected):
            raise ValueError("The retained gaps differ from the sealed report")
        samples.append(sample)
    if position != len(gaps):
        raise ValueError("A retained gap lies outside its ticket")
    return samples


def audit_witness(folder, lower, upper, count):
    """The sample an auditor obtains after searching one centile as its own native ticket."""
    sample = trace(lower, upper, retained_gaps(folder))
    if sample[0] != int(count):
        raise ValueError("The retained gaps differ from the audit report")
    return sample
