"""Give back to the pool the 22 WIZZ tickets held since the morning of 7 December 2026 (report, no audit).

Their reports came in time (7:56 to 10:23), their audits were settled only in blocks of WIZZ's abandoned
beta56 branch (heights 122 to 128), and the issuer had retired their audit dialogue: nothing closes them.
This does by hand, once, what close_unaudited_hours does at E in the fixed engine:

  expired_gold_reports       + 1 row per ticket (lease_proof = its proof, expired_at = now, evidence with
                               deadline E = issue + 1 h, the miner's report when kept, reason)
  compact_gold_reports       - the report row of the 4 Golds (258, 268, 296, 417), copied into the evidence
  compact_gold_assignments   - 1 row per ticket (otherwise the next miner's report is refused)
  work_epoch_leases          submitted 1 -> 0, expires -> min(expires, now), client_round -> -1 - ordinal
  nothing else (no audit slot, lease, challenge or provisional batch exists for them: checked first)

Python 3.10 or later, standard library only. Run while the issuer runs: one short write transaction.

  python give_back_22.py <publications.sqlite>            # dry run: reads only, shows what would change
  python give_back_22.py <publications.sqlite> --apply    # backup next to the database, then one transaction
"""
from contextlib import closing
import json
from pathlib import Path
import sqlite3
import sys
import time

HOUR = 3600
REASON = "report_without_audit"
GENESIS = "7fb1c946a860bba3202a2ff1624bc13eb957d6221a73b168dd216cd2ccdb870b"
EPOCH = "ff9c256f0a10a06c93a254e39e637235066aa1f64f9bd6d84c810a6e6b10371f"
ISSUER = "00141f02fa1e8effad14d343513b3f5ad5813f9cb1ec"  # WIZZ's issuer script
TICKETS = (  # ticket number, request id, end of the miner's script, issue time (database copy of 19:38)
    (42, "a55a721a796962201a20c09a838c8471cb0e555fc6984304ba009f3c8217458b", "17b5f0", 1796628593),
    (69, "9f02bdcac7433170815f401f1644ebc9b276cf63beaeca803a3ed6fca7caae4d", "17b5f0", 1796630459),
    (102, "84e8befa265a9cb3d2ff3919ead362d61107afc3f191d35c106a5b353c724fa6", "17b5f0", 1796629670),
    (189, "11e17034b93bf5bb1258af24efae32b883320308991d412d8f01f90ba08cd2e2", "17b5f0", 1796627395),
    (258, "be2b01bca1a16b4c96b048f8e91d8abcb40fa9d6486e0418e6ef0b0777c66370", "17b5f0", 1796632648),
    (268, "3221fa4246de7aeeecdbf57ebbeb5545efae38944870f47342a59e463e243238", "17b5f0", 1796632930),
    (296, "2391d959cc901ca05551689b793e325193de50c017b743774f1c90be2368655d", "17b5f0", 1796631011),
    (310, "e9021ff58087d8b027d023f7c462e3282a3c386298b2ea58db16df5c8cab17ae", "17b5f0", 1796628861),
    (311, "c0e66a028dbd8087e0b65702477006aa48887a005697e1930f75b1ea9a7dd258", "17b5f0", 1796628324),
    (342, "9bbdfdf03cb32185ed1dba0449e6ca774dd83c2b4f8569b947fd5f35350b3cbf", "17b5f0", 1796632366),
    (347, "924de2ed1c1dc7daf5a22d490ff79add179abd9e162a5c84e52cfd46bc854c24", "17b5f0", 1796629399),
    (362, "e698b2db051251a775e3a100a089d5ead080bfe686b5bd448156475065f0f603", "17b5f0", 1796631816),
    (369, "9ebad30afb4863fa7d7ce0a2100d9faa52c108b3555fcd42ccc71a5f85132af8", "17b5f0", 1796634564),
    (370, "0cb103d8e1ca9735f7bbfb8c90b0bd8e5a8fda42190d0227be13013f3ca34e27", "0221d7", 1796630891),
    (393, "3c685a9ac29699986483d2b444f040f89c136aa090aa999fdce83617af5c2644", "17b5f0", 1796631548),
    (394, "c3f5c83d5e2656bff407e7c390aae9cc3335085632878fb4b775824eb3d4dd58", "17b5f0", 1796631279),
    (400, "6a11654403365e2dee7f4b5a7b30da665e7050ce1af9a7f4bf4195ebbec95199", "0221d7", 1796632966),
    (417, "2a387e14a92b646d0d882945517caf829942b20d07d2f9418314270843132280", "17b5f0", 1796633495),
    (419, "795d569155a98e9f2b969e6d9f10c27a67eecb8b8860d611630851225f8c5787", "17b5f0", 1796632098),
    (430, "1618a64454f5d552967a255c656e701d32b4446980d331e9bbc0bb9ca689659f", "17b5f0", 1796626272),
    (471, "4f98100f9d43f057dcc208e8fd0270815eca266beecffdedda8c0d3eb8c3f7e0", "17b5f0", 1796634840),
    (479, "d8b77989c9bbe2be30b5f3235e07d2beea7ed56c719b915f9605304d97541d17", "17b5f0", 1796635108),
)
# The exact state the morning left them in. Any other state: this ticket is left alone and reported.
HELD = """SELECT t.ordinal,t.owner,t.proof,t.issued_time,t.expires FROM work_epoch_leases t
    WHERE t.genesis=? AND t.epoch=? AND t.issuer=? AND t.request_id=? AND t.submitted=1 AND t.issued_time=?
      AND NOT EXISTS (SELECT 1 FROM expired_gold_reports e
                      WHERE e.genesis=t.genesis AND e.request_id=t.request_id AND e.lease_proof=t.proof)
      AND NOT EXISTS (SELECT 1 FROM work_epoch_verified_ranges v WHERE v.epoch=t.epoch AND v.ordinal=t.ordinal)
      AND NOT EXISTS (SELECT 1 FROM challenges c WHERE c.chain=t.genesis AND c.request=t.request_id)
      AND NOT EXISTS (SELECT 1 FROM compact_gold_audit_slots s WHERE s.genesis=t.genesis AND s.request_id=t.request_id)
      AND NOT EXISTS (SELECT 1 FROM compact_gold_batches b JOIN compact_gold_batch_members m USING(genesis,parent,winner)
                      WHERE m.genesis=t.genesis AND m.request_id=t.request_id AND b.block IS NULL)"""


