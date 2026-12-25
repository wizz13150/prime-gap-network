"""Two checks on real nodes, alone on this computer: `help` answers, and a node knows how far its peers are.

    python tests/native_node_checks.py help RIECOIND WORK_FOLDER
    python tests/native_node_checks.py heights RIECOIND WORK_FOLDER CHAIN_FOLDER

WORK_FOLDER is created and must not exist. CHAIN_FOLDER is the data folder of a node that is stopped: only its blocks
and its coins are copied, and served by a third node without any connection. Nothing leaves 127.0.0.1.
"""
import base64
import json
from pathlib import Path
import secrets
import shutil
import socket
import subprocess
import sys
import time
import urllib.error
import urllib.request


def free_port():
    with socket.socket() as probe:
        probe.bind(("127.0.0.1", 0))
        return probe.getsockname()[1]


class Node:
    def __init__(self, program, folder, *options):
        folder.mkdir(parents=True, exist_ok=True)
        self.rpc_port, self.port = free_port(), free_port()
        user, password = "check", secrets.token_hex(16)  # for this run only
        self.login = "Basic " + base64.b64encode(f"{user}:{password}".encode()).decode()
        # The chain of this check may be days old: without maxtipage its nodes would never announce a block.
        self.process = subprocess.Popen(
            [program, f"-datadir={folder}", "-testnet=1", "-server=1", "-rpcbind=127.0.0.1", "-rpcallowip=127.0.0.1",
             f"-rpcport={self.rpc_port}", f"-rpcuser={user}", f"-rpcpassword={password}", f"-bind=127.0.0.1:{self.port}",
             "-connect=0", "-dnsseed=0", "-fixedseeds=0", "-discover=0", "-listenonion=0", "-natpmp=0",
             "-disablewallet=1", "-maxtipage=1000000000", *options],
            stdout=subprocess.DEVNULL, stderr=subprocess.STDOUT)

    def call(self, method, *params):
        request = urllib.request.Request(f"http://127.0.0.1:{self.rpc_port}", json.dumps(
            {"id": 1, "method": method, "params": params}).encode(),
            {"Authorization": self.login, "Content-Type": "application/json"})
        try:
            answer = json.loads(urllib.request.urlopen(request, timeout=120).read())
        except urllib.error.HTTPError as error:
            answer = json.loads(error.read())
        if answer.get("error"):
            raise RuntimeError(f"{method}: {answer['error']['message']}")
        return answer["result"]

    def ready(self, seconds=240):
        end = time.monotonic() + seconds
        while time.monotonic() < end:
            if self.process.poll() is not None:
                raise RuntimeError(f"The node stopped by itself (code {self.process.returncode}): see its debug.log")
            try:
                return self.call("getblockcount")
            except (OSError, RuntimeError):
                time.sleep(.3)
        raise RuntimeError("The node did not answer in time")

    def stop(self):
        try:
            self.call("stop")
            self.process.wait(120)
        except Exception:
            self.process.kill()


def until(what, test, seconds):
    end = time.monotonic() + seconds
    while time.monotonic() < end:
        if test():
            return True
        time.sleep(.2)
    print("NOT REACHED:", what)
    return False


def check_help(program, work):
    node = Node(program, work / "node")
    try:
        node.ready()
        try:
            listed = node.call("help")
        except RuntimeError as error:
            print("FAILED help:", str(error).splitlines()[0][:200])
            return 1
        names = [line.split()[0] for line in listed.splitlines() if line and not line.startswith("==")]
        failed = []
        for name in names:
            try:
                node.call("help", name)
            except RuntimeError as error:
                failed.append((name, str(error).splitlines()[0][:200]))
        print(f"help: {len(names)} commands listed, {len(failed)} without an answer {failed}")
        return int(bool(failed) or len(names) < 50)
    finally:
        node.stop()


def check_heights(program, work, chain):
    source = work / "source" / "testnet"
    source.mkdir(parents=True)
    for part in ("blocks", "chainstate", "chainstate-pgn-request-history"):
        if (chain / "testnet" / part).is_dir():
            shutil.copytree(chain / "testnet" / part, source / part)
    nodes = [Node(program, work / name, *options) for name, options in (
        ("source", ()), ("first", ()), ("second", ("-debug=net", "-debug=cmpctblock")))]
    source, first, second = nodes
    try:
        print("blocks in the source:", source.ready(), "| new nodes:", first.ready(), second.ready())
        def feed(height):
            first.call("submitblock", source.call("getblock", source.call("getblockhash", height), 0))
            assert first.call("getblockcount") == height, height
        for height in range(1, 9):
            feed(height)
        second.call("addnode", f"127.0.0.1:{first.port}", "onetry")
        good = until("the second node reads the first blocks", lambda: second.call("getblockcount") == 8, 60)
        seen = []
        for height in range(9, 25):
            feed(height)
            good &= until(f"block {height} on the second node", lambda: second.call("getblockcount") == height, 60)
            peer = second.call("getpeerinfo")[0]
            seen.append((height, peer["synced_headers"], peer["synced_blocks"], peer.get("pgn_announced_height")))
        time.sleep(2)
        peer = second.call("getpeerinfo")[0]
        print("(tip, synced_headers, synced_blocks, announced):", seen)
        print("bytes by message:", {key: value for key, value in peer["bytesrecv_per_msg"].items()
                                     if key in ("cmpctblock", "headers", "inv", "block")})
        last = peer["synced_headers"], peer["synced_blocks"]
        print("tip 24, the peer is known at", last)
        return int(not good or last != (24, 24))
    finally:
        for node in nodes:
            node.stop()


if __name__ == "__main__":
    kind, program, work = sys.argv[1], sys.argv[2], Path(sys.argv[3]).resolve()
    work.mkdir(parents=True)
    code = check_help(program, work) if kind == "help" else check_heights(program, work, Path(sys.argv[4]).resolve())
    print("PASS" if code == 0 else "FAILED", kind)
    sys.exit(code)
