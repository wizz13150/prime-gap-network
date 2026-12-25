"""One bounded, off-lane archive worker; disk state is the recovery queue."""
from collections import deque
from contextlib import contextmanager
from pathlib import Path
import threading
import time

from horizon_ticket_archive import compact, compact_batch, retire_completed_owner_output


class ArchiveLane:
    capacity = 8
    # Windows refuses to delete a file another thread still reads: the index of a ticket is read once more while its
    # report is sealed, just when this lane removes it. The archive is already written then, only leftovers remain:
    # they are tried again, for about ten minutes, and said once if they are still held after that.
    retry_seconds = (5, 10, 20, 40, 80, 160, 300)
    retry_capacity = 64

    def __init__(self, root, notice, *, sweep_seconds=30):
        if sweep_seconds <= 0:
            raise ValueError("Positive archive maintenance interval required")
        self.root = Path(root).resolve()
        self.notice = notice
        self.sweep_seconds = sweep_seconds
        self.condition = threading.Condition()
        self.pending = deque()
        self.members = set()
        self.held = {}  # folder -> (tries made, time of the next one); used by the lane's own thread only
        self.foreground = {}
        self.working = None
        self.stopping = False
        self.thread = threading.Thread(target=self._run, name="completed-ticket-archive", daemon=True)
        self.thread.start()

    def offer(self, folder):
        # This method never opens a result, index or archive. The durable ticket
        # remains discoverable by the fair sweep if this small hint queue is full.
        folder = Path(folder)
        if (folder.parent != self.root / "tickets" or len(folder.name) != 64
                or any(c not in "0123456789abcdef" for c in folder.name)):
            raise ValueError("Archive hint must name an exact local ticket")
        with self.condition:
            if self.stopping:
                return False
            if folder not in self.members:
                if len(self.pending) >= self.capacity:
                    return False
                self.pending.append(folder)
                self.members.add(folder)
            self.condition.notify()
            return True

    @contextmanager
    def use_ticket(self, folder):
        """Reserve this ticket, without waiting for maintenance of other work."""
        with self.condition:
            self.condition.wait_for(lambda: self.working != folder)
            self.foreground[folder] = self.foreground.get(folder, 0) + 1
        try:
            yield
        finally:
            with self.condition:
                self.foreground[folder] -= 1
                if not self.foreground[folder]:
                    del self.foreground[folder]
                self.condition.notify_all()

    @contextmanager
    def _ticket_guard(self, folder):
        with self.condition:
            allowed = not self.stopping and folder not in self.foreground
            if allowed:
                self.working = folder
        try:
            yield allowed
        finally:
            if allowed:
                with self.condition:
                    self.working = None
                    self.condition.notify_all()

    def _hold(self, folder, error):
        """True when this ticket is only held open by a reader and will be tried again without a word."""
        if folder is None or getattr(error, "winerror", None) not in (5, 32, 33):  # denied, shared, locked
            return False
        tries = self.held.pop(folder, (0, 0))[0]
        if tries >= len(self.retry_seconds) or len(self.held) >= self.retry_capacity:
            return False  # the sweep still comes back to it
        self.held[folder] = tries + 1, time.monotonic() + self.retry_seconds[tries]
        return True

    def _report(self, error):
        try:
            text = str(error)
            if isinstance(getattr(error, "filename", None), (str, Path)):  # the name first: the end of a long path was cut
                text = f"{Path(error.filename).name}: {error.strerror} ({Path(error.filename).parent})"
            self.notice(dict(type="notice", message="Completed-ticket cleanup deferred: " + text[:300]))
        except Exception:
            # A failure to say it does not stop cleanup of already durable work.
            pass

    @staticmethod
    def _compact(folder):
        outcome = compact(folder)
        if outcome["compacted"]:
            for owner in folder.glob("native-owner-*"):
                if owner.is_dir():
                    retire_completed_owner_output(owner)
            return outcome.get('owner_tickets', [])
        return []

    def _offer_dependencies(self, folder, outcome):
        # A shared stream can live in another, already archived ticket folder.
        # Revisit it when a dependent archive commits instead of waiting for
        # a complete historical sweep. Full closure/ACK verification still applies.
        for ticket in outcome.get('owner_tickets', []):
            self.offer(self.root / 'tickets' / ticket)

    def _run(self):
        next_sweep = time.monotonic()
        catch_up, pass_reclaimed = True, 0
        while True:
            with self.condition:
                while True:
                    now = time.monotonic()
                    retry = min(self.held, key=lambda held: self.held[held][1], default=None)
                    wake = next_sweep if retry is None else min(next_sweep, self.held[retry][1])
                    if self.stopping or self.pending or now >= wake:
                        break
                    self.condition.wait(wake - now)
                if self.stopping:
                    return
                if self.pending:
                    folder = self.pending.popleft()
                else:
                    folder = retry if retry is not None and now >= self.held[retry][1] else None
            started, blamed = time.monotonic(), folder
            try:
                if folder is not None:
                    with self._ticket_guard(folder) as allowed:
                        if allowed:
                            owners = self._compact(folder) or []
                            self._offer_dependencies(folder, {'owner_tickets': owners})
                        self.held.pop(folder, None)
                    blamed = None  # what fails from here on is the sweep, not this ticket
                if time.monotonic() >= next_sweep:
                    # Catch up old work by elapsed I/O cost, not one historical
                    # directory per thirty seconds. The 10% duty wait below
                    # still charges enumeration, verification and filesystem work.
                    if (self.root / "tickets").is_dir():
                        result = compact_batch(self.root, limit=64, time_budget_seconds=.15,
                            _ticket_guard=self._ticket_guard, _on_compacted=self._offer_dependencies) or {}
                        pass_reclaimed += result.get('reclaimed_bytes', 0)
                        if result.get('wrapped'):
                            catch_up, pass_reclaimed = pass_reclaimed > 0, 0
                        if not result.get('visited'):
                            catch_up = False
                    next_sweep = time.monotonic() + (min(.25, self.sweep_seconds) if catch_up else self.sweep_seconds)
            except Exception as error:
                if not self._hold(blamed, error):
                    self._report(error)
                    next_sweep = time.monotonic() + self.sweep_seconds
            finally:
                with self.condition:
                    self.members.discard(folder)
                    # At most 10% maintenance duty after each operation. Waiting
                    # releases the lock; offers never wait for archive I/O.
                    self.condition.wait_for(lambda: self.stopping,
                                            timeout=9 * (time.monotonic() - started))

    def close(self):
        with self.condition:
            self.stopping = True
            self.condition.notify_all()
        self.thread.join(5)
        return not self.thread.is_alive()
