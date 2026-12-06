"""HTTPS gateway for the Gold Full Node's own Core."""

import argparse
from concurrent.futures import ThreadPoolExecutor
from http.server import HTTPServer
from pathlib import Path
import re
import ssl
import sys
from threading import BoundedSemaphore, Thread

from horizon_core_rpc import CoreRpc
from early_gold_challenges import ChallengeStore, CoreEarlyAuditIssuer, EarlyGoldChallengeBroker
from light_gateway import CoreObservationError, InvalidScope, _hash, _uint, _wire
from light_wallet_gateway import LightWalletGateway
from light_work_client import LightWorkClient, WorkConnectionError
from loopback_http import _Handler
from open_ticket_assignments import OpenTicketAssignments
from planned_work_gateway import PlannedWorkGateway


class GoldGateway(PlannedWorkGateway, LightWalletGateway):
    """Serve Gold coordination and wallet routes from one verified branch."""

    def social(self, payload):
        if (type(payload) is not dict or set(payload) != {"head_hash", "method", "args"} or
                not _hash(payload["head_hash"]) or type(payload["method"]) is not str or type(payload["args"]) is not list):
            raise InvalidScope("Expected a bounded Gold Social request")
        method, args = payload["method"], payload["args"]
        allowed = False
        if method == "submitsocialevent":
            allowed = (len(args) == 2 and type(args[0]) is str and
                       64 <= len(args[0].encode("utf-8", "surrogatepass")) <= 24576 and
                       type(args[1]) is str and 1 <= len(args[1]) <= 512)
        elif method == "getsocialevents":
            allowed = (len(args) == 3 and (args[0] == "" or _hash(args[0])) and
                       _uint(args[1], 1 << 53) and _uint(args[2], 51) and args[2] > 0)
        elif method == "getsocialpeers":
            allowed = not args
        elif method == "getsocialdisplaylinks":
            if (len(args) in (1, 2) and type(args[0]) is list and 0 < len(args[0]) <= 100):
                if len(args) == 1:
                    allowed = all(type(script) is str and len(script) == 44 and script.startswith("0014") and
                                  all(ch in "0123456789abcdef" for ch in script) for script in args[0])
                else:
                    allowed = (args[1] == payload["head_hash"] and all(_hash(op) for op in args[0]) and
                               len(set(args[0])) == len(args[0]))
        elif method == "getblockhash":
            allowed = len(args) == 1 and _uint(args[0], 1 << 31)
        elif method == "getpgnparticipants":
            allowed = (len(args) == 3 and _uint(args[0], 1) and _uint(args[1], 2) and
                       args[0:2] == [0, 1] and type(args[2]) is str and
                       re.fullmatch(r"[A-Za-z0-9]{8,90}", args[2]) is not None)
        elif method == "getpgnprofilebinding":
            allowed = len(args) == 1 and _hash(args[0])
        elif method == "submitsocialdisplaylink":
            allowed = (1 <= len(args) <= 2 and type(args[0]) is str and
                       64 <= len(args[0].encode("utf-8", "surrogatepass")) <= 24576)
            if allowed and len(args) == 2:
                opening = args[1]
                allowed = (type(opening) is dict and set(opening) == {"name_b64", "salt"} and
                           type(opening["name_b64"]) is str and
                           re.fullmatch(r"[A-Za-z0-9+/]{1,384}={0,2}", opening["name_b64"]) is not None and
                           _hash(opening["salt"]))
        elif method == "getpgnprofileleaderboard":
            allowed = (2 <= len(args) <= 6 and _uint(args[0], 1 << 53) and
                       _uint(args[1], 101) and args[1] > 0 and
                       (len(args) < 3 or args[2] is None or _hash(args[2])) and
                       (len(args) < 4 or type(args[3]) is str and len(args[3]) <= 16) and
                       (len(args) < 5 or args[4] is None or _uint(args[4], 1 << 53)) and
                       (len(args) < 6 or _hash(args[5])) and
                       (args[0] == 0 or len(args) == 6 and _hash(args[2])))
        elif method == "getpgnleaderboard":
            allowed = (2 <= len(args) <= 5 and _uint(args[0], 1 << 53) and
                       _uint(args[1], 101) and args[1] > 0 and
                       (len(args) < 3 or args[2] is None or _hash(args[2])) and
                       (len(args) < 4 or type(args[3]) is str and len(args[3]) <= 16) and
                       (len(args) < 5 or _uint(args[4], 1 << 53)))
        if not allowed:
            raise InvalidScope("Unsupported Gold Social operation or arguments")
        head = self._ready_head(payload["head_hash"], "Gold Social")
        result = self._call(method, args)
        matching = (_hash(result) if method == "getblockhash" else
                    type(result) is dict and result.get("genesis") == self.genesis)
        if matching and method == "getpgnparticipants":
            matching = result.get("bestblockhash") == head["head_hash"]
        if matching and method == "getpgnprofilebinding":
            matching = (result.get("operator_id") == args[0] and
                        result.get("bestblockhash") == head["head_hash"])
        if matching and method == "getpgnprofileleaderboard":
            anchor = args[2] if len(args) >= 3 and args[2] else head["head_hash"]
            matching = (result.get("bestblockhash") == anchor and
                        _hash(result.get("profile_revision")))
        _wire(matching, "native Gold Social response")
        self._ready_head(head["head_hash"], "Gold Social")
        return {"schema": "PGN_LIGHT_SOCIAL_V1", **head, "result": result}


