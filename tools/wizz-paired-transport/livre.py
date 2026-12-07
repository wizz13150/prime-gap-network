
"""Use the enrolled compute host without invoking OpenSSH on ALEX."""
import base64
from contextlib import suppress
import json
import os
from pathlib import Path
import re
import socket
import sys
import threading
import time

import paramiko


def pair_and_command():
    descriptor = Path(os.environ["PGN_C3_PAIRING"])
    if descriptor.stat().st_size > 4096:
        raise ValueError("Invalid pairing size")
    paired = json.loads(descriptor.read_bytes())
    if paired["schema"] != "PGN_C3_EXECUTION_HOST_V1" or paired["computer"] != "WIZZ":
        raise ValueError("This transport needs the enrolled WIZZ pair")
    arguments = sys.argv[1:]
    marker = ["powershell.exe", "-NoProfile", "-NonInteractive", "-EncodedCommand"]
    if arguments[-5:-1] != marker or arguments[-6] != paired["destination"]:
        raise ValueError("Unexpected paired controller invocation")
    encoded = arguments[-1]
    if len(encoded) > 16000:
        raise ValueError("Paired command exceeds its bound")
    script = base64.b64decode(encoded, validate=True).decode("utf-16-le")
    expected = "$ErrorActionPreference='Stop';$ProgressPreference='SilentlyContinue';"
    if not script.startswith(expected) or "if($env:COMPUTERNAME -ne 'WIZZ')" not in script:
        raise ValueError("Paired command does not preserve the enrolled host")
    user, host = paired["destination"].split("@")
    if user != "wizz" or not re.fullmatch(r"[a-z0-9][a-z0-9.-]+", host):
        raise ValueError("Unexpected enrolled destination")
    alias = paired.get("host_key_alias") or host
    return paired, script, encoded, user, host, alias


def run_command(client, encoded):
    """Send an existing Horizon C3 command over the same pinned SSH session."""
    command = "powershell.exe -NoProfile -NonInteractive -EncodedCommand " + encoded
    channel = client.get_transport().open_session(timeout=8)
    channel.exec_command(command)

    def send_input():
        try:
            while line := sys.stdin.buffer.readline(32769):
                if len(line) > 32768:
                    break
                channel.sendall(line)
        except OSError:
            pass
        finally:
            with suppress(OSError, EOFError):
                channel.shutdown_write()

    threading.Thread(target=send_input, daemon=True).start()
    try:
        while True:
            if channel.recv_ready():
                sys.stdout.buffer.write(channel.recv(32768))
                sys.stdout.buffer.flush()
            if channel.recv_stderr_ready():
                sys.stderr.buffer.write(channel.recv_stderr(32768))
                sys.stderr.buffer.flush()
            if channel.exit_status_ready() and not channel.recv_ready() and not channel.recv_stderr_ready():
                return channel.recv_exit_status()
            time.sleep(.025)
    finally:
        channel.close()


