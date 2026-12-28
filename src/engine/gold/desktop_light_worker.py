"""Owned Light Miner process for the private Horizon preview."""

import argparse
from contextlib import nullcontext
import json
import os
from pathlib import Path
from random import uniform
import re
import sqlite3
import subprocess
import sys
import threading
from time import monotonic, sleep, time
from traceback import extract_tb

from autonomous_native import autonomous_auditor, autonomous_reports
from autonomous_rounds import audit_outranked
from compact_audit_worker import CompactAuditHandoff
from gold_plan_signer import GoldPlanSigner
from light_ticket_cycle import DrainComplete, LightTicketCycle, TicketHourOver, TicketTaken, WorkerInterrupted
from light_owned_progress import OwnedTicketProgress
from horizon_gold_proof import proof_builder_for
from horizon_gold_candidates import retain_gold_candidates
from light_audit_cycle import LightAuditCycle, ResidentGenesisAudits, run_genesis_audits, run_planned_audit
from light_audit_handoff import LightAuditHandoff
from light_work_client import (LightWorkClient, WorkConnectionError, WorkHeadChanged, WorkNotAssigned,
                               WorkServiceUnavailable, work_service_reason)
from light_wallet_worker import Wallet, run_wallet
from pgn_native_contract import OPENCL_ARCHITECTURE, TURING_ARCHITECTURE, opencl_identity
from pgn_session import SessionControllerBusy, SessionControllerLock, atomic_bytes
from ticket_intent import early_ticket_challenge

ADMISSION_REFUSED_EXIT = 78


def program(path):
    return path.with_suffix(".exe") if os.name == "nt" else path


