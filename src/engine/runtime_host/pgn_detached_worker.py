"""Windows controller drains one exact worker under explicit OS ownership.

Local file IPC only. The UI never owns the compute Job handle. No GPU API is
called here. A controller cannot be reused to run a second command.
"""

from pathlib import Path
import ctypes as C
import hashlib, json, os, subprocess, sys, threading, time, uuid

sys.path.insert(0, str(Path(__file__).resolve().parent))


PUBLICATION_GRACE_SECONDS = 5.0
MAX_OWNER_PUBLICATION_BYTES = 1024 * 1024


def _publication_busy(error):
    """A Windows sharing/access race is temporary; other I/O failures are not."""
    return isinstance(error, PermissionError) or getattr(error, "winerror", None) in (5, 32, 33)


def atomic(path, value):
    raw = json.dumps(value).encode("utf-8")
    if len(raw) > MAX_OWNER_PUBLICATION_BYTES:
        raise ValueError("Owner publication exceeds the 1 MiB control-file budget")
    path = Path(path)
    tmp = path.with_suffix(path.suffix + ".pending")
    with tmp.open("wb") as f:
        f.write(raw)
        f.flush()
        os.fsync(f.fileno())
    until = time.monotonic() + PUBLICATION_GRACE_SECONDS
    while True:
        try:
            os.replace(tmp, path)
            return
        except OSError as error:
            if not _publication_busy(error) or time.monotonic() >= until:
                raise
            # Retry only the exact fsynced receipt. Never relaunch a worker or
            # infer completion because a file is temporarily inaccessible.
            time.sleep(0.02)


def load(path):
    with Path(path).open("rb") as stream:
        raw = stream.read(MAX_OWNER_PUBLICATION_BYTES + 1)
    if len(raw) > MAX_OWNER_PUBLICATION_BYTES:
        raise ValueError("Owner publication exceeds the 1 MiB control-file budget")
    return json.loads(raw.decode("utf-8"))


def _load_publication(path):
    """Bounded blocking read for admission, outside the running UI poll."""
    until = time.monotonic() + PUBLICATION_GRACE_SECONDS
    while True:
        try:
            return load(path)
        except OSError as error:
            if not _publication_busy(error) or time.monotonic() >= until:
                raise
            time.sleep(0.02)


