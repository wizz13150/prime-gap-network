"""User-facing progress for the native worker owned by this Light process."""

from contextlib import contextmanager
from contextlib import closing
from hashlib import sha256
from json import dumps, loads
from math import isfinite, log
from os import fstat
from pathlib import Path
from secrets import token_hex
import sqlite3
from stat import FILE_ATTRIBUTE_REPARSE_POINT, S_ISREG
from tempfile import NamedTemporaryFile
from threading import Event, Thread
from time import monotonic_ns, time_ns

from horizon_audit_progress import retained_scope
from gold_chain_rules import rules_for
from pgn_paths import state_path
from report_commitment import decimal, hash_text


def _display_ticket_number(range_index, genesis=""):
    """Use the same one-based ticket number as Network Work."""
    if not isinstance(range_index, str) or not range_index.isascii() or not range_index.isdecimal():
        return ""
    return str(rules_for(genesis).ticket_number(decimal(range_index)))


_AUDIT_RAIL_LIMIT = 4096
# The next audits are taken when the ticket has this long left. Taken as it began, they were closed to everybody for a
# whole ticket, 24 min on a slow card: a report's second audit came so late that no block could carry the report within
# its hour, and its ticket was computed again (bench zero-doublon76, ticket 412, 23 Dec 2026). Alex, 23 Dec: a slow
# answer of the network up to 3 minutes must stay invisible to the card.
AUDITS_AHEAD_SECONDS = 180


def _private_rail_file(info):
    return (S_ISREG(info.st_mode) and info.st_nlink == 1
            and not getattr(info, "st_file_attributes", 0) & FILE_ATTRIBUTE_REPARSE_POINT)


def _read_audit_rails(path):
    leaf = path.lstat()
    if not _private_rail_file(leaf):
        return {}
    with path.open("rb") as stream:
        opened = fstat(stream.fileno())
        if not _private_rail_file(opened) or (opened.st_dev, opened.st_ino) != (leaf.st_dev, leaf.st_ino):
            return {}
        raw = stream.read(_AUDIT_RAIL_LIMIT + 1)
    if len(raw) > _AUDIT_RAIL_LIMIT:
        return {}
    packet = loads(raw)
    return packet if isinstance(packet, dict) else {}


def _write_audit_rails(path, packet):
    try:
        if not _private_rail_file(path.lstat()):
            return
    except FileNotFoundError:
        pass
    raw = dumps(packet, separators=(",", ":")).encode("ascii")
    if len(raw) > _AUDIT_RAIL_LIMIT:
        return
    # Resolve the profile directory, never the existing cache leaf.
    with NamedTemporaryFile(dir=path.parent, prefix=".audit-rails-", delete=False) as stream:
        temporary = Path(stream.name)
        try:
            stream.write(raw)
            stream.close()
            temporary.replace(path)
        finally:
            temporary.unlink(missing_ok=True)



def _audit_id(step):
    ref = step.get("audit_ref") if isinstance(step, dict) else None
    return ref.get("audit_id") if isinstance(ref, dict) else None


def _by_slot(steps):
    """Only combine the two physical slots when they identify the same draw.

    In particular a restart can leave an older draw for this request on disk.
    A lone sample cannot tell whether the other slot has been assigned.
    """
    placed = [None, None]
    group = None
    for step in steps:
        ref = step.get("audit_ref") if isinstance(step, dict) else None
        slot = ref.get("slot") if isinstance(ref, dict) else None
        if type(slot) is not int or not 0 <= slot < 2 or placed[slot] is not None:
            continue
        key = tuple(ref.get(k) for k in ("request", "attempt", "ticket", "subject", "beacon", "seed"))
        if group is None:
            group = key
        elif group != key or not ref.get("seed") or not ref.get("ticket"):
            continue
        placed[slot] = step
    while placed and placed[-1] is None:
        placed.pop()
    return [step if step is not None else {"state": "unavailable"} for step in placed]


