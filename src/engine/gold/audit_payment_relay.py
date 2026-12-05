"""Run the payment authority locally or coordinate enrolled relays over their existing transport."""

import argparse
import json
import logging
from pathlib import Path
import subprocess
import sys
from time import sleep

from audit_payment_authority import AuditPaymentAuthority, stage_on_relays
from early_gold_challenges import CoreEarlyAuditIssuer
from horizon_core_rpc import CoreRpc


MAX_MESSAGE = 131_072


def open_authority(config):
    genesis = config["genesis"]
    core = CoreRpc(config["port"], config["cookie"], genesis, "")
    if core.call("getblockhash", [0]) != genesis:
        raise ValueError("Core is not running the enrolled audit settlement network")
    signing = config["signing"]
    wallet = CoreRpc(signing["port"], signing["cookie"], genesis, signing["wallet"])
    signer = CoreEarlyAuditIssuer(core, wallet, genesis, signing["address"])
    return AuditPaymentAuthority(core, signer, Path(config["output"]))


def authority_request(authority, request):
    if not isinstance(request, dict):
        raise ValueError("Invalid audit payment request")
    fields = request.keys()
    if fields == {"kind", "genesis", "parent", "commitment"} and request["kind"] == "vote":
        return authority.vote(request["genesis"], request["parent"], request["commitment"])
    if fields == {"kind", "genesis", "parent", "approvals"} and request["kind"] == "stage":
        if not isinstance(request["approvals"], dict):
            raise ValueError("Invalid audit payment approvals")
        return authority.stage(request["genesis"], request["parent"], request["approvals"])
    raise ValueError("Unknown audit payment request")


class EnrolledPeer:
    def __init__(self, command):
        self.command = command

    def request(self, **body):
        sent = (json.dumps(body, separators=(",", ":")) + "\n").encode("ascii")
        completed = subprocess.run(self.command, input=sent, capture_output=True, timeout=40)
        if completed.returncode or len(completed.stdout) > MAX_MESSAGE:
            raise RuntimeError("The enrolled relay did not accept the audit payment request")
        return json.loads(completed.stdout)

    def vote(self, genesis, parent, commitment):
        votes = self.request(kind="vote", genesis=genesis, parent=parent, commitment=commitment)
        if type(votes) is not dict:
            raise ValueError("The enrolled relay returned an invalid vote")
        return votes

    def stage(self, genesis, parent, approvals):
        return self.request(kind="stage", genesis=genesis, parent=parent, approvals=approvals) is True


def publish(authority, peers, *, once):
    finished_parent = None
    last_error = None
    while True:
        try:
            if once or authority.rpc("getbestblockhash", []) != finished_parent:
                parent, result = stage_on_relays(authority, peers)
                if result != "deferred":
                    finished_parent = parent
                if once:
                    print(json.dumps({"parent": parent, "status": result}))
                    return 0 if result != "deferred" else 2
                last_error = None
                if result == "staged":
                    logging.info("Certified audit payment staged at %s", parent)
        except (OSError, RuntimeError, ValueError, subprocess.SubprocessError) as error:
            if once:
                raise
            category = type(error).__name__
            if category != last_error:
                logging.warning("Audit payment coordination deferred (%s)", category)
                last_error = category
        sleep(5)


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--config", required=True, type=Path)
    parser.add_argument("mode", choices=("peer", "once", "watch"))
    args = parser.parse_args(argv)
    config = json.loads(args.config.read_bytes())
    authority = open_authority(config)
    if args.mode == "peer":
        raw = sys.stdin.buffer.readline(MAX_MESSAGE + 1)
        if not raw or len(raw) > MAX_MESSAGE:
            raise ValueError("Audit payment request exceeds the relay input limit")
        print(json.dumps(authority_request(authority, json.loads(raw))))
        return 0
    peers = tuple(EnrolledPeer(command) for command in config["peers"])
    return publish(authority, peers, once=args.mode == "once")


if __name__ == "__main__":
    logging.basicConfig(level=logging.INFO, format="%(asctime)s %(levelname)s %(message)s")
    raise SystemExit(main())