def boot_main(path):
    from pgn_owned import GpuLease, WindowsOwnedProcess, _kernel, _recorded_alive, image_hash

    path = Path(path).resolve()
    data = _load_publication(path)
    root = path.parent
    token = data["token"]
    if root.name != "native-owner-" + token:
        raise ValueError("Invalid one-shot owner identity")
    k, T = _kernel()
    inside = T.BOOL()
    k.IsProcessInJob.argtypes = [T.HANDLE, T.HANDLE, C.POINTER(T.BOOL)]
    k.IsProcessInJob.restype = T.BOOL
    k.GetCurrentProcess.restype = T.HANDLE
    if not k.IsProcessInJob(k.GetCurrentProcess(), None, C.byref(inside)):
        raise RuntimeError("Cannot determine the controller's enclosing Job; no worker launched")
    # An enclosing host may prohibit breakaway. WindowsOwnedProcess must still
    # assign the suspended compute child to our kill-on-close Job before any
    # launch commitment. Windows enforces both Jobs' limits; incompatible nesting
    # fails while the child remains suspended. If the host kills its whole Job,
    # the controller and nested child terminate together; committed checkpoints
    # remain the only resume authority.
    cmd = data["command"]
    stop = Path(cmd[cmd.index("--stop-file") + 1]).resolve()
    state = Path(cmd[cmd.index("--state") + 1]).resolve()
    if stop.parent != root.parent or state.parent != root.parent:
        raise ValueError("Worker control files must belong to its session")
    if image_hash(cmd[0]) != data["image_sha256"]:
        raise ValueError("Worker image changed before owner admission")
    process = None
    lease = None
    started = False
    orphan = False
    code = None
    failure = None
    copy_error = []
    reader = None
    output_info = {}

    def parent_alive():
        return _recorded_alive(k, T, data["parent"])

    try:
        lease = GpuLease(data["gpu_uuid"], data.get("registry_root")).acquire()
        process = WindowsOwnedProcess(cmd, data["environment"], lease, cwd=data.get("cwd"))
        from pgn_output_spool import Writer
        output_writer = Writer(root / "output", token)
        atomic(
            root / "ready.json",
            {
                "token": token,
                "pid": process.pid,
                "birth": process.birth,
                "owner_pid": os.getpid(),
                "controller_in_parent_job": bool(inside.value),
                "image_sha256": data["image_sha256"],
            },
        )
        # As long as the UI side lives: it commits the identity on the same disk, slow or not.
        while not (root / "resume.json").is_file():
            if not parent_alive():
                raise RuntimeError("UI closed before launch commitment; worker stayed suspended")
            if (root / "terminate.request").exists():
                raise RuntimeError("UI cancelled the suspended launch")
            time.sleep(0.01)
        request = _load_publication(root / "resume.json")
        if request["token"] != token:
            raise ValueError("Stale owner command")
        identity = Path(request["identity"]).resolve()
        if identity != root.parent / "native-owner-current.json":
            raise ValueError("Launch identity path escaped this session")
        process.commit_identity(identity)
        committed = _load_publication(identity)
        if committed.get("pid") != process.pid or str(committed.get("birth")) != process.birth:
            raise ValueError("Committed child identity changed")
        atomic(root / "committed-identity.json", committed)
        process.resume()
        started = True

        def copy_output():
            try:
                for line in process.stdout:
                    output_writer.append(line.encode("utf-8"))
                output_info["output_spool"] = output_writer.finish()
            except BaseException as error:
                copy_error.append(str(error))
                try:
                    output_info["output_spool"] = output_writer.finish()
                except BaseException as seal_error:
                    copy_error.append(str(seal_error))

        reader = threading.Thread(target=copy_output, name="PGN-worker-output")
        reader.start()
        while process.poll() is None:
            # When Horizon closes or crashes, the GPU
            # stops at once. No grace period; unfinished work is recomputed.
            # Output already written stays recoverable from the spool.
            if not parent_alive() and not orphan:
                orphan = True
                # Still name the stop request of the ticket in progress, so
                # recovery finds the right ticket, then end the worker now.
                from pgn_output_spool import bound_job_context
                current_context = bound_job_context(root, token)
                if current_context is not None:
                    stop = current_context['stop']
                stop.write_text("terminal closed: stopped at once\n", encoding="utf-8")
            if (
                orphan
                or (root / "terminate.request").exists()
                or copy_error
            ):
                process.terminate()
                break
            time.sleep(0.02)
        code = process.wait()
        reader.join(5)
        if reader.is_alive():
            raise RuntimeError("Native output did not drain")
        if copy_error:
            raise RuntimeError("Native output persistence: " + copy_error[0])
    except BaseException as error:
        failure = str(error)
        if process is not None and process.poll() is None:
            process.terminate()
    finally:
        closed = False
        try:
            if process is not None:
                process.close()
                closed = True
            elif lease is not None:
                lease.release()
                closed = True
        except BaseException as error:
            failure = (failure + "; " if failure else "") + str(error)
        result = {
            "token": token,
            "exit": code,
            "closed": closed,
            "started": started,
            "orphan": orphan,
            "error": failure,
            "image_sha256": data["image_sha256"],
            "checkpoint": str(state),
            "stdout": str(root / "stdout.log"),
        }
        result.update(output_info)
        if "output_spool" in result:
            from pgn_output_spool import seal_job
            result["schema"] = "PGN_OWNER_OUTPUT_V2"
            try:
                result["output_job"] = seal_job(root, token, cmd)
                if result['output_job'] is not None:
                    from pgn_output_spool import bound_job_context
                    current_context = bound_job_context(root, token)
                    if current_context is not None:
                        state = current_context['checkpoint']
                        result['checkpoint'] = str(state)
                        result['recovery_ticket_id'] = current_context['folder'].name
            except BaseException as error:
                result["error"] = "Output job seal: " + str(error)
        committed_file = root / "committed-identity.json"
        if committed_file.is_file():
            result["committed_identity_sha256"] = (
                hashlib.sha256(committed_file.read_bytes()).hexdigest().upper()
            )
        current_checkpoint_authorized = result.get('schema') != 'PGN_OWNER_OUTPUT_V2' or bool(result.get('recovery_ticket_id'))
        if current_checkpoint_authorized and state.is_file() and state.stat().st_size == 64:
            result["checkpoint_sha256"] = hashlib.sha256(state.read_bytes()).hexdigest().upper()
        elif not current_checkpoint_authorized:
            result['checkpoint'] = None
        atomic(root / "done.json", result)
        if orphan and current_checkpoint_authorized:
            recovery_folder = root.parent
            if result.get('recovery_ticket_id'):
                recovery_folder = root.parent.parent / result['recovery_ticket_id']
            atomic(recovery_folder / "native-owner-recovery.json", dict(result, owner_folder=root.name))
    return 0 if code == 0 and closed and failure is None else 1


