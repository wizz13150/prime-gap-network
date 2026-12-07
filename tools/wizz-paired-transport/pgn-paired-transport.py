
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


# A phone connection drops for a few seconds at a time. The paired miner keeps
# computing on WIZZ meanwhile, so the link waits, then reconnects by itself,
# instead of ending and making Horizon show "WIZZ link lost" each time.
STALL_SECONDS = 20
# A sample a little late still beats a screen that says nothing is happening.
FRESH_MS = 30000
RECONNECT_SECONDS = 90
LINK_ERRORS = (OSError, EOFError, paramiko.SSHException)


def connect(pair, user, host, alias):
    connection = socket.create_connection((host, 22), timeout=6)
    client = paramiko.SSHClient()
    try:
        client.load_host_keys(pair["known_hosts"])
        client.set_missing_host_key_policy(paramiko.RejectPolicy())
        client.connect(alias, username=user, key_filename=pair["identity"], sock=connection,
                       allow_agent=False, look_for_keys=False, timeout=6, banner_timeout=8, auth_timeout=8)
        client.get_transport().set_keepalive(5)
    except BaseException:
        disconnect(client, connection)
        raise
    client.pgn_socket = connection
    return client


def disconnect(client, connection=None):
    # The client first: its reader thread must stop before the socket closes.
    if client is not None:
        connection = connection or getattr(client, "pgn_socket", None)
        with suppress(Exception):
            client.close()
    if connection is not None:
        with suppress(Exception):
            connection.close()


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


def attach_mining(link, root):
    root = root.replace("\\", "/").rstrip("/")
    if not re.fullmatch(r"C:/Users/wizz/AppData/Local/Temp/pgn-7fb1c946-seq67-wizz/light-worker", root, re.I):
        raise ValueError("The live minage workspace differs from the enrolled one")
    peer = root.rsplit("/", 1)[0] + "/peer-continuity"
    recovery = peer + "/mineur"
    log = recovery + "/miner.log"
    marker = recovery + "/started.json"
    executable = recovery + "/pgn-light-worker.exe"
    launcher = recovery + "/lanceur.py"
    stop = threading.Event()
    stop_worker = False
    client = link()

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
$receipt=Get-Content -Raw -LiteralPath $marker | ConvertFrom-Json
$miner=Get-CimInstance Win32_Process -Filter "ProcessId=$($receipt.pid)"
if($miner -and $miner.ExecutablePath -ne $worker){{$miner=$null}}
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

    latest = 0
    alive = time.monotonic()

    # WIZZ pushes its own log as it grows: one stream instead of a request per read,
    # which a phone connection answered seconds late, so every sample arrived stale.
    tail_script = f"""
$ErrorActionPreference='Stop'
$ProgressPreference='SilentlyContinue'
if($env:COMPUTERNAME -cne 'WIZZ'){{throw 'Compute host differs from pairing'}}
$out=[Console]::OpenStandardOutput()
$fs=[IO.File]::Open('{log.replace("/", chr(92))}','Open','Read','ReadWrite,Delete')
$buf=New-Object byte[] 65536
$pos=[Math]::Max(0,$fs.Length-65536)
$live=$fs.Length
$said=$false
$beat=[Diagnostics.Stopwatch]::StartNew()
$nl=[byte[]](10)
while($true){{
 $len=$fs.Length
 if($len -lt $pos){{$pos=0}}
 if($len-$pos -gt 262144){{$pos=$len-65536}}
 if($len -gt $pos){{
  $fs.Position=$pos
  $n=$fs.Read($buf,0,[int][Math]::Min(65536,$len-$pos))
  $pos+=$n
  $out.Write($buf,0,$n)
  $out.Flush()
  $beat.Restart()
 }}
 if(!$said -and $pos -ge $live){{
  $mark=[Text.Encoding]::ASCII.GetBytes("`nPGN_TAIL_LIVE`n")
  $out.Write($mark,0,$mark.Length)
  $out.Flush()
  $said=$true
 }}
 if($len -le $pos){{
  # A paused miner writes nothing: an empty line every 5 s says the link itself is fine.
  if($beat.ElapsedMilliseconds -gt 5000){{$out.Write($nl,0,1);$out.Flush();$beat.Restart()}}
  Start-Sleep -Milliseconds 200
 }}
}}
"""
    tail_command = ("powershell.exe -NoProfile -NonInteractive -EncodedCommand " +
                    base64.b64encode(tail_script.encode("utf-16le")).decode("ascii"))

    def follow():
        nonlocal latest, alive
        channel = client.get_transport().open_session(timeout=8)
        try:
            channel.settimeout(.5)
            channel.exec_command(tail_command)
            buffer = b""
            historical = True
            heard = time.monotonic()
            while not stop.is_set():
                try:
                    data = channel.recv(65536)
                except socket.timeout:
                    if time.monotonic() - heard > STALL_SECONDS:
                        raise
                    continue
                if not data:
                    raise EOFError("WIZZ ended the miner log stream")
                heard = alive = time.monotonic()
                complete = (buffer + data).split(b"\n")
                buffer = complete.pop()
                if len(buffer) > 32768:
                    buffer = b""
                for record in complete:
                    record = record.rstrip(b"\r")
                    if record == b"PGN_TAIL_LIVE":
                        historical = False
                        continue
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
                        if stamp <= latest or abs(time.time() * 1000 - stamp) > FRESH_MS:
                            continue
                        latest = stamp
                    elif historical:
                        continue
                    sys.stdout.buffer.write(record + b"\n")
                    sys.stdout.buffer.flush()
        finally:
            with suppress(Exception):
                channel.close()

    class Detached(Exception):
        pass

    def relink(deadline, action):
        # Reconnect, then run the control step, until it works or the outage lasts too long.
        nonlocal client
        pause = 1.0
        while True:
            disconnect(client)
            client = None
            try:
                client = link()
                control(action)
                return
            except LINK_ERRORS:
                if time.monotonic() + pause > deadline:
                    raise
            if stop.wait(pause) and not stop_worker:
                raise Detached
            pause = min(8.0, pause * 2)

    try:
        control("start")
        threading.Thread(target=read_input, daemon=True).start()
        while True:
            try:
                follow()
                break
            except LINK_ERRORS:
                if stop.is_set():
                    break
            # A WIZZ restart during the outage leaves no miner: "start" brings it back.
            relink(alive + RECONNECT_SECONDS, "start")
        if stop_worker:
            try:
                control("stop")
            except LINK_ERRORS:
                relink(time.monotonic() + 20, "stop")
        return 0
    except Detached:
        return 0
    finally:
        disconnect(client)


def main():
    pair, script, encoded, user, host, alias = pair_and_command()
    link = lambda: connect(pair, user, host, alias)
    if "& $worker --state-root $state " in script and "--wallet" not in script:
        return attach_mining(link, pair["workspace"])
    client = link()
    try:
        return run_command(client, encoded)
    finally:
        disconnect(client)


if __name__ == "__main__":
    code = 255
    try:
        code = main()
    except (OSError, EOFError, KeyError, ValueError, RuntimeError, paramiko.SSHException) as error:
        print(str(error)[:400], file=sys.stderr, flush=True)
    finally:
        with suppress(Exception):
            sys.stdout.flush()
            sys.stderr.flush()
        # A daemon thread may still hold stdin: leaving through the interpreter's
        # shutdown made Windows report a crash (0xC0000005) after every lost link.
        os._exit(code if type(code) is int else 0)