def attach_mining(client, root):
    root = root.replace("\\", "/").rstrip("/")
    if not re.fullmatch(r"C:/Users/wizz/AppData/Local/Temp/pgn-7fb1c946-seq67-wizz/light-worker", root, re.I):
        raise ValueError("The live minage workspace differs from the enrolled one")
    peer = root.rsplit("/", 1)[0] + "/peer-continuity"
    recovery = peer + "/work-h40-miner-recovery"
    log = recovery + "/miner.log"
    marker = recovery + "/started.json"
    executable = peer + "/beta56-signed-worker/pgn-light-worker.exe"
    launcher = recovery + "/run-beta56-signed-alex-primary.py"
    launcher_sha = "37e4ea0b15a0ce0457927b1f91c1998ebf788996dbdb6368ef160d0ad7f0ecbd"
    worker_sha = "8033b132be216ceaba10597178f4d1df14d6525515e59a1695b3215e0997af89"
    stop = threading.Event()
    stop_worker = False

    def control(action):
        if action not in ("start", "stop"):
            raise ValueError("Unexpected mining control")
        path = lambda s: s.replace("/", "\\")
        code = f"""
$ErrorActionPreference='Stop'
$ProgressPreference='SilentlyContinue'
[Console]::OutputEncoding=[Text.UTF8Encoding]::new($false)
if($env:COMPUTERNAME -cne 'WIZZ'){{throw 'Compute host differs from pairing'}}
$worker='{path(executable)}'
$launcher='{path(launcher)}'
$marker='{path(marker)}'
if((Get-FileHash -LiteralPath $worker).Hash.ToLowerInvariant() -cne '{worker_sha}'){{throw 'Paired worker identity differs'}}
$expectedLauncherHash='{launcher_sha}'
if((Get-FileHash -LiteralPath $launcher).Hash.ToLowerInvariant() -cne $expectedLauncherHash){{throw 'Paired launch script identity differs'}}
$receipt=Get-Content -Raw -LiteralPath $marker | ConvertFrom-Json
$miner=Get-CimInstance Win32_Process -Filter "ProcessId=$($receipt.pid)"
if($miner -and $miner.ExecutablePath -ne $worker){{throw 'A different process holds the recorded PID'}}
$supervisor=if($miner){{Get-CimInstance Win32_Process -Filter "ProcessId=$($miner.ParentProcessId)"}}
if($miner -and (!$supervisor -or $supervisor.CommandLine.Replace([char]47,[char]92).IndexOf($launcher,[StringComparison]::OrdinalIgnoreCase) -lt 0)){{throw 'Paired worker has another supervisor'}}
if('{action}' -eq 'stop'){{
 if($miner){{
  $process=Get-Process -Id $miner.ProcessId
  Stop-Process -Id $supervisor.ProcessId
  if(!$process.WaitForExit(9000)){{throw 'Paired worker is still saving its checkpoint'}}
 }}
}}elseif(!$miner){{
 $python=Join-Path $env:LOCALAPPDATA 'Programs/Python/Python310/pythonw.exe'
 $opts=New-CimInstance -ClassName Win32_ProcessStartup -ClientOnly -Property @{{ShowWindow=[uint16]0}}
 $child=Invoke-CimMethod -ClassName Win32_Process -MethodName Create -Arguments @{{CommandLine=('"'+$python+'" "'+$launcher+'"');CurrentDirectory=(Split-Path $launcher -Parent);ProcessStartupInformation=$opts}}
 if($child.ReturnValue -ne 0){{throw 'Could not start the paired worker'}}
}}
'OK'
"""
        encoded = base64.b64encode(code.encode("utf-16le")).decode("ascii")
        _, output, errors = client.exec_command("powershell.exe -NoProfile -NonInteractive -EncodedCommand " + encoded, timeout=16)
        response = output.read(128).strip()
        error = errors.read(900)
        if output.channel.recv_exit_status() != 0 or response != b"OK":
            raise RuntimeError(error.decode("utf-8", "replace").strip() or "Paired mining control failed")

    def read_input():
        nonlocal stop_worker
        for line in sys.stdin.buffer:
            command = line.strip()
            if command in (b"stop", b"detach"):
                stop_worker = command == b"stop"
                break
        stop.set()

    control("start")
    threading.Thread(target=read_input, daemon=True).start()
    buffer = b""
    with client.open_sftp() as files:
        files.get_channel().settimeout(8)
        with files.open(log, "rb") as stream:
            size = files.stat(log).st_size
            stream.seek(max(0, size - 65536))
            latest = 0
            while not stop.wait(.35):
                historical = stream.tell() < size
                data = stream.read(min(65536, size - stream.tell()) if historical else 65536)
                complete = (buffer + data).split(b"\n")
                buffer = complete.pop()
                if len(buffer) > 32768:
                    buffer = b""
                for record in complete:
                    if len(record) > 32768:
                        continue
                    try:
                        packet = json.loads(record)
                    except (ValueError, RecursionError):
                        continue
                    if type(packet) is not dict or packet.get("schema") != "PGN_LIGHT_WORKER_V1":
                        continue
                    stamp = packet.get("sample_unix_ms")
                    if isinstance(stamp, int):
                        if stamp <= latest or abs(time.time() * 1000 - stamp) > 10000:
                            continue
                        latest = stamp
                    elif historical:
                        continue
                    sys.stdout.buffer.write(record + b"\n")
                    sys.stdout.buffer.flush()
    if stop_worker:
        control("stop")
    return 0


def main():
    pair, script, encoded, user, host, alias = pair_and_command()
    with paramiko.SSHClient() as client:
        client.load_host_keys(pair["known_hosts"])
        client.set_missing_host_key_policy(paramiko.RejectPolicy())
        with socket.create_connection((host, 22), timeout=6) as connection:
            client.connect(alias, username=user, key_filename=pair["identity"], sock=connection,
                           allow_agent=False, look_for_keys=False, timeout=6, banner_timeout=8, auth_timeout=8)
            client.get_transport().set_keepalive(5)
            if "& $worker --state-root $state " in script and "--wallet" not in script:
                return attach_mining(client, pair["workspace"])
            return run_command(client, encoded)


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except (OSError, KeyError, ValueError, RuntimeError, paramiko.SSHException) as error:
        print(str(error)[:400], file=sys.stderr, flush=True)
        raise SystemExit(255)