class OwnedTicketProgress:
    def __init__(self, state, read_object, emit, genesis=""):
        self.state = state
        self.genesis = genesis
        self.read_object = read_object
        self.emit = emit
        self.frame = {}
        self.computed_seconds = None
        self.completed_time_ns = None
        self.measurements = {}
        self.row_count = None
        self.rows = {}
        self.cycle_id = token_hex(32)
        self.audit_steps = []
        self.retained_service = None
        self.pending_preparation = None
        self.rails_work = None  # the ticket in search, whose audit bars are kept across a restart

    @staticmethod
    def completed_audit_step(step):
        if not isinstance(step, dict) or step.get("state") != "computed":
            return None
        ref = step.get("audit_ref")
        if not isinstance(ref, dict):
            return None
        slot, attempt = ref.get("slot"), ref.get("attempt")
        if type(slot) is not int or not 0 <= slot < 2 or type(attempt) is not int or attempt < 0:
            return None
        positions = decimal(step.get("positions"))
        if not positions:
            return None
        return {"state": "computed", "positions": str(positions), "audit_ref": {
            "request": hash_text(ref.get("request")), "slot": slot, "attempt": attempt,
            "audit_id": hash_text(ref.get("audit_id")),
            **{key: hash_text(ref[key]) for key in ("ticket", "subject", "beacon", "seed") if key in ref},
        }}

    def retain_audit_rails(self, work, frame):
        # This file only restores the presentation of a previously started search.
        # Audit assignment, calculation, submission and acceptance do not read it.
        try:
            genesis = hash_text(work.get("genesis"))
        except (TypeError, ValueError):
            return
        scope = {"genesis": genesis, **{
            key: frame[key] for key in ("ticket_id", "request_id", "start", "end")
        }}
        try:
            path = state_path(self.state) / "completed-audit-rails.json"
        except (OSError, ValueError):
            return
        saved = None
        try:
            packet = _read_audit_rails(path)
            steps = packet.get("audits")
            if (packet.get("schema") == "PGN_COMPLETED_AUDIT_RAILS_V1" and packet.get("scope") == scope
                    and isinstance(steps, list) and 1 <= len(steps) <= 3):
                verified = [self.completed_audit_step(step) for step in steps]
                cycle_id = hash_text(packet.get("cycle_id"))
                if all(verified) and len({step["audit_ref"]["audit_id"] for step in verified}) == len(verified):
                    saved = packet
                    if not self.audit_steps:
                        self.cycle_id = cycle_id
                    # Current observations supersede the display cache, even on the same search.
                    seen = {_audit_id(step) for step in self.audit_steps}
                    self.audit_steps = _by_slot(self.audit_steps + [step for step in verified
                                                                   if _audit_id(step) not in seen])
        except (OSError, ValueError, TypeError, RecursionError):
            pass
        completed = [value for step in self.audit_steps if (value := self.completed_audit_step(step)) is not None]
        if not completed:
            return
        packet = {"schema": "PGN_COMPLETED_AUDIT_RAILS_V1", "scope": scope,
                  "cycle_id": self.cycle_id, "audits": completed}
        if packet == saved:
            return
        try:
            _write_audit_rails(path, packet)
        except (OSError, TypeError, ValueError):
            # A missing or unwritable display cache must never stop mining.
            pass

    @contextmanager
    def prepare_before_search_finishes(self, prepare, check, take_audits=None):
        self.pending_preparation = prepare, check, take_audits
        try:
            yield
        finally:
            self.pending_preparation = None

    def audit_service(self, *, active=-1, number="", width=""):
        regular = []
        for index in range(2):
            if index < len(self.audit_steps):
                regular.append(self.audit_steps[index])
            else:
                regular.append({"state": "unavailable"})
        # Every audit of this chain is audit 1 or 2 of the ticket it checks (its slot): no catch-up segment.
        extra = []
        return {"mode": "two_regular_one_catchup", "cycle": {
            "schema": "PGN_MINING_CYCLE_VIEW_V1", "request_id": self.cycle_id,
            "ticket_number": number, "active_index": active if active >= 0 else 2,
            "active_audit_id": self.audit_steps[active]["audit_ref"]["audit_id"] if active >= 0 else "",
            "search_positions": width, "audits": regular, "physical_audits": True,
            "physical_slots": 2, "catch_up": False,
            "extra_audit_ids": [step["audit_ref"]["audit_id"] for step in extra],
            "extra_audit_refs": [step["audit_ref"] for step in extra],
            "completed_extra_audit_ids": [step["audit_ref"]["audit_id"] for step in extra
                                          if step["state"] == "computed"],
        }}

    def announce(self, phase, work, root=None):
        native = hash_text(work["ticket"])
        start, width = decimal(work["start"]), decimal(work["length"])
        frame = {
            "ticket_id": bytes.fromhex(native)[::-1].hex(),
            "request_id": hash_text(work["request_id"]),
            "start": str(start), "end": str(start + width), "positions_total": str(width),
        }
        number = _display_ticket_number(work.get("range"), self.genesis)
        if number:
            frame["ticket_number"] = number
        numerator, denominator = work.get("target_numerator"), work.get("target_denominator")
        if isinstance(numerator, str) and numerator.isdigit() and isinstance(denominator, str) and denominator.isdigit():
            if int(denominator) > 0:
                frame["target_merit"] = int(numerator) / int(denominator)
        publication = work.get("publication_quote")
        if publication is not None:
            frame["publication_quote"] = publication
        if phase == "computing" or frame != self.frame:
            self.computed_seconds = None
            self.completed_time_ns = None
            self.retained_service = None
            self.measurements = {}
            self.row_count = None
            self.rows = {}
        self.frame = frame
        if phase == "computing":
            self.rails_work = work
            self.retain_audit_rails(work, frame)
            # A verified assignment alone is not evidence that CUDA is running.
            # The first accepted owned SEARCHING sample opens the live frame.
            self.emit("Light Miner preparing the ticket")
        else:
            message = ("Light Miner report received by the full node" if phase == "staged"
                       else "Light Miner ticket computed")
            if self.completed_time_ns is None or not self.measurements:
                folder = self.state / "tickets" / native
                try:
                    packet = self.read_object(folder / "engine-status.json", 65536)
                    if packet.get("ticket_id") == native and packet.get("phase") == "COMPUTED" and decimal(packet.get("positions")) == width:
                        self.measurements = self.native_measurements(folder, packet)
                        self.observe_completed_timing(packet, native)
                except (OSError, ValueError, TypeError):
                    pass
            timing = {} if self.computed_seconds is None else {"gpu_seconds": self.computed_seconds}
            if self.completed_time_ns is not None:
                timing["completed_compute_time_ns"] = self.completed_time_ns
            if phase == "computed" and work.get("report_replayed") is True:
                # The retained report needs its own telemetry for publication.
                # New audits belong to the next actual search.
                self.emit(message, phase=phase, positions=str(width), report_root=hash_text(root),
                          report_replayed=True, **timing, **self.measurements, **frame)
                return
            if phase == "computed" or self.retained_service is None:
                self.retained_service = self.audit_service(number=frame.get("ticket_number", ""), width=str(width))
            self.emit(message, phase=phase, positions=str(width), report_root=hash_text(root),
                      audit_service=self.retained_service, **timing, **self.measurements, **frame)
            if phase == "computed":
                self.rails_work = None
                self.cycle_id = token_hex(32)
                self.audit_steps = []

    def observe_completed_timing(self, packet, native):
        timing = packet.get("completed_search_timing")
        if (isinstance(timing, dict) and timing.get("schema") == "PGN_COMPLETE_SEARCH_TIMING_V1"
                and timing.get("ticket_id") == native):
            duration = timing.get("active_time_ns")
            if decimal(duration, (1 << 63) - 1) > 0:
                self.completed_time_ns = duration

    def native_measurements(self, folder, packet):
        measured = {}
        for key in ("tests", "compute_time_ns", "ticket_search_elapsed_ns"):
            value = packet.get(key)
            if isinstance(value, str) and value.isdigit():
                measured[key] = value
        for key in ("speed_rate", "average_rate", "compute_tests_rate", "eta_rate"):
            value = packet.get(key)
            if type(value) in (int, float) and isfinite(value) and value >= 0:
                measured[key] = value
        statistics = packet.get("statistics")
        if not isinstance(statistics, dict) or type(statistics.get("count_total")) is not int:
            return measured
        count = statistics["count_total"]
        if count != self.row_count:
            records = self.result_rows(folder, int(self.frame["start"]), int(self.frame["end"]))
            if records is not None:
                self.rows = records
                self.row_count = count
        if count == self.row_count:
            measured["result_scope"] = {"statistics": statistics, **self.rows}
        return measured

    def result_rows(self, folder, start, end):
        path = folder / "session-index.sqlite3"
        if path.is_symlink() or not path.is_file():
            return None
        queries = {
            "best": "SELECT lo,hi,gap FROM gaps WHERE visible=1 AND count_ok=1 ORDER BY gap DESC,lo LIMIT 15",
            "recent": "SELECT lo,hi,gap FROM gaps WHERE visible=1 AND count_ok=1 ORDER BY seq DESC LIMIT 15",
        }
        try:
            with closing(sqlite3.connect(path.resolve().as_uri() + "?mode=ro", uri=True, timeout=0.02)) as db:
                db.execute("BEGIN")
                result = {}
                for name, query in queries.items():
                    rows = []
                    for lower, upper, gap in db.execute(query):
                        lo, hi = int.from_bytes(lower, "big"), int.from_bytes(upper, "big")
                        if start <= lo < end and lo > 1 and hi - lo == gap and gap > 0:
                            rows.append({"lower_prime": str(lo), "upper_prime": str(hi),
                                         "gap": gap, "merit": format(gap / log(lo), ".17g")})
                    result[name] = rows
                return result
        except (OSError, sqlite3.Error, TypeError, ValueError, OverflowError):
            # A row of another type (an integer where bytes are expected, a NULL) is a damaged
            # index: show no rows rather than end the progress thread.
            return None

    @staticmethod
    def audit_result_scope(parts):
        ordered = [parts[index] for index in sorted(parts)]
        if not ordered:
            return {}
        stats = {"count_total": sum(part["statistics"]["count_total"] for part in ordered)}
        for key in ("threshold_counts", "merit_band_counts"):
            counts = {}
            for part in ordered:
                values = part["statistics"].get(key)
                if not isinstance(values, dict):
                    break
                for name, count in values.items():
                    if type(count) is int:
                        counts[name] = counts.get(name, 0) + count
            else:
                stats[key] = counts
        best = (row for part in ordered for row in part["best"])
        recent = (row for part in reversed(ordered) for row in part["recent"])
        return {"result_scope": {"statistics": stats,
                "best": sorted(best, key=lambda row: (float(row["merit"]), row["gap"], -int(row["lower_prime"])), reverse=True)[:15],
                "recent": list(recent)[:15]}}

    def sample(self, folder, native, epoch):
        snapshot = folder / "engine-status.json"
        try:
            if folder.is_symlink() or folder.parent.is_symlink() or snapshot.is_symlink():
                return None
            packet = self.read_object(snapshot, 65536)
            stamp = decimal(packet.get("sample_monotonic_ns"))
            now = monotonic_ns()
            if (packet.get("type") != "progress" or packet.get("ticket_id") != native
                    or not epoch <= stamp <= now or now - stamp > 4_000_000_000):
                return None
            return packet, stamp, (time_ns() - (now - stamp)) // 1_000_000
        except (OSError, ValueError, TypeError):
            return None

    @contextmanager
    def monitor_audit(self, assignment, jobs):
        request = hash_text(assignment["request_id"])
        ticket = hash_text(assignment["ticket_id"])
        slot = assignment["slot"]
        if len(jobs) not in (4, 5) or type(slot) is not int or not 0 <= slot < 2:
            raise ValueError("Expected four or five owned partitions for one audit slot")
        partitions = tuple((self.state / "tickets" / hash_text(job["ticket_id"]),
                            decimal(job["end"]) - decimal(job["start"])) for job in jobs)
        widths = [width for _, width in partitions]
        if any(width <= 0 for width in widths):
            raise ValueError("Invalid owned audit interval")
        attempt = assignment["attempt"]
        audit_id = sha256(b"".join(bytes.fromhex(folder.name) for folder, _ in partitions)).hexdigest()
        # 12 Dec 2026 (Robert): an audit is shown as audit 1 or 2 of the ticket it checks (its slot), not by its
        # rank since this miner's last ticket: the third audit in a row was called "extra" / "catch-up".
        display_slot = slot
        ref = dict(request=request, slot=slot, attempt=attempt, audit_id=audit_id, ticket=ticket,
                   subject=hash_text(assignment.get("audit_subject", request)))
        for key in ("seed", "beacon"):
            if "audit_" + key in assignment:
                ref[key] = hash_text(assignment["audit_" + key])
        step = dict(state="computing", positions=str(sum(widths)), audit_ref=ref)
        self.audit_steps = _by_slot([step, *self.audit_steps])
        scope = dict(work_role="audit", request_id=request, ticket_id=audit_id, audited_ticket_id=ticket,
                     ticket_number=_display_ticket_number(assignment.get("range"), self.genesis), audit_slot=slot,
                     start=jobs[0]["start"], end=jobs[-1]["end"],
                     positions_total=str(sum(widths)), audit_service=self.audit_service(
                         active=display_slot, number=_display_ticket_number(assignment.get("range"), self.genesis)))
        epoch = monotonic_ns()
        stop = Event()
        results = {}
        completed_scopes = set()

        def remember(index, statistics, *, complete=False):
            if not isinstance(statistics, dict) or type(statistics.get("count_total")) is not int:
                return
            folder, _ = partitions[index]
            current = results.get(index)
            if current is not None and current["statistics"]["count_total"] == statistics["count_total"]:
                current["statistics"] = statistics
                if complete:
                    completed_scopes.add(index)
                return
            job = jobs[index]
            rows = self.result_rows(folder, int(job["start"]), int(job["end"]))
            if rows is not None:
                results[index] = {"statistics": statistics, **rows}
                if complete:
                    completed_scopes.add(index)

        def remember_completed(index):
            if index in completed_scopes:
                return
            try:
                # The installed engine can compact a completed partition before
                # its first live sample reaches the owned worker.
                scope = retained_scope(self.state / "tickets", jobs[index])
                if type(scope["statistics"].get("count_total")) is int:
                    results[index] = scope
                    completed_scopes.add(index)
            except (OSError, KeyError, TypeError, ValueError, BufferError, sqlite3.Error):
                pass

        def poll():
            prefix, index, last_stamp, last_done = 0, 0, epoch, 0
            while index < len(partitions) and not stop.wait(0.15):
                folder, width = partitions[index]
                row = self.sample(folder, folder.name, epoch)
                if row is None:
                    # Resumed partitions have an immutable native report. A
                    # transient old progress packet is never carried forward.
                    try:
                        report = self.read_object(folder / "report.json", 512000)
                        body = report["body"]
                        job = jobs[index]
                        if (body.get("schema") != "PGN_HORIZON_COMPUTED_REPORT_V1"
                                or body.get("ticket_id") != folder.name
                                or body.get("start") != job["start"] or body.get("end") != job["end"]
                                or decimal(body.get("positions")) != width
                                or body.get("policy_sha256") != job["threshold_policy"]["sha256"]):
                            continue
                    except (OSError, KeyError, TypeError, ValueError):
                        continue
                    try:
                        view = self.read_object(folder / "engine-status.json", 65536)
                        if (view.get("ticket_id") == folder.name and view.get("phase") == "COMPUTED"
                                and decimal(view.get("positions")) == width):
                            remember(index, view.get("statistics"), complete=True)
                    except (OSError, ValueError, TypeError):
                        pass
                    remember_completed(index)
                    prefix += width
                    index += 1
                    last_done = 0
                    continue
                packet, stamp, wall_ms = row
                if stamp <= last_stamp or packet.get("phase") not in ("SEARCHING", "COMPUTED"):
                    continue
                try:
                    done = decimal(packet.get("positions"))
                except (TypeError, ValueError):
                    continue
                if not last_done <= done <= width:
                    continue
                last_stamp, last_done = stamp, done
                complete = packet["phase"] == "COMPUTED" and done == width
                remember(index, packet.get("statistics"), complete=complete)
                rates = {key: value for key in ("speed_rate", "average_rate", "compute_tests_rate", "eta_rate")
                         if type(value := packet.get(key)) in (int, float) and isfinite(value) and value >= 0}
                self.emit("Light Miner calculating a Gold audit", phase="audit_computing",
                          positions=str(prefix + done), partition_index=index,
                          sample_unix_ms=wall_ms, **scope, **rates, **self.audit_result_scope(results))
                if complete:
                    remember_completed(index)
                    prefix += width
                    index += 1
                    last_done = 0

        thread = Thread(target=poll, daemon=True)
        thread.start()
        completed = False
        try:
            yield
            completed = True
        finally:
            stop.set()
            thread.join()
            step["state"] = "computed" if completed else "interrupted"
            if completed:
                for index in range(len(partitions)):
                    remember_completed(index)
                self.emit("Light Miner audit calculation finished", phase="audit_computed",
                          positions=scope["positions_total"], **scope, **self.audit_result_scope(results))
                # Alex, 14 Dec 2026: an audit finished while a ticket is searched was shown live but saved only at the
                # next ticket's start, so a restart brought the ticket back without its audit bars. Save it now.
                if self.rails_work is not None and self.frame:
                    self.retain_audit_rails(self.rails_work, self.frame)
            else:
                self.emit("Light Miner audit calculation interrupted", phase="audit_closed",
                          work_role="audit", request_id=request, ticket_id=audit_id)

    @contextmanager
    def monitor(self, job):
        native = hash_text(job["ticket_id"])
        if (not self.frame or self.frame["ticket_id"] != bytes.fromhex(native)[::-1].hex()
                or self.frame["start"] != job["start"] or self.frame["end"] != job["end"]):
            yield
            return
        folder = self.state / "tickets" / native
        width = decimal(self.frame["positions_total"])
        epoch = monotonic_ns()
        stop = Event()
        prepare, check, take_audits = self.pending_preparation or (None, None, None)

        def poll():
            nonlocal prepare, check, take_audits
            last_sample, last_positions = epoch, 0
            sample_interval = 0.25
            while not stop.wait(sample_interval):
                row = self.sample(folder, native, epoch)
                if row is None:
                    continue
                packet, stamp, wall_ms = row
                if (packet.get("phase") != "SEARCHING" or type(packet.get("native_pid")) is not int
                        or packet["native_pid"] <= 0 or stamp <= last_sample):
                    continue
                try:
                    done = decimal(packet.get("positions"))
                except (ValueError, TypeError):
                    continue
                if not last_positions <= done <= width:
                    continue
                last_positions, last_sample = done, stamp
                self.measurements = self.native_measurements(folder, packet)
                rate = self.measurements.get("eta_rate") or self.measurements.get("average_rate")
                remaining = (width - done) / rate if rate else float("inf")
                if take_audits is not None and remaining <= AUDITS_AHEAD_SECONDS:
                    early, take_audits = take_audits, None
                    try:
                        early()
                    except Exception:
                        pass  # a head start only, as below
                if prepare is not None and remaining <= 20:
                    # Authorize the next ticket and take its first audit while CUDA is still searching: an Internet
                    # round trip, then the yes of the audit's owner (10 s at most) come before the ticket ends.
                    early, prepare = prepare, None
                    try:
                        early()
                    except Exception:
                        # An early preparation is only a head start: the ticket cycle prepares
                        # after the search when nothing is queued. A failure here must not stop
                        # this thread, or the progress display freezes until the ticket ends.
                        pass
                if check is not None:
                    if remaining <= 0.8:
                        early, check = check, None
                        try:
                            early()
                        except Exception:
                            pass
                        sample_interval = 0.25
                    elif remaining <= 2:
                        sample_interval = 0.05
                    else:
                        sample_interval = 0.25
                self.emit("Light Miner calculating the ticket", phase="computing", positions=str(done),
                          sample_unix_ms=wall_ms, audit_service=self.audit_service(
                              number=self.frame.get("ticket_number", ""), width=str(width)),
                          **self.measurements, **self.frame)

        thread = Thread(target=poll, daemon=True)
        thread.start()
        try:
            yield
        finally:
            stop.set()
            thread.join()
            row = self.sample(folder, native, epoch)
            if row is not None:
                packet, _, _ = row
                try:
                    if packet.get("phase") == "COMPUTED" and decimal(packet.get("positions")) == width:
                        duration = decimal(packet.get("compute_time_ns"))
                        if duration > 0:
                            self.computed_seconds = duration / 1_000_000_000
                        self.measurements = self.native_measurements(folder, packet)
                        self.observe_completed_timing(packet, native)
                except (ValueError, TypeError):
                    pass
