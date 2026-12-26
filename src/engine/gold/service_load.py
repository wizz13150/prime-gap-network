"""How busy this full node is: its places in use, its refusals by cause, the exchanges it served.

Network index, Beta 136 (etat-de-l-art/indice-reseau.md, step 1). One counter per engine, fed at the refusal
points that already exist (light_frames, the gateway pool, the route refusals of loopback_http), and for each
operation answered, at the one point HTTP, Light frames and native Work share (loopback_http.work_operation_result):
a refused exchange is never also counted as served. Counting never changes an answer: each call only adds one to a box.

The refusal causes are classed once, here (CAUSES), and nowhere else:
  saturation  the node had no room: a place, a slot or its request pool was full. Only these count as congestion.
  temporary   the node has room, but this question cannot be answered now (a report not admitted at this head yet,
              Core busy). The refusals of 10 to 12 December 2026 ("20 refused in 10 min" for a node answering in
              under 0.1 s) were of this kind: they never count as congestion.
  quota       a limit against abuse, not a lack of room (a door's quota of owners without proven work).
A cause missing from the table is counted as "unclassified", never as saturation.

Windows are minutes of the injected clock: the last minute, the last 10 minutes and the last hour, plus the busiest
minute served without a saturation refusal over 24 hours. Memory is fixed (1440 small rows at most).
"""

from collections import OrderedDict
import logging
from threading import Lock, Thread
from time import gmtime, monotonic, strftime

SATURATION, TEMPORARY, QUOTA = "saturation", "temporary", "quota"
CAUSES = {
    "light_places_full": SATURATION,      # light_frames: every Light Miner place taken
    "work_queue_full": SATURATION,        # light_frames: Light Miner slots or held answer bytes full
    "gateway_pool_full": SATURATION,      # the gateway's request pool (work_overloaded, or a TLS request closed)
    "light_door_full": QUOTA,             # relay_self_reservations: owners without proven work, per door
    "identity_card_limit": QUOTA,         # relay_self_reservations: a fifth GPU of one identity
    "identity_place_held": QUOTA,         # its place is mined by another computer of the identity
    "self_reservation_not_admitted": TEMPORARY,
    "issuer_work_window_unavailable": TEMPORARY,   # no free range in the window at this head: asked again later
    "core_observation_unavailable": TEMPORARY,
}
CLASSES = (SATURATION, TEMPORARY, QUOTA, "unclassified")
SATURATED_MINUTES = 3   # minutes with a saturation refusal, among the last 10, that make the node "saturated"
_DAY = 1440
SAID_SECONDS = 600.0     # one line at most in the gateway log for the requests that found no room


def cause_class(cause):
    return CAUSES.get(cause, "unclassified")


class _Minute:
    __slots__ = ("served", "refused")

    def __init__(self):
        self.served, self.refused = 0, dict.fromkeys(CLASSES, 0)


class ServiceLoad:
    """The counters of one full node. places() reads the places in use when asked, from the given readers."""

    def __init__(self, *, clock=monotonic):
        self.clock = clock
        self._lock = Lock()
        self._minutes = OrderedDict()   # minute number -> _Minute, oldest first, 24 h at most
        self._causes = {}               # cause -> [minute, count] of the last 10 minutes, for the details
        self._readers = {}              # kind -> () -> (used, maximum)
        self.running = dict             # () -> {operation: how many run now} (loopback_http.running_operations)
        self._said = float("-inf")

    # ------------------------------------------------------------ feeding
    def _minute(self):
        now = int(self.clock() // 60)
        row = self._minutes.get(now)
        if row is None:
            row = self._minutes[now] = _Minute()
            while self._minutes and next(iter(self._minutes)) <= now - _DAY:
                self._minutes.popitem(last=False)
        return now, row

    def refused(self, cause):
        """One refusal, by its named cause. Never raises."""
        with self._lock:
            now, row = self._minute()
            row.refused[cause_class(cause)] += 1
            seen = self._causes.setdefault(cause, OrderedDict())
            seen[now] = seen.get(now, 0) + 1
            while seen and next(iter(seen)) <= now - 10:
                seen.popitem(last=False)
            clock = self.clock()
            say = cause_class(cause) == SATURATION and clock - self._said >= SAID_SECONDS
            if say:
                self._said = clock
        if say:
            # Apart: the caller may hold the lock that places() needs, and a slow log never holds a Light Miner.
            try:
                Thread(target=self._say, args=(cause, self.running()), name="service-load-note", daemon=True).start()
            except RuntimeError:
                pass  # no thread left: the count stays, without its note

    def _say(self, cause, running):
        """What held the places when a request found none: 49 refusals after a restart (26 December 2026) had left
        a number on the screen and no trace of their cause."""
        try:
            busy = ", ".join("%s %d" % row for row in sorted(running.items(), key=lambda row: (-row[1], row[0])))
            places = ", ".join("%s %d of %d" % (kind, *row) for kind, row in sorted(self.places().items()))
            logging.getLogger(__name__).warning("No room for a request at %s: %s; running now: %s; places taken: %s",
                                                strftime("%Y-%m-%d %H:%M:%SZ", gmtime()), cause, busy or "nothing",
                                                places or "unknown")
        except Exception:
            pass  # a diagnostic never changes an answer

    def served(self, count=1):
        """One exchange answered (a Light Miner's question, a Work peer's offer, an HTTP request)."""
        with self._lock:
            self._minute()[1].served += count

    def place(self, kind, reader):
        """Read the places of one kind with reader() -> (used, maximum); a reader that fails is left out."""
        self._readers[kind] = reader

    # ------------------------------------------------------------ reading
    def places(self, only=None):
        out = {}
        for kind, reader in list(self._readers.items()):
            if only is not None and kind != only:
                continue
            try:
                used, maximum = reader()
            except Exception:
                continue
            if type(used) is int and type(maximum) is int and 0 <= used <= maximum and maximum > 0:
                out[kind] = [used, maximum]
        return out

    def snapshot(self):
        """The counters now, as plain numbers (what node_load announces)."""
        with self._lock:
            now, _ = self._minute()
            rows = self._minutes
            last = [rows.get(m) for m in range(now - 9, now + 1)]
            refused = dict.fromkeys(CLASSES, 0)
            for row in last:
                if row is not None:
                    for key, value in row.refused.items():
                        refused[key] += value
            hot = [m for m, row in zip(range(now - 9, now + 1), last) if row is not None and row.refused[SATURATION]]
            # How long the node has been refusing for lack of room, in seconds of this clock (the clock is monotonic:
            # node_load turns it into a Unix time).
            saturated_for = int(self.clock() - hot[0] * 60) if len(hot) >= SATURATED_MINUTES else None
            previous = rows.get(now - 1)
            hour = sum(row.served for m, row in rows.items() if now - 60 <= m < now)
            peak = max((row.served for m, row in rows.items() if m < now and not row.refused[SATURATION]), default=0)
            causes = {cause: sum(seen.values()) for cause, seen in self._causes.items()
                      if any(m > now - 10 for m in seen)}
        return {"refused": refused, "causes": causes, "served_last_minute": 0 if previous is None else previous.served,
                "served_last_hour": hour, "peak_minute_24h": peak, "saturated_for": saturated_for}


def semaphore_in_use(semaphore, size):
    """Places taken in a BoundedSemaphore of this size (its free count is private to the threading module)."""
    free = getattr(semaphore, "_value", None)
    if type(free) is not int:
        raise ValueError("Unreadable semaphore")
    return size - free, size
