"""Rebuild tests/data/wizz_report_without_audit_20261207.json from the read-only copies of 7 December 2026.

Inputs (read only): WIZZ's issuer database copied at 19:38, the best chain read from ALEX's Core at 19:39
(blocs.json, heights 0-176), Core's audit state of every ticket (tickets-alex.json) and the common Work
window (plan-fenetre.json, for the ticket numbers). Output: every WIZZ ticket whose report came in time
(submitted=1), whose hour E has passed and that has no live audit dialogue, with the rows the issuer
reads for it, which of them Core reports audited and the block hashes of the best chain.

    python extract_fixture.py [folder of the copies] [output]
"""
from hashlib import sha256
import json
from pathlib import Path
import sqlite3
import sys

COPIES = Path(sys.argv[1] if len(sys.argv) > 1 else "C:/PGN/atelier/preuves-ijg")
DATABASE = Path("C:/PGN/atelier/tirage/base-wizz-1940.sqlite")
OUTPUT = Path(sys.argv[2] if len(sys.argv) > 2 else
              Path(__file__).resolve().parents[3] / "tests/data/wizz_report_without_audit_20261207.json")
COPIED_AT = 1796668680  # 7 December 2026, 19:38 Paris
UNAUDITED_DUE = """SELECT t.rowid FROM work_epoch_leases t
    WHERE t.submitted=1 AND t.issued_time>0 AND t.issued_time<=?
      AND NOT EXISTS (SELECT 1 FROM expired_gold_reports e
                      WHERE e.genesis=t.genesis AND e.request_id=t.request_id AND e.lease_proof=t.proof)
      AND NOT EXISTS (SELECT 1 FROM work_epoch_verified_ranges v WHERE v.epoch=t.epoch AND v.ordinal=t.ordinal)
      AND NOT EXISTS (SELECT 1 FROM challenges c WHERE c.chain=t.genesis AND c.request=t.request_id
                      AND c.owner=t.owner AND c.report IS NOT NULL)"""


SHARED = ("genesis", "anchor", "epoch", "issuer")  # the same for every row: kept once at the top
OPAQUE = ("proof", "lease_proof", "replacement_proof")  # only compared, never parsed on this path
UNUSED = ("signature", "path", "root")  # not read by the issuer on this path


def short(value):
    """A stable stand-in for a signed lease proof, so that the fixture stays small and keeps every link."""
    return value if value is None else "f" + sha256(value.encode()).hexdigest()[:31]


def rows(db, table, where, values):
    cursor = db.execute(f"SELECT * FROM {table} WHERE {where}", values)
    names = [column[0] for column in cursor.description]
    result = []
    for row in cursor.fetchall():
        item = {}
        for name, value in zip(names, row):
            if name in SHARED:
                continue
            value = value.hex() if isinstance(value, bytes) else value
            item[name] = short(value) if name in OPAQUE else "" if name in UNUSED else value
        result.append(item)
    return result


def main():
    db = sqlite3.connect(DATABASE.resolve().as_uri() + "?mode=ro", uri=True)
    blocks = json.loads((COPIES / "blocs.json").read_text(encoding="utf-8"))
    audited = {lease["request"] for page in json.loads((COPIES / "tickets-alex.json").read_text(encoding="utf-8"))
               for lease in page["state"]["leases"] if lease["state"] == "audits_passed"}
    window = json.loads((COPIES / "plan-fenetre.json").read_text(encoding="utf-8"))["result"]["common_work_window"]
    numbers = {row["ordinal"]: int(row["range"]) + 1 for row in window}
    due = [rowid for rowid, in db.execute(UNAUDITED_DUE, (COPIED_AT - 3600,))]
    marks = ",".join("?" for _ in due)
    shared = db.execute(f"SELECT DISTINCT genesis,anchor,epoch,issuer FROM work_epoch_leases WHERE rowid IN ({marks})",
                        due).fetchall()
    assert len(shared) == 1, shared
    leases = rows(db, "work_epoch_leases", f"rowid IN ({marks})", due)
    requests = [lease["request_id"] for lease in leases]
    marks = ",".join("?" for _ in requests)
    members = rows(db, "compact_gold_batch_members", f"request_id IN ({marks})", requests)
    batches = [batch for member in members for batch in rows(
        db, "compact_gold_batches", "genesis=? AND parent=? AND winner=?",
        (shared[0][0], member["parent"], member["winner"]))]
    used = {batch["height"] for batch in batches} | {blocks[-1]["h"]}
    fixture = {
        "source": "WIZZ issuer database copied at 19:38 on 7 December 2026; best chain and audit state from ALEX's Core",
        "now": COPIED_AT,
        **dict(zip(SHARED, shared[0])),
        "head": {"head_hash": blocks[-1]["hash"], "head_height": blocks[-1]["h"]},
        "best_chain": {str(block["h"]): block["hash"] for block in blocks if block["h"] in used},
        "audited": sorted(set(requests) & audited),
        "ticket_numbers": {lease["request_id"]: numbers[int.from_bytes(bytes.fromhex(lease["ordinal"]), "little")]
                           for lease in leases
                           if int.from_bytes(bytes.fromhex(lease["ordinal"]), "little") in numbers},
        "tables": {
            "work_epoch_leases": leases,
            "compact_gold_reports": rows(db, "compact_gold_reports", f"request_id IN ({marks})", requests),
            "compact_gold_assignments": rows(db, "compact_gold_assignments", f"request_id IN ({marks})", requests),
            "compact_gold_batch_members": members,
            "compact_gold_batches": [dict(item) for item in {json.dumps(b, sort_keys=True): b for b in batches}.values()],
            # Earlier leases of the same ranges. Their evidence (old challenge nonces) is not needed here.
            "expired_gold_reports": [dict(row, evidence="{}") for row in rows(
                db, "expired_gold_reports", f"request_id IN ({marks})", requests)],
        },
    }
    OUTPUT.write_text(json.dumps(fixture, indent=0, separators=(",", ":"), sort_keys=True) + "\n", encoding="utf-8")
    print(f"{len(leases)} tickets, {len(fixture['audited'])} audited, written to {OUTPUT}")


if __name__ == "__main__":
    main()