def held(db, now):
    found, skipped = [], []
    for number, request, miner, issued in TICKETS:
        row = db.execute(HELD, (GENESIS, EPOCH, ISSUER, request, issued)).fetchone()
        if row is None or not row[1].endswith(miner) or issued + HOUR > now:
            skipped.append(number)
            continue
        report = db.execute("SELECT * FROM compact_gold_reports WHERE genesis=? AND request_id=? AND actor_script=?",
                            (GENESIS, request, row[1])).fetchone()
        found.append((number, request, report) + tuple(row))
    return found, skipped


def give_back(db, tickets, now):
    for number, request, report, ordinal, owner, proof, issued, expires in tickets:
        evidence = json.dumps(dict(owner=owner, report=None, seed=None, deadline=issued + HOUR, pledge=None,
                                   submitted=report, slots=[], local_answers=[], reason=REASON,
                                   ticket=number, given_back_by="give_back_22.py"), separators=(",", ":"))
        db.execute("""INSERT INTO expired_gold_reports (genesis,request_id,lease_proof,expired_at,evidence)
                      VALUES (?,?,?,?,?)""", (GENESIS, request, proof, now, evidence))
        db.execute("DELETE FROM compact_gold_reports WHERE genesis=? AND request_id=? AND actor_script=?",
                   (GENESIS, request, owner))
        db.execute("DELETE FROM compact_gold_assignments WHERE genesis=? AND request_id=? AND proof=?",
                   (GENESIS, request, proof))
        changed = db.execute("""UPDATE work_epoch_leases SET submitted=0,expires=min(expires,?),client_round=?
            WHERE genesis=? AND request_id=? AND proof=? AND submitted=1""",
                             (now, -1 - int.from_bytes(ordinal, "little"), GENESIS, request, proof)).rowcount
        if changed != 1:
            raise RuntimeError(f"ticket {number}: its lease changed during the transaction")


def main():
    if len(sys.argv) not in (2, 3) or sys.argv[2:] not in ([], ["--apply"]):
        sys.exit(__doc__)
    database, apply, now = Path(sys.argv[1]), sys.argv[2:] == ["--apply"], int(time.time())
    if not database.is_file():
        sys.exit(f"No database at {database}")
    with closing(sqlite3.connect(database.resolve().as_uri() + "?mode=ro", uri=True)) as db:
        tickets, skipped = held(db, now)
    for number, request, report, ordinal, owner, proof, issued, expires in tickets:
        print(f"ticket {number:3}  request {request[:12]}  miner ...{owner[-6:]}  E {time.strftime('%H:%M', time.localtime(issued + HOUR))}"
              f"  {'Gold report kept as evidence' if report else 'report already gone'}")
    print(f"{len(tickets)} to give back; not in the expected state, left alone: {skipped or 'none'}")
    if not apply or not tickets:
        print("Dry run: nothing written." if not apply else "Nothing to do.")
        return
    backup = database.with_name(f"{database.stem}.avant-rendu-22-{time.strftime('%Y%m%d-%H%M%S')}.sqlite")
    with closing(sqlite3.connect(database.resolve().as_uri() + "?mode=ro", uri=True)) as source, \
            closing(sqlite3.connect(backup)) as copy:
        source.backup(copy)
        check = copy.execute("PRAGMA integrity_check").fetchone()[0]
        if check != "ok" or copy.execute("SELECT count(*) FROM work_epoch_leases").fetchone()[0] == 0:
            sys.exit(f"Backup {backup} is not sound ({check}): nothing written.")
    print(f"Backup: {backup}")
    db = sqlite3.connect(database, timeout=30, isolation_level=None)
    try:
        db.execute("BEGIN IMMEDIATE")
        tickets, skipped_now = held(db, now)  # read again under the write lock
        give_back(db, tickets, now)
        left = [number for number, request, *_ in TICKETS
                if db.execute("SELECT submitted FROM work_epoch_leases WHERE genesis=? AND request_id=?",
                              (GENESIS, request)).fetchone() == (1,)]
        if sorted(left) != sorted(skipped_now):
            raise RuntimeError(f"unexpected tickets still held: {left}")
        db.execute("COMMIT")
    except BaseException:
        db.execute("ROLLBACK")
        print("Rolled back: nothing written.")
        raise
    finally:
        db.close()
    print(f"Given back: {sorted(t[0] for t in tickets)}. Restore if needed: stop the issuer, copy {backup.name} over "
          f"{database.name}, start the issuer.")


if __name__ == "__main__":
    main()