class _Output:
    def __init__(self, owner):
        from pgn_output_spool import Reader
        self.owner = owner
        self.reader = Reader(owner.root / "output", lambda: (owner.root / "done.json").is_file())

    def __iter__(self):
        return self

    def __next__(self):
        return next(self.reader)

    @property
    def position(self):
        return self.reader.position

    def acknowledge(self, offset):
        return self.reader.acknowledge(self.owner.token, offset)

    def close(self):
        self.reader.close()


class DetachedWindowsProcess:
    def __init__(self, command, environment, gpu_uuid, cwd=None, registry_root=None):
        from pgn_owned import _kernel, windows_birth, image_hash

        self.command = list(map(str, command))
        self.returncode = None
        self._done_result = None
        self._publication_error_since = None
        self._completion_lock = threading.RLock()
        self._handle = None
        self.resumed = False
        self.k, self.T = _kernel()
        self.k.GetCurrentProcess.restype = self.T.HANDLE
        parent = {
            "pid": os.getpid(),
            "birth": windows_birth(self.k, self.T, self.k.GetCurrentProcess()),
        }
        token = uuid.uuid4().hex
        folder = Path(self.command[self.command.index("--state") + 1]).resolve().parent
        self.root = folder / ("native-owner-" + token)
        self.root.mkdir(exist_ok=False)
        data = {
            "token": token,
            "parent": parent,
            "command": self.command,
            "environment": dict(environment),
            "gpu_uuid": gpu_uuid,
            "registry_root": str(registry_root) if registry_root else None,
            "cwd": str(cwd) if cwd else None,
            "image_sha256": image_hash(self.command[0]),
        }
        self.image_sha256 = data["image_sha256"]
        self.token = token
        bootstrap = self.root / "bootstrap.json"
        atomic(bootstrap, data)
        env = dict(os.environ)
        env["PGN_PRIVATE_OWNER_BOOTSTRAP"] = str(bootstrap)
        entry = (
            [sys.executable]
            if getattr(sys, "frozen", False)
            else [sys.executable, "-I", "-X", "utf8", str(Path(__file__).resolve()), str(bootstrap)]
        )
        with (
            (self.root / "controller.stdout").open("xb") as out,
            (self.root / "controller.stderr").open("xb") as err,
        ):
            options = dict(stdin=subprocess.DEVNULL, stdout=out, stderr=err,
                           env=env, close_fds=True)
            try:
                if os.environ.get("PGN_HORIZON_JOB") == "1":
                    # Inside Horizon's kill-on-close job the controller
                    # stays in it, so a Horizon crash ends it and its GPU child
                    # at once (src/app/horizon_child_job.h).
                    self.controller = subprocess.Popen(
                        entry, creationflags=0x8 | 0x200, **options)
                    self.controller_job_mode = "horizon-job"
                else:
                    self.controller = subprocess.Popen(
                        entry, creationflags=0x01000000 | 0x8 | 0x200, **options)
                    self.controller_job_mode = "breakaway"
            except OSError as error:
                # Task Scheduler and other process hosts can forbid breakaway.
                # Inherit their limits instead. The compute child still starts
                # suspended and must enter our own kill-on-close nested Job.
                # Never retry a general access error outside an enclosing Job.
                in_job = self.T.BOOL()
                if (getattr(error, "winerror", None) != 5 or
                    not self.k.IsProcessInJob(self.k.GetCurrentProcess(), None,
                                             C.byref(in_job)) or not in_job.value):
                    raise
                self.controller = subprocess.Popen(entry, creationflags=0x8 | 0x200, **options)
                self.controller_job_mode = "inherited-parent-job"
        try:
            self._await_ready()
        except BaseException:
            # Its Job closes with it: the suspended child ends and the card is free for the next launch.
            self.controller.kill()
            try:
                self.controller.wait(5)
            except subprocess.TimeoutExpired:
                pass
            raise

    def _await_ready(self):
        """No fixed delay (WIZZ, 24 Dec 2026: a busy disk, a launch given up after 30 s). A controller that still
        starts reads no request and keeps the card: another launch is refused, so this one waits while it lives."""
        from pgn_owned import windows_birth

        while not (self.root / "ready.json").is_file():
            if self.controller.poll() is not None or (self.root / "done.json").is_file():
                error = (
                    _load_publication(self.root / "done.json").get("error")
                    if (self.root / "done.json").exists()
                    else (self.root / "controller.stderr").read_text(errors="replace")[-4000:]
                )
                raise RuntimeError("GPU owner admission failed: " + str(error))
            time.sleep(0.01)
        ready = _load_publication(self.root / "ready.json")
        assert ready["token"] == self.token and ready["image_sha256"] == self.image_sha256
        self.pid = int(ready["pid"])
        self.birth = str(ready["birth"])
        self._handle = self.k.OpenProcess(0x100000 | 0x1000, False, self.pid)
        if not self._handle or windows_birth(self.k, self.T, self._handle) != self.birth:
            raise RuntimeError("Detached worker birth identity changed")
        self.stdout = _Output(self)

    def commit_identity(self, path):
        self.identity = str(Path(path).resolve())

    def bind_output(self, path, sequence, nonce, command):
        from pgn_output_spool import commit_job
        return commit_job(self.root, self.token, nonce, sequence, command, self.stdout.position, path)

    def dispatch_output(self, binding):
        from pgn_output_spool import dispatch_job
        dispatch_job(self.root, binding)

    def acknowledge_output(self, end_offset):
        return self.stdout.acknowledge(end_offset)

    def resume(self):
        if self.resumed:
            raise RuntimeError("Worker may be resumed only once")
        atomic(self.root / "resume.json", {"token": self.token, "identity": self.identity})
        self.resumed = True

    def _pending_publication(self, error):
        now = time.monotonic()
        if self._publication_error_since is None:
            self._publication_error_since = now
        if now - self._publication_error_since >= PUBLICATION_GRACE_SECONDS:
            raise RuntimeError(
                "Detached owner completion remains unreadable; closure is unconfirmed: " + str(error)
            ) from error
        return None

    def poll(self):
        # The UI and the lifetime watcher both poll. Admission, temporary-error
        # timing and publication caching form one indivisible state transition.
        with self._completion_lock:
            return self._poll_completion()

    def _poll_completion(self):
        if self.returncode is not None:
            return self.returncode
        p = self.root / "done.json"
        try:
            result = load(p)
        except FileNotFoundError as error:
            # Absence is normal while the owner is alive. Once it exits, its
            # exact final receipt is still required; never invent an exit code.
            if self.controller.poll() is None:
                return None
            return self._pending_publication(error)
        except OSError as error:
            if not _publication_busy(error):
                raise
            return self._pending_publication(error)
        if result["token"] != self.token:
            raise RuntimeError("Detached owner response identity changed")
        if result.get("image_sha256") != self.image_sha256:
            raise RuntimeError("Detached owner image response changed")
        healthy = (
            result.get("closed") is True
            and result.get("started") is True
            and result.get("error") is None
        )
        self._done_result = result
        self._publication_error_since = None
        self.returncode = result["exit"] if healthy and type(result.get("exit")) is int else 1
        return self.returncode

    def wait(self, timeout=None):
        until = time.monotonic() + timeout if timeout is not None else None
        while self.poll() is None:
            if until is not None and time.monotonic() > until:
                raise subprocess.TimeoutExpired(self.command, timeout)
            time.sleep(0.01)
        return self.returncode

    def terminate(self):
        (self.root / "terminate.request").write_text("terminate exact owned worker\n")

    kill = terminate

    def close(self, force=False):
        try:
            if force or self.poll() is None:
                self.terminate()
            self.wait(15)
            # poll()/wait() already authenticated this immutable one-shot
            # receipt. Reopening it introduced another needless sharing race.
            result = self._done_result
            self.controller.wait(5)
        finally:
            if self._handle:
                self.k.CloseHandle(self._handle)
                self._handle = None
            self.stdout.close()
        if not result["closed"]:
            raise RuntimeError("Detached owner closure not observed; lease remains retained")
        if result.get("error") is not None:
            raise RuntimeError("Detached owner failed: " + str(result["error"]))


if __name__ == "__main__":
    raise SystemExit(boot_main(sys.argv[1]))