def engine_admission_refusal(engine, bundle, gpu, architecture, *, deadline_seconds=None, preflight=None):
    from horizon_gpu_qualification import SUITE_TIMEOUT_SECONDS

    unavailable = "The engine admission check could not be completed"
    command = [engine, "--check-admission", "--bundle", bundle,
               "--gpu", gpu, "--architecture", str(architecture)]
    if deadline_seconds is not None:
        command.extend(["--deadline-seconds", str(deadline_seconds)])
    try:
        result = subprocess.run(command, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                                stderr=subprocess.DEVNULL, timeout=SUITE_TIMEOUT_SECONDS + 30,
                                creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
        event = json.loads(result.stdout)
    except (OSError, ValueError, subprocess.SubprocessError):
        return unavailable
    if isinstance(event, dict):
        message = event.get("message")
        if result.returncode != 0 and event.get("type") == "error" and isinstance(message, str) and message:
            return message
        if (architecture in (OPENCL_ARCHITECTURE, TURING_ARCHITECTURE) and result.returncode == 0
                and event.get("type") == "installation" and event.get("verified") is True):
            if preflight is not None:
                binding = event.get("gpu_preflight")
                if (not isinstance(binding, dict) or binding.get("gpu") != gpu
                        or binding.get("architecture") != architecture):
                    return unavailable
                preflight.update(binding)
            return None
    return unavailable


def stop_engine(engine):
    """Stop the engine in the middle of a ticket; the next job starts a fresh one."""
    try:
        engine.stdin.close()
    except OSError:
        pass
    engine.terminate()
    try:
        engine.wait(timeout=5)
    except subprocess.TimeoutExpired:
        engine.kill()
        engine.wait(timeout=5)


def wait_for_engine_result(result, engine, command, stopping, hour_ends=None, clock=monotonic, taken=None):
    """Wait for a ticket's report. Once the issuer has given the ticket back, or another miner turns out to
    have reserved it first (taken), the work is lost: stop."""
    # The engine publishes this file atomically after closing the completed native checkpoint.
    while not result.is_file():
        code = engine.poll()
        if code is not None:
            if stopping.is_set():
                raise WorkerInterrupted
            raise subprocess.CalledProcessError(code, command)
        if hour_ends is not None and clock() >= hour_ends:
            stop_engine(engine)
            raise TicketHourOver("The ticket went back to the pool after its hour. Asking for a new ticket")
        if taken is not None and taken.is_set():
            stop_engine(engine)
            if result.is_file():
                return  # Finished while it was being stopped: a complete report is never thrown away.
            raise TicketTaken("Another miner reserved this ticket first")
        sleep(0.05)


_output = threading.Lock()


def work_identity(work_wallet, client, profile, announce):
    """The protected key this worker signs with.

    On an issuer-free chain a Light Miner signs its own reservations: without a key it cannot ask for a
    single ticket. On its first start the key is created here, by the same local provider and in the same
    protected vault as the Wallet tab, and its address is shown with a reminder to back it up. This holds
    beside a full node too (Robert and WIZZ, 11 Dec 2026: on the new chain their miners stopped at once with
    "Set up the protected wallet", and no work of theirs left the node). An existing key is never replaced,
    and a worker bound to a profile never creates one.
    """
    identity = work_wallet.identity()
    if identity or profile or not client.signs_own_reservations:
        return identity
    identity = work_wallet.identity(create=True)
    announce(f"A protected wallet was created for this Light Miner · {identity['address']} · "
             "Back it up from Horizon's Wallet tab: the Gold it mines is paid to this address")
    return identity


def status(message, **packet):
    line = json.dumps({"schema": "PGN_LIGHT_WORKER_V1", "message": message, **packet})
    try:
        # Keep serialization failures distinct from a closed status stream.
        with _output:
            print(line, flush=True)
    except (OSError, ValueError):
        # The lifecycle channel still owns cancellation when the UI disappears.
        pass


def report_gateway_exchange(host, port, seconds, refused, route=None):
    """Tell Horizon how long one exchange with a full node took, or that it was refused.

    The route ("/v1/...") is written too, so the log shows which request repeats.
    """
    exchange = {"host": host, "port": port, "seconds": round(seconds, 3), "refused": refused}
    if isinstance(route, str) and route.startswith("/") and len(route) <= 64:
        exchange["route"] = route
    status("", gateway_exchange=exchange)


def store_worker_failure(state, error, *, retrying=False):
    # Keep the error and transport outcome without recording request or response bodies.
    frames = [{"file": Path(frame.filename).name, "function": frame.name, "line": frame.lineno}
              for frame in extract_tb(error.__traceback__, limit=-8)]
    failure = {"type": type(error).__name__, "frames": frames}
    if isinstance(error, WorkConnectionError) and error.observation is not None:
        failure["work_observation"] = error.observation
    if retrying:
        failure["retrying"] = True
    if isinstance(error, OSError) and error.errno is not None:
        failure["errno"] = error.errno
    if isinstance(error, subprocess.CalledProcessError):
        failure["returncode"] = error.returncode
    try:
        atomic_bytes(state / "supervisor" / "last-worker-failure.json",
                     (json.dumps(failure, separators=(",", ":")) + "\n").encode("utf-8"))
    except OSError:
        pass
    return failure


def record_worker_failure(state, error):
    failure = store_worker_failure(state, error)
    detail = str(error) if isinstance(error, WorkNotAssigned) else failure["type"]
    if isinstance(error, WorkServiceUnavailable):
        detail = work_service_reason(error)
    status(f"Light Miner needs attention · {detail}")


def read_object(path, maximum):
    with path.open("rb") as stream:
        raw = stream.read(maximum + 1)
    if not 0 < len(raw) <= maximum:
        raise ValueError("Private Light worker file has an invalid size")
    value = json.loads(raw)
    if type(value) is not dict:
        raise ValueError("Private Light worker expected an object")
    return value


def configured_gold_plan_signer(bundle, client, actor, sign, settings):
    path = bundle / "light" / "gold-plan-authority.json"
    profile = settings.get("gold_plan_authority")
    try:
        try:
            manifest = read_object(path, 512)
        except FileNotFoundError:
            return GoldPlanSigner(client, actor, sign, profile) if profile is not None else None
        if (set(manifest) != {"genesis", "first_range", "policy_sha256"}
                or manifest["genesis"] != client.genesis):
            raise ValueError("Gold plan authority is for a different network")
        packaged = {key: manifest[key] for key in ("first_range", "policy_sha256")}
        if profile is None:
            return GoldPlanSigner(client, actor, sign, packaged)
        if type(profile) is not dict or any(profile.get(key) != value for key, value in packaged.items()):
            raise ValueError("Gold plan authorities disagree")
        return GoldPlanSigner(client, actor, sign, profile)
    except (OSError, ValueError):
        sys.stderr.write("Automatic Gold plan approval disabled: invalid local authority\n")
        return None


def wait_for_work_network(client, stopping):
    delay = 1.0
    previous_reason = None
    while not stopping.is_set():
        try:
            observation = client.status()
            if observation["ready"]:
                return observation
            reason = "relay is not ready"
        except WorkHeadChanged:
            reason = "relay head changed"
        except WorkServiceUnavailable as error:
            reason = work_service_reason(error)
        if reason != previous_reason:
            status(f"Waiting for Gold Work · {reason} · retrying automatically")
            previous_reason = reason
        longest = client.longest_wait()
        stopping.wait(min(delay, longest) * uniform(0.85, 1.15))
        delay = min(longest, delay * 2)
    raise WorkerInterrupted


def wait_for_session_controller(supervisor, stopping):
    announced = False
    while not stopping.is_set():
        try:
            return SessionControllerLock(supervisor)
        except SessionControllerBusy:
            if not announced:
                status("Waiting for the previous Gold session to close")
                announced = True
            stopping.wait(0.5)
    return None


def main():
    if sys.argv[1:2] == ["--serve-gold"]:
        from gold_gateway_server import main as serve_gold
        code = serve_gold(sys.argv[2:])
        # The gateway has stopped serving (Horizon's stop, or its own restart once the Light Miner's key exists).
        # Its relay threads are daemons that can still be writing to the log: a normal interpreter shutdown then
        # aborts on the log's lock (benxy, 11 Dec 2026: "_enter_buffered_busy", SIGABRT, own_gateway_exit code 6),
        # and Horizon counts that restart as a failure. Every database write is its own transaction, so the
        # process ends here with its real code. The ready marker is flushed at
        # emission and logging.StreamHandler flushes completed records. A final
        # flush here could itself block behind a daemon holding the log lock.
        os._exit(code if type(code) is int else 1)
    if sys.argv[1:2] == ["--serve-light"]:
        from light_local_gateway import main as serve_light
        code = serve_light(sys.argv[2:])
        os._exit(code if type(code) is int else 1)  # its connections to full nodes are daemons, as above
    wallet = sys.argv[1:2] == ["--wallet"]
    parser = argparse.ArgumentParser()
    parser.add_argument("--wallet", action="store_true")
    parser.add_argument("--state-root", type=Path, required=True)
    parser.add_argument("--genesis", required=True)
    parser.add_argument("--bundle", type=Path, required=True)
    args = parser.parse_args()
    if wallet:
        return run_wallet(args.state_root, args.bundle, args.genesis)
    # Voie B (lot 144): one worker process per card under the same identity. The key stays in the state root;
    # each card above 0 keeps its tickets, reports and supervisor files in its own folder.
    worker_text = os.environ.get("PGN_HORIZON_LIGHT_WORKER", "0")
    if not re.fullmatch(r"[0-9]{1,2}", worker_text) or int(worker_text) >= 64:
        status("Light Miner needs attention · Invalid card number")
        return 1
    worker = int(worker_text)
    state = args.state_root if not worker else args.state_root / f"worker-{worker}"
    owner = None
    engine_pipe = None
    control_lock = threading.Lock()
    finished = False
    stopping = threading.Event()
    # "drain\n" on the control pipe: stop after the current ticket (Off menu). The ticket in hand is finished and
    # published, audits already taken are computed, nothing new is taken; "stop\n" or EOF still stops at once.
    draining = threading.Event()
    # Before the ticket loop starts there is no ticket in hand: "drain" then stops at once (Fable audit 2, finding 6).
    cycle_started = threading.Event()
    control_failed = threading.Event()
    try:
        profile = os.environ.get("PGN_HORIZON_LIGHT_PROFILE")
        if profile:
            settings = read_object(Path(profile), 4096)
            if settings.get("schema") != "PGN_PRIVATE_LIGHT_WORKER_PROFILE_V1":
                raise ValueError("Invalid Light Miner work profile")
            gpu, architecture = settings["gpu"], settings["architecture"]
        else:
            settings = {}
            gpu = os.environ.get("PGN_HORIZON_LIGHT_LOCAL_GPU", "")
            architecture = int(os.environ.get("PGN_HORIZON_LIGHT_LOCAL_ARCH", "0"))
        if type(architecture) is not int or not isinstance(gpu, str):
            raise ValueError("A locally selected native GPU is required")
        opencl = architecture == OPENCL_ARCHITECTURE and opencl_identity(gpu)
        cuda = architecture in (TURING_ARCHITECTURE, 86, 89, 120) and re.fullmatch(r"GPU-[0-9a-fA-F-]{36}", gpu)
        if not (opencl or cuda):
            raise ValueError("A locally selected native GPU is required")
        engine = program(args.bundle / "network" / "horizon-engine-host")
        gpu_preflight = {}
        if opencl or architecture == TURING_ARCHITECTURE:
            from gold_chain_rules import reserved_seconds

            refusal = engine_admission_refusal(
                engine, args.bundle, gpu, architecture,
                deadline_seconds=reserved_seconds(args.genesis, int(time())), preflight=gpu_preflight)
            if refusal:
                status(f"Light Miner needs attention · {refusal}")
                return ADMISSION_REFUSED_EXIT
        if not os.environ.get("PGN_HORIZON_LIGHT_ORIGIN"):
            status("Light Miner needs attention · The Gold gateway is not configured")
            return 1
        ca_file = os.environ.get("PGN_HORIZON_LIGHT_CA")
        bootstrap = json.loads(os.environ.get("PGN_HORIZON_VERIFIED_WORK_BOOTSTRAP", "null"))
        last_retry = None
        retry_lock = threading.Lock()

        def observe_work_retry(error):
            nonlocal last_retry
            observed = type(error), error.observation
            with retry_lock:
                if observed != last_retry:
                    store_worker_failure(state, error, retrying=True)
                    last_retry = observed

        client = LightWorkClient(os.environ["PGN_HORIZON_LIGHT_ORIGIN"], args.genesis,
                                 os.environ["PGN_HORIZON_LIGHT_PIN"],
                                 fallbacks=LightWorkClient.configured_fallbacks(settings.get("gateway_fallbacks", ())),
                                 owned_work=os.environ.get("PGN_HORIZON_OWNED_WORK_DISCOVERY") == "1",
                                 ca_file=ca_file, verified_bootstrap=bootstrap,
                                 observe_work_retry=observe_work_retry,
                                 observe_exchange=report_gateway_exchange)
        client.worker = worker
        client.card_root = args.state_root  # voie B: the sibling cards' computed ranges are read from here
        if ca_file:
            os.environ["SSL_CERT_FILE"] = ca_file
        signer = program(args.bundle / "light" / "pgn-light-key-provider")
        state.mkdir(parents=True, exist_ok=True)
        supervisor = state / "supervisor"
        supervisor.mkdir(exist_ok=True)
        pause = state / "pause.request"

        def read_control():
            # One command per line. "drain" (stop after the current ticket) keeps the pipe open; "stop" and any
            # other line, EOF, or 32 bytes without a line end stop at once (Fable audit 19 Dec 2026: "drain\nstop\n"
            # read in one piece must still stop).
            data = b""
            try:
                while True:
                    part = os.read(0, 32)
                    if not part:
                        break
                    data += part
                    stop_now = False
                    while b"\n" in data:
                        line, data = data.split(b"\n", 1)
                        if line == b"drain" and not cycle_started.is_set():
                            stop_now = True
                            break
                        if line == b"drain":
                            if not draining.is_set():
                                draining.set()
                                status("Light Miner stops after the current ticket")
                        else:
                            stop_now = True
                            break
                    if stop_now or len(data) >= 32:
                        break
            finally:
                with control_lock:
                    if not finished:
                        stopping.set()
                        if owner is not None:
                            try:
                                atomic_bytes(pause, b"stop\n")
                            except OSError:
                                control_failed.set()

        threading.Thread(target=read_control, daemon=True).start()
        owner = wait_for_session_controller(supervisor, stopping)
        with control_lock:
            if owner is None or stopping.is_set():
                return 0
            pause.unlink(missing_ok=True)

        work_wallet = Wallet(args.state_root, args.bundle, client.genesis)  # one identity for every card
        identity = work_identity(work_wallet, client, profile, status)
        if not identity:
            status("Light Miner needs attention · Set up the protected wallet from Horizon's Wallet tab")
            return 1
        script = identity["script"]
        if profile and script != settings["actor_script"]:
            raise ValueError("The protected work key does not match this profile")
        if not profile:
            settings = {"kind":"planned_ticket", "actor":identity["address"],
                        "round":0, "continuous":True}
        actor = settings["actor"]

        def local_sign(challenge):
            if stopping.is_set():
                raise WorkerInterrupted
            return work_wallet.sign_work(script, challenge)

        def local_verify(other_script, challenge, signature):
            data = f"{other_script}\n{challenge}\n{signature}\n".encode("ascii")
            result = subprocess.run([signer, "--verify-work"], input=data, timeout=15, capture_output=True,
                                    creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
            return result.returncode == 0

        progress = OwnedTicketProgress(state, read_object, status, client.genesis)
        continuous = settings.get("kind") == "planned_ticket" and settings.get("continuous") is True
        # The front end already reads live progress from the owned ticket status.
        engine_environment = dict(os.environ, PGN_ENGINE_QUIET_PROGRESS="1")
        if gpu_preflight:
            engine_environment["PGN_HORIZON_GPU_PREFLIGHT"] = json.dumps(gpu_preflight, separators=(",", ":"))

        def run_jobs(jobs, message, *, ticket=False, hour_ends=None, taken=None):
            nonlocal engine_pipe
            if not ticket:
                status(message)
            command = [engine, "--bundle", args.bundle, "--state-root", state,
                       "--gpu", gpu, "--architecture", str(architecture)]
            results = [state / "tickets" / job["ticket_id"] / "report.json" for job in jobs]
            work = "".join(json.dumps(job, separators=(",", ":")) + "\n" for job in jobs).encode("utf-8")
            monitor = progress.monitor(jobs[0]) if ticket else nullcontext()
            with monitor:
                if continuous:
                    for job, result in zip(jobs, results, strict=True):
                        if result.is_file():
                            continue
                        if stopping.is_set():
                            raise WorkerInterrupted
                        if engine_pipe is not None and engine_pipe.poll() is not None:
                            engine_pipe.stdin.close()
                            engine_pipe = None
                        if engine_pipe is None:
                            with (state / "native-worker.log").open("ab") as output:
                                engine_pipe = subprocess.Popen(command, stdin=subprocess.PIPE,
                                                               stdout=output, stderr=subprocess.STDOUT, env=engine_environment)
                        command_line = json.dumps(job, separators=(",", ":")) + "\n"
                        engine_pipe.stdin.write(command_line.encode("utf-8"))
                        engine_pipe.stdin.flush()
                        try:
                            # An audit stops too once another miner's search of it ranks first (19 Dec 2026).
                            wait_for_engine_result(result, engine_pipe, command, stopping,
                                                   hour_ends=hour_ends if ticket else None,
                                                   taken=taken if ticket else audit_outranked())
                        except (TicketHourOver, TicketTaken):
                            engine_pipe = None
                            raise
                else:
                    with (state / "native-worker.log").open("ab") as output:
                        subprocess.run(command, input=work,
                                       stdout=output, stderr=subprocess.STDOUT, env=engine_environment, check=True)
            if stopping.is_set() and any(not result.exists() for result in results):
                raise WorkerInterrupted
            reports = [read_object(result, 512000) for result in results]
            for job, result, report in zip(jobs, results, reports, strict=True):
                if "gold_target" in job:
                    catalogue = retain_gold_candidates(result.parent, report, job["gold_target"])
                    if catalogue is None:
                        status("Legacy report has no complete Gold catalogue; existing publication path retained")
            return reports

        context = dict(actor=actor, actor_script=script, sign=local_sign, state=state)
        try:
            kind = settings.get("kind", "ticket")
            if kind == "recovery_audit_offer":
                marker = read_object(state / "gold-pool-recovery.json", 1024)
                ticket = settings["recovery_ticket"]
                if marker != {"genesis": args.genesis, "actor": script, "ticket": ticket} or not ticket:
                    raise ValueError("The recovery report has no exact consumed authorization")
                network = wait_for_work_network(client, stopping)
                if network.get("archive_free_gold") is not True:
                    raise ValueError("The recovery report requires the Gold audit protocol")
                anchor, head, issued_round = settings["anchor"], network["head_hash"], settings["issuer_round"]
                if network.get("ticket_plan", {}).get("anchor") != anchor:
                    raise ValueError("The retained recovery ticket belongs to a different plan")
                proof = settings["assigned_ticket"]
                authorization = local_sign(early_ticket_challenge(args.genesis, anchor, issued_round, head, script))
                assignment = client.planned_work(anchor, script, issued_round, head, engine_contract=True,
                                                 assigned_ticket=proof, ticket_authorization=authorization)
                if assignment.get("request_id") != settings["request_id"] or assignment.get("assigned_ticket") != proof:
                    raise ValueError("The relay did not return the original signed recovery ticket")
                count_helper = program(args.bundle / "light" / "pgn-count-proof")
                builder = proof_builder_for(args.bundle)
                if not count_helper.is_file() or not builder.is_file():
                    raise ValueError("The recovery report requires its verified native proof helpers")
                cycle = LightTicketCycle(client, **context, verify=local_verify, count_proof_helper=count_helper)
                handoff = CompactAuditHandoff(cycle, None, local_verify, status, worker_device=gpu, detailed_status=True)
                cycle.stage_recovery_report(anchor, assignment, ticket, settings["report_root"], builder, handoff)
                status("Recovery report submitted for audit")
            elif kind == "planned_ticket":
                count_helper = Path(args.bundle) / "light" / ("pgn-count-proof.exe" if os.name == "nt" else "pgn-count-proof")
                cycle = LightTicketCycle(client, **context, observe=progress.announce,
                                         count_proof_helper=count_helper if count_helper.is_file() else None,
                                         verify=local_verify, **autonomous_reports(args.genesis, state),
                                         on_publication_wait=status,
                                         on_unassigned=lambda reason: status(f"Waiting for a Gold ticket · {reason}"))
                def compute(job):
                    return run_jobs((job,), "Light Miner calculating the planned ticket", ticket=True,
                                    hour_ends=cycle.ticket_hour_ends, taken=cycle.ticket_taken)[0]

                network = wait_for_work_network(client, stopping) if continuous else client.status()
                block_only = network.get("archive_free_gold") is True
                if not profile:
                    if not block_only or "ticket_plan" not in network:
                        raise ValueError("The selected network does not supply Gold ticket plans")
                    settings["anchor"] = network["ticket_plan"]["anchor"]
                publish_report = None
                compact_audits = None
                if block_only:
                    builder = proof_builder_for(args.bundle)
                    if not builder.is_file():
                        raise ValueError("The Gold-only runtime needs its local proof builder")
                    compact_audits = CompactAuditHandoff(
                        cycle, lambda jobs: run_jobs(jobs,"Light Miner calculating a Gold audit"),
                        local_verify, status, observe=progress.monitor_audit,
                        auditors=settings.get("gold_auditors") or (),
                        rosette_builder=builder if network.get("gold_rosettes") is True else None,
                        worker_device=gpu, detailed_status=True,
                        autonomous=autonomous_auditor(args.genesis, state),
                    )
                    publication_lock = threading.Lock()

                    def publish_report(anchor, round_index, work, root, *, announce=True):
                        with publication_lock:
                            for attempt in range(2):
                                try:
                                    receipt = cycle.publish_compact(anchor, round_index, work, root, builder=builder,
                                                                    audit_handoff=compact_audits,announce=announce)
                                    break
                                except WorkHeadChanged:
                                    if attempt == 1:
                                        raise
                        if receipt.get("accepted") is True:
                            status("Gold accepted by the network", height=receipt["height"], block=receipt["block"])
                        elif receipt.get("gold_proof_needs_attention") is True:
                            status("Report staged. Gold proof needs attention.",
                                   detail={"error": "RuntimeError", "text": receipt.get("gold_proof_error") or ""})
                        return receipt

                if continuous:
                    auditors = settings.get("gold_auditors")
                    releases = None
                    audit_handoff = compact_audits
                    observe_plan = None
                    if block_only:
                        releases = threading.Thread(target=cycle.run_audited_gold_followups,
                            args=(stopping, builder, publication_lock), kwargs={
                                "audit_handoff": compact_audits,
                                "on_accept": lambda receipt: status("Gold accepted by the network",
                                    height=receipt["height"], block=receipt["block"]),
                                "on_failure": lambda: status("Gold follow-up needs attention. The original report is retained."),
                            }, daemon=True)
                        releases.start()
                    renewal = (configured_gold_plan_signer(args.bundle, client, script, local_sign, settings)
                               if block_only else None)
                    if renewal is not None:
                        renewal_lock = threading.Lock()

                        def observe_plan(plan_status):
                            if not plan_status.get("gold_plan_renewal") or not renewal_lock.acquire(blocking=False):
                                return

                            def send_vote():
                                try:
                                    if not stopping.is_set():
                                        renewal.submit(plan_status)
                                except WorkerInterrupted:
                                    pass
                                except (ValueError, OSError, WorkConnectionError, subprocess.SubprocessError):
                                    sys.stderr.write("Gold plan approval could not be staged at the observed head\n")
                                finally:
                                    renewal_lock.release()

                            threading.Thread(target=send_vote, daemon=True).start()
                    if not block_only and auditors is not None:
                        if (settings["anchor"] != args.genesis or type(auditors) is not list or len(auditors) != 2
                                or any(type(value) is not str or not re.fullmatch(r"0014[0-9a-f]{40}", value)
                                       for value in auditors) or len({script, *auditors}) != 3):
                            raise ValueError("Gold release requires two locally assigned auditor scripts")

                        def release_reports():
                            try:
                                builder = proof_builder_for(args.bundle)
                                if not builder.is_file():
                                    status("Gold publication needs the local proof builder")
                                    builder = None
                                cycle.run_genesis_releases(stopping, auditors, local_verify, builder=builder,
                                    on_gold=lambda receipt: status("Gold accepted by the network", height=receipt["height"],
                                                                   block=receipt["block"]))
                            except WorkerInterrupted:
                                pass
                            except (LookupError, OSError, TypeError, ValueError, WorkConnectionError,
                                    subprocess.SubprocessError):
                                if not stopping.is_set():
                                    status("Gold report opening needs attention")

                        releases = threading.Thread(target=release_reports, daemon=True)
                        releases.start()
                        if settings.get("paired_audit_handoff") is True:
                            audit_handoff = LightAuditHandoff(
                                state, client, script, auditors, run_jobs, status, observe=progress.monitor_audit,
                            )
                    # An assigned audit belongs to this signer regardless of
                    # whether this miner can open its own reports for auditors.
                    if not block_only and audit_handoff is None and settings["anchor"] == args.genesis:
                        audit_handoff = ResidentGenesisAudits(
                            client, context, lambda jobs: run_jobs(jobs, "Light Miner calculating a Gold audit"), status,
                            observe=progress.monitor_audit,
                        )
                    try:
                        options = dict(audit_handoff=audit_handoff, publish_report=publish_report)
                        cycle.draining = draining.is_set
                        cycle_started.set()
                        if block_only:
                            cycle.stream_gold_plans(settings["anchor"], settings["round"], compute, stopping.is_set,
                                                    observe_plan=observe_plan,
                                                    prepare_during_search=progress.prepare_before_search_finishes,
                                                    **options)
                        else:
                            try:
                                cycle.stream_planned(settings["anchor"], settings["round"], compute, stopping.is_set,
                                                     **options)
                            except DrainComplete:
                                pass  # stopped after the ticket in hand: a normal end (Fable audit 5, C)
                    finally:
                        if releases is not None:
                            stopping.set()
                            releases.join(timeout=18)
                elif not stopping.is_set():
                    if publish_report is None:
                        cycle.stage_planned(settings["anchor"], settings["round"], compute)
                    else:
                        assignment = client.observe_planned_work(settings["anchor"], script, settings["round"],
                                                                 engine_contract=True)
                        work, root = cycle.compute_planned(assignment, compute)
                        publish_report(settings["anchor"], settings["round"], work, root)
                    status("Light Miner report received by the full node")
            elif kind == "planned_audit" and client.status().get("archive_free_gold") is True:
                cycle = LightTicketCycle(client, **context)
                handoff = CompactAuditHandoff(cycle,lambda jobs:run_jobs(jobs,"Light Miner calculating a Gold audit"),
                                              local_verify,status,observe=progress.monitor_audit,worker_device=gpu,
                                              detailed_status=True,
                                              autonomous=autonomous_auditor(args.genesis, state))
                while not stopping.is_set():
                    assignment = handoff.prepare_until(stopping.is_set)
                    if assignment is not None:
                        handoff.compute(assignment)
            elif kind == "planned_audit" and settings["anchor"] == args.genesis and "batch_anchor" not in settings:
                run_genesis_audits(client, context=context, stopping=stopping,
                                   run_jobs=lambda jobs: run_jobs(jobs, "Light Miner calculating a Gold audit"),
                                   report=lambda phase: status("Gold audit committed" if phase == "committed"
                                                               else "Gold audit answer delivered"),
                                   observe=progress.monitor_audit)
            elif kind == "planned_audit":
                report_actor = settings["report_actor_script"]
                slot = settings["slot"]
                if script == report_actor or type(slot) is not int or slot not in (0, 1):
                    raise ValueError("A planned audit requires an independent actor and exact slot")
                def observe_audit():
                    return client.observe_planned_work(settings["anchor"], report_actor, settings["round"],
                                                       batch_anchor=settings["batch_anchor"], engine_contract=True)

                if run_planned_audit(observe_audit, lambda jobs: run_jobs(jobs, "Light Miner calculating the planned audit"),
                                     stopping.is_set, context=dict(context, client=client), slot=slot,
                                     batch_anchor=settings["batch_anchor"]):
                    status("Light Miner planned audit commitment signed")
            elif kind == "ticket":
                request = settings["request_id"]
                cycle = LightTicketCycle(client, **context, observe=progress.announce)
                if cycle.outbox.first() is None and not stopping.is_set():
                    cycle.compute(request, lambda job: run_jobs((job,), "Light Miner calculating the assigned ticket",
                                                               ticket=True)[0])
                if not stopping.is_set() and cycle.publish_next() is not None:
                    status("Light Miner report accepted by the network")
            elif settings["kind"] == "report_opening":
                request = settings["request_id"]
                cycle = LightTicketCycle(client, **context)
                if not stopping.is_set():
                    phase = cycle.open_report(request)
                    status({"opening_staged": "Light Miner report opening staged",
                            "passed": "Light Miner report audited by the network"}[phase])
            elif settings["kind"] == "audit":
                request = settings["request_id"]
                cycle = LightAuditCycle(client, **context, request=request,
                                        slot=settings["slot"], attempt=settings["attempt"])
                if not stopping.is_set():
                    cycle.compute(lambda jobs: run_jobs(jobs, "Light Miner calculating the assigned audit"))
                if not stopping.is_set():
                    phase = cycle.advance()
                    status({"commit_staged": "Light Miner audit commitment staged",
                            "opening_staged": "Light Miner audit opening staged",
                            "passed": "Light Miner audit accepted by the network",
                            "failed": "Light Miner audit rejected by the network"}[phase])
            else:
                raise ValueError("Private Light worker requires a ticket or an audit profile")
        except WorkerInterrupted:
            pass
        if control_failed.is_set():
            status("Light Miner could not record the stop request")
            return 1
        if stopping.is_set():
            status("Light Miner stopped")
        return 0
    # LookupError and AttributeError too: a malformed reply (a short list, a list where an object
    # was expected) used to end the worker with a bare traceback and no recorded failure.
    except (LookupError, AttributeError, OSError, TypeError, ValueError, WorkConnectionError, SessionControllerBusy,
            sqlite3.Error, subprocess.SubprocessError) as error:
        record_worker_failure(state, error)
        return 1
    finally:
        try:
            if engine_pipe is not None:
                try:
                    engine_pipe.stdin.close()
                except BrokenPipeError:
                    pass
                try:
                    engine_pipe.wait(timeout=15)
                except subprocess.TimeoutExpired:
                    engine_pipe.terminate()
                    engine_pipe.wait(timeout=5)
        finally:
            with control_lock:
                finished = True
                if owner is not None:
                    owner.release()


if __name__ == "__main__":
    raise SystemExit(main())