class GoldGatewayServer(HTTPServer):
    request_queue_size = 128

    def __init__(self, gateway, tls, port, workers, *, public_authority=None):
        if public_authority is not None:
            host, separator, service_port = public_authority.partition(":")
            labels = host.split(".")
            if (separator != ":" or len(host) > 253 or len(labels) < 2 or
                    any(not re.fullmatch(r"[a-z0-9](?:[a-z0-9-]{0,61}[a-z0-9])?", label) for label in labels) or
                    not re.fullmatch(r"[1-9][0-9]{0,4}", service_port) or int(service_port) > 65535):
                raise ValueError("Expected a canonical public Gold DNS name and port")
        self.gateway = gateway
        self.tls = tls
        super().__init__(("127.0.0.1", port), _Handler)
        self.accepted_hosts = {f"127.0.0.1:{self.server_port}"}
        if public_authority is not None:
            self.accepted_hosts.add(public_authority)
        self.slots = BoundedSemaphore(workers * 2)
        self.executor = ThreadPoolExecutor(max_workers=workers, thread_name_prefix="gold-gateway")

    def process_request(self, request, address):
        if not self.slots.acquire(blocking=False):
            self.shutdown_request(request)
            return
        try:
            self.executor.submit(self._handle, request, address)
        except RuntimeError:
            self.shutdown_request(request)
            self.slots.release()

    def _handle(self, request, address):
        try:
            request.settimeout(2.0)
            request = self.tls.wrap_socket(request, server_side=True)
            self.finish_request(request, address)
        except OSError:
            pass
        finally:
            self.shutdown_request(request)
            self.slots.release()

    def server_close(self):
        super().server_close()
        if hasattr(self, "executor"):
            self.executor.shutdown()


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--genesis", required=True)
    parser.add_argument("--rpc-port", type=int, required=True)
    parser.add_argument("--cookie", type=Path, required=True)
    parser.add_argument("--state-root", type=Path, required=True)
    parser.add_argument("--tls-cert", type=Path, required=True)
    parser.add_argument("--tls-key", type=Path, required=True)
    parser.add_argument("--port", type=int, required=True)
    parser.add_argument("--public-authority")
    parser.add_argument("--workers", type=int, default=16)
    parser.add_argument("--owned", action="store_true")
    parser.add_argument("--gold-plan-renewal", action="store_true")
    parser.add_argument("--gold-rosettes", action="store_true")
    parser.add_argument("--early-audit-wallet")
    parser.add_argument("--early-audit-address")
    parser.add_argument("--early-audit-peer", metavar=("ORIGIN", "TLS_PIN"), nargs=2, action="append", default=[])
    config = parser.parse_args(argv)
    if not 0 <= config.port < 65536 or not 1 <= config.workers <= 64:
        parser.error("Invalid local gateway port or worker count")
    if bool(config.early_audit_wallet) != bool(config.early_audit_address):
        parser.error("Configure the dedicated audit wallet and its PGN address together")
    if len(config.early_audit_peer) > 3 or (config.early_audit_peer and not config.early_audit_wallet):
        parser.error("Configure at most three pinned replicas with an early audit authority")
    tls = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    tls.minimum_version = ssl.TLSVersion.TLSv1_2
    tls.load_cert_chain(config.tls_cert, config.tls_key)
    rpc = CoreRpc(config.rpc_port, config.cookie, config.genesis, "", exact_amounts=True)
    if config.gold_plan_renewal:
        help_text = rpc.call("help", ["getpgnscientifictemplate"])
        if (not isinstance(help_text, str) or "successor_plan" not in help_text
                or "successor_approvals" not in help_text):
            parser.error("The selected Core does not support renewed Gold templates")
    if config.gold_rosettes:
        help_text = rpc.call("help", ["getpgnscientifictemplate"])
        if not isinstance(help_text, str) or "gold_rosettes" not in help_text:
            parser.error("The selected Core does not support rosette settlement")
    config.state_root.mkdir(parents=True, exist_ok=True)
    database = config.state_root / "publications.sqlite"
    early = authority = ticket_assignments = None
    if config.early_audit_wallet:
        help_text = rpc.call("help", ["getpgnscientifictemplate"])
        if not isinstance(help_text, str) or "early_gold_audits" not in help_text:
            parser.error("The selected Core does not support early audit receipts")
        wallet = CoreRpc(config.rpc_port, config.cookie, config.genesis, config.early_audit_wallet)
        authority = CoreEarlyAuditIssuer(rpc, wallet, config.genesis, config.early_audit_address)
        work_help = rpc.call("help", ["pgnpreviewticketlane"])
        if isinstance(work_help,str) and "assigned_ticket" in work_help:
            ticket_assignments = OpenTicketAssignments(database,authority)
            authority.assigned_owner = ticket_assignments.assigned_owner
        replication = {}
        if config.early_audit_peer:
            primary, *fallbacks = config.early_audit_peer
            peer = LightWorkClient(primary[0], config.genesis, primary[1], fallbacks=fallbacks, timeout=1.5)

            def mirror(scope, nonce, **data):
                try:
                    peer.mirror_early_audit(scope, nonce, **data)
                except WorkConnectionError as error:
                    raise CoreObservationError("Early audit replica is temporarily unavailable") from error

            def mirror_receipt(head_hash, proof):
                try:
                    peer.mirror_early_receipt(head_hash, proof)
                except WorkConnectionError as error:
                    raise CoreObservationError("Verified audit replica is temporarily unavailable") from error

            replication = {
                "mirror_pledge": lambda scope, nonce, pledge, **assignment: mirror(
                    scope, nonce, pledge=pledge, **assignment),
                "mirror_report": lambda scope, identity, nonce, signature, proof: mirror(
                    scope, nonce, report=identity, owner_signature=signature, attestation=proof),
                "mirror_receipt": mirror_receipt,
            }
        early = EarlyGoldChallengeBroker(ChallengeStore(database), authority.script, authority.sign,
                                         authority.verify, authority.authorize, **replication)
    gateway = GoldGateway(rpc, config.genesis, report_database=database, archive_free_gold=True,
                          plan_renewal=config.gold_plan_renewal, rosettes=config.gold_rosettes,
                          early_audit_challenges=early, plan_signer=authority, ticket_assignments=ticket_assignments)
    with GoldGatewayServer(gateway, tls, config.port, config.workers,
                           public_authority=config.public_authority) as server:
        if config.owned:
            def until_owner_closes():
                if sys.stdin.buffer.readline(32) in (b"", b"stop\n"):
                    server.shutdown()

            Thread(target=until_owner_closes, daemon=True).start()
        try:
            server.serve_forever(poll_interval=.2)
        except KeyboardInterrupt:
            pass
    return 0
