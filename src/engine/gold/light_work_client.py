"""Private Horizon v1 work transport for observations and unsigned proposals."""

from hashlib import sha256
from hmac import compare_digest
from http.client import HTTPSConnection, IncompleteRead
from ipaddress import ip_address
from pathlib import Path
import json
import logging
import os
import re
import ssl
import struct
from threading import Condition, Event, Lock, Thread
from time import perf_counter, sleep, time
from urllib.parse import urlsplit

from compact_audit_dialogue import AUDIT_SLOTS_PER_TICKET
from gold_audit_proof import GoldReport, MAX_GOLD_CLAIM_HEX, MAX_GOLD_SCRIPT_BYTES, _signature
from gold_chain_rules import reserved_seconds, rules_for
from lease_epoch import PRIVATE_FRESH_GOLD_GENESIS, epoch_lease_reference
from gold_publication import (AUDITED_GOLD_BLOCK, MAX_PROOF_HEX, SCIENCE_BLOCK, pushed_payload, validate_gold_candidate,
                              validate_gold_publication_quote)
from horizon_gold_proof import canonical_hex
from pgn_session import atomic_bytes
from ticket_start_target import read_ticket_targets
from self_reservations import (AHEAD_WORKERS, CARD_PLACES, FOUR_CARDS_FROM, SKEW, WORKERS, LeaseEnd, SelfReservation,
                               four_cards, lane_request,
                               lease_end_challenge, reservation_challenge, worker_generation, workers_active)
from ticket_intent import (_id, _script, _tagged_hash, audit_challenge, early_ticket_challenge,
                           genesis_audit_seed, planned_report_intent,
                           validate_report_challenge, validate_ticket_challenge, worker_ticket_challenge)
from ticket_window_route import issuer_for_request


SHA256_HEX = re.compile(r"[0-9a-f]{64}\Z")
WORK_REQUEST_ROUNDS_PER_TICKET = 128
ROUTED_WORK_ROUND_START = 1 << 31
AUDIT_SCRIPT = re.compile(r"(?:[0-9a-f]{2}){1,520}")
DECIMAL = re.compile(r"0|[1-9][0-9]{0,159}")
MAX_BODY = 512 * 1024
DOOR_SCHEMA = "PGN_LIGHT_SELF_RESERVATION_V1"
# Ranges a Light Miner remembers as already computed, and names to a door so it never draws them again.
DOOR_DONE_RANGES = 64


def _planned_work_error_fields(reply):
    length = reply.length
    content_type = (reply.getheader("Content-Type") or "").split(";", 1)[0].strip().lower()
    if content_type != "application/json" or length is None or not 1 <= length <= 512:
        return None
    try:
        body = reply.read(length)
        if len(body) != length:
            return None
        fields = json.loads(body, object_pairs_hook=tuple)
    except (OSError, IncompleteRead, ValueError):
        return None
    if not isinstance(fields, tuple):
        return None
    details = dict(fields)
    if len(details) != len(fields):
        return None
    return details


def _planned_work_bad_request_code(reply):
    details = _planned_work_error_fields(reply)
    if details is None:
        return None
    if details == {"error": "invalid_public_work_request"}:
        return "invalid_public_work_request"
    code = details.get("error")
    if set(details) == {"schema", "error"} and details["schema"] == "PGN_LIGHT_ERROR_V1" and code in (
        "invalid_http_request", "invalid_loopback_request", "unsupported_transfer_encoding", "unexpected_body",
        "invalid_content_length", "incomplete_body", "invalid_json", "invalid_scope",
    ):
        return code
    return None


# A miner keeps its TLS connections to its node open (HTTP keep-alive; gold_gateway_server parks them): no TCP and
# TLS handshake for each question. A connection idle longer than this is not used again (the node keeps it 60 s);
# one the node closed meanwhile is opened again once, before any answer was read.
CONNECTION_IDLE_SECONDS = 15.0
CONNECTIONS_KEPT = 4  # per node
# A connection is opened within 5 s or the node is taken for gone; its answer may take up to 15 s (bench
# zero-doublon55, WIZZ, 21 Dec 2026: a loaded node answered in 5.3 s, the miner had given up at 5 s, sent the same
# request again and its card stayed idle 37 s). Two limits, as the (connect, read) pair of HTTP clients.
READ_TIMEOUT_SECONDS = 15.0


# Server push (Stratum's model, by long polling): a miner keeps one status-next question open with its node, which
# answers it when a new block arrives (gold_gateway_server._HeadRoom) or after 4 s. Between two answers the miner reads
# its node's status from that question's last answer: no exchange at all. A node that does not answer status-next
# (an older one) is asked /v1/status as before.
PUSHED_FRESH_SECONDS = 6.0  # the node answers a held question within 4 s: older, the push is not trusted
PUSH_WATCHERS = 2


class _StaleConnection(Exception):
    """A kept connection the node had closed: the request is sent again on a new one."""

class WorkConnectionError(RuntimeError):
    observation = None

    def at(self, endpoint, route, http_status):
        if endpoint is not None:
            host, port, _ = endpoint
            self.observation = {"host": host, "port": port, "route": route, "http_status": http_status}
        return self


class WorkOtherReportIncluded(WorkConnectionError):
    """A different report for this range has a batch path, without confirming our report."""


class WorkConfirmedReportMismatch(WorkConnectionError):
    """The relay returned a confirmation that failed the local report checks."""


class WorkConfirmedForAnotherMiner(WorkConfirmedReportMismatch):
    """The chain settled this request for another miner, with a well-formed confirmation.

    A ticket whose hour has passed goes back to the pool under the same request. When its next
    holder finishes it, nothing can confirm the first holder's report on this branch any more.
    """

    def __init__(self, message, *, confirmed=None, head_height=None):
        super().__init__(message)
        self.confirmed, self.head_height = confirmed, head_height


class WorkConfirmedOtherReport(WorkConfirmedReportMismatch):
    """The chain settled this request for the same miner, with another report.

    A well-formed confirmation whose report differs from the local copy (an earlier
    or later version of the same ticket's work): nothing can confirm the local copy
    on this branch any more, exactly as when the next holder finished it.
    """

    def __init__(self, message, *, confirmed=None, head_height=None):
        super().__init__(message)
        self.confirmed, self.head_height = confirmed, head_height


class WorkAuditPoolUnavailable(WorkConnectionError):
    pass


class WorkServiceUnavailable(WorkConnectionError):
    def __init__(self, message, *, http_status=None):
        super().__init__(message)
        self.http_status = http_status


class _RetryableWorkResponse(WorkServiceUnavailable):
    """The relay answered but may need a fresh chain observation."""


class _WorkTransportUnavailable(WorkServiceUnavailable):
    def __init__(self, message, *, request_started):
        super().__init__(message)
        self.request_started = request_started


class WorkHeadChanged(WorkServiceUnavailable):
    pass


class WorkPlanChanged(WorkServiceUnavailable):
    pass


class WorkIdentityFull(WorkServiceUnavailable):
    """The four places of this identity are mined: this card waits (self_reservations.FOUR_CARDS_FROM)."""
    TEXT = "This mining identity already has 4 GPUs mining."

    def __init__(self):
        super().__init__(self.TEXT)


class WorkPlaceShared(WorkServiceUnavailable):
    """Another computer of this identity took this card's place too, at another node, in the same seconds. The card
    finishes the ticket it has there, takes no next one on it, then moves to a free place."""


class _ReservationRefused(WorkServiceUnavailable):
    """The full node answered that it does not keep this new reservation."""
    uncertain = False  # True: another node may have kept it, its receipt was lost


class _PlaceHeld(WorkServiceUnavailable):
    """This place is mined by another card or computer of the identity: try the next one."""

    def __init__(self):
        super().__init__("Another card of this identity mines on this place")


class WorkClockDiffers(WorkServiceUnavailable):
    """This computer's clock is too far from the full node's: a reservation signed now would be refused."""


def work_service_reason(error):
    """Only fixed local messages and HTTP codes may reach the public status line."""
    if isinstance(error, (WorkHeadChanged, WorkPlanChanged)):
        return "New block · updating work"
    if isinstance(error, WorkClockDiffers):
        return "Check this computer's clock · time differs from the node"
    if isinstance(error, WorkIdentityFull):
        return WorkIdentityFull.TEXT
    if isinstance(error, WorkPlaceShared):
        return "Another computer mines here · next ticket after this one"
    code = error.http_status or (error.observation or {}).get("http_status")
    if type(code) is int and 400 <= code <= 599:
        return f"HTTP {code}"
    message = str(error)
    if message == "Work-service connection failed":
        return "Incomplete reply · retrying" if code else "Gateway not reachable"
    if message.startswith("The full node did not keep the reservation ("):
        return "Ticket not reserved · checking again"
    return {
        "No full node that serves Light Miners is reachable": "Gateway not reachable",
        "Work-service connection ended during the response": "Incomplete reply · retrying",
        "Work-service public-key pin differs": "Gateway identity changed · check the node",
        "The pinned gateways are synchronizing": "Node is syncing · waiting",
        "The Gold network is synchronizing": "Node is syncing · waiting",
        "The Gold audit gateway is synchronizing": "Node is syncing · waiting",
        "Gateway is synchronizing": "Node is syncing · waiting",
        "The active Gold ticket plan is unavailable": "No ticket plan · waiting for a block",
        "Local clock precedes the retained ticket's signed hour": "Check this computer's clock · ticket starts later",
        "Invalid native Work clock for the signed ticket": "Check the node clock · ticket time is invalid",
        "The signed Gold ticket lease expired before calculation": "Ticket expired · asking for a new one",
        "Expected the retained ticket for publication": "Saved ticket not confirmed · checking again",
        "Missing self reservation for this chain": "No signed ticket · asking again",
        "Invalid self reservation deadline": "Invalid ticket deadline · asking again",
        "The full node has not received this miner's last report yet": "Waiting for the node to receive the last report",
        "The Gold audit queue moved": "Audit queue changed · checking again",
        "The Gold report opening queue moved": "Report queue changed · checking again",
        "The Gold publication queue moved": "Publication queue changed · checking again",
        "The selected gateway has not verified Gold follow-ups at this head": "Waiting for the node to check Golds",
        "This Work relay cannot safely retain combined rosette proofs": "Node cannot store rosette proofs · check its version",
        "The selected Work issuer is unavailable at the current chain tip": "Ticket issuer not ready · checking again",
        "No independent Work issuer could be reached for a new ticket": "No ticket issuer reachable · retrying",
        "The issuer retired an unissued Work route": "Ticket issuer changed · checking again",
        "Waiting for the issuer to confirm replacement of the retained commitment": "Waiting for confirmation of the saved report",
        "The retained compact report changed during publication": "Saved report changed · checking again",
        "The relay opening changed while audit evidence was retained": "Saved audit changed · checking again",
        "Missing the exact Gold parent height": "Waiting for the previous block height",
        "Open audit not acknowledged": "Waiting for audit confirmation",
        "The issuing audit gateway is not ready": "Waiting for the audit node",
        "Audit relays changed during receipt collection": "Audit nodes changed · checking again",
    }.get(message, "Work request failed · see Diagnostics")


class WorkPlanInactive(WorkConnectionError):
    pass


class WorkNotAssigned(WorkConnectionError):
    pass


class WorkRoundAlreadyAudited(WorkConnectionError):
    """The issuer found the authenticated round's report audited at the requested head."""


class WorkReceiptRejected(WorkConnectionError):
    pass


class WorkAuditOfferRejected(WorkAuditPoolUnavailable):
    """The issuer answered "invalid scope" to a signed audit offer: final for this exact offer.

    7 December 23:23: the issuer had no canonical report for the offered request, report and seed
    (a request id given out again after the chain rebuild), and the same offer came back every 5 s.
    A pool unavailability for the callers of an open offer, as before; never sent again as such.
    """


class WorkAuditAnswerRefused(WorkConnectionError):
    """The relay that leased an audit will never take this answer for it.

    It answered "invalid scope" to the signed answer: it no longer holds the lease (past its
    hour, or given to another worker), the slot holds another answer, or the report and its
    seed left the chain. Sending the same answer again cannot change that.
    """


def audit_batch_anchor(job, auditor):
    if "batch_anchor" not in job:
        if job.get("owner") == auditor:
            raise WorkConnectionError("The report owner cannot audit its own report without an anchored batch")
        return None
    anchor = job["batch_anchor"]
    if (not isinstance(anchor, str) or not SHA256_HEX.fullmatch(anchor) or anchor == "0" * 64
            or job.get("owner") != auditor or job.get("nonce") is not None or job.get("quotes") is not None):
        raise WorkConnectionError("Invalid batch-backed self-audit assignment")
    return anchor


def _audit_scope(actor, request_id, slot, attempt, head_hash):
    if (not isinstance(actor, str) or re.fullmatch(r"[A-Za-z0-9]{1,128}", actor) is None
            or any(not isinstance(x, str) or SHA256_HEX.fullmatch(x) is None or x == "0" * 64
                   for x in (request_id, head_hash))
            or type(slot) is not int or slot not in (0, 1)
            or type(attempt) is not int or not 0 <= attempt < 1 << 32):
        raise ValueError("Expected the local audit identity and exact current head")
    return {"actor": actor, "request_id": request_id, "slot": slot, "attempt": attempt, "head_hash": head_hash}


def _der_element(data, offset, limit):
    if offset + 2 > limit:
        raise WorkConnectionError("Truncated peer certificate")
    kind, length = data[offset:offset + 2]
    content = offset + 2
    if length & 128:
        count = length & 127
        if not 1 <= count <= 4 or content + count > limit:
            raise WorkConnectionError("Invalid peer certificate length")
        length = int.from_bytes(data[content:content + count], "big")
        content += count
    if content + length > limit:
        raise WorkConnectionError("Truncated peer certificate field")
    return kind, content, content + length


def _read_trust(path):
    """The bytes of a PEM trust file (a loopback certificate, or a release's gateway CA)."""
    with open(path, "rb") as stream:
        data = stream.read((1 << 20) + 1)
    if not data or len(data) > 1 << 20:
        raise ValueError("Unexpected trust file size")
    return data


def certificate_key_pin(certificate):
    """Hash the SPKI bytes in a certificate already checked by TLS."""
    kind, certificate_start, certificate_end = _der_element(certificate, 0, len(certificate))
    body_kind, field, body_end = _der_element(certificate, certificate_start, certificate_end)
    if kind != 0x30 or body_kind != 0x30 or certificate_end != len(certificate):
        raise WorkConnectionError("Invalid peer certificate")
    if certificate[field:field + 1] == b"\xa0":
        _, _, field = _der_element(certificate, field, body_end)
    for tag in (0x02, 0x30, 0x30, 0x30, 0x30):
        observed, _, field = _der_element(certificate, field, body_end)
        if observed != tag:
            raise WorkConnectionError("Invalid peer certificate fields")
    kind, _, key_end = _der_element(certificate, field, body_end)
    if kind != 0x30:
        raise WorkConnectionError("Missing peer public key")
    return sha256(certificate[field:key_end]).hexdigest()


# Names that never reach a public certificate authority: they stay pin-only.
_PRIVATE_NAME_SUFFIXES = (".localhost", ".local", ".localdomain", ".internal", ".lan", ".home.arpa")
KEY_CHANGED_MESSAGE = "Gateway certificate key changed; accepted by its public authority"
_key_changes_noted = set()
_key_changes_lock = Lock()


def public_dns_name(host):
    """True for a public DNS name, the only kind of gateway a public authority can vouch for.

    IP addresses, localhost and single-label or local names keep their pin as their only proof.
    """
    if not isinstance(host, str) or not host or len(host) > 253:
        return False
    name = host.lower().rstrip(".")
    try:
        ip_address(name.strip("[]"))
        return False
    except ValueError:
        pass
    labels = name.split(".")
    return (len(labels) >= 2 and name != "localhost" and not name.endswith(_PRIVATE_NAME_SUFFIXES)
            and all(re.fullmatch(r"[a-z0-9](?:[a-z0-9-]{0,61}[a-z0-9])?", label) for label in labels)
            and not labels[-1].isdigit())


def public_authority_context():
    """Verify a certificate against the public authorities this computer trusts.

    The whole chain, its dates and the host name are checked. certifi's authorities are added when bundled.
    """
    context = ssl.create_default_context()
    try:
        import certifi
    except ImportError:
        pass
    else:
        context.load_verify_locations(cafile=certifi.where())
    if context.verify_mode != ssl.CERT_REQUIRED or not context.check_hostname:
        raise ssl.SSLError("A public authority context must verify the certificate and its host name")
    return context


def _note_key_change(host, port):
    origin = f"{host}:{port}"
    with _key_changes_lock:
        if origin in _key_changes_noted:
            return
        _key_changes_noted.add(origin)
    logging.getLogger("light_work_client").warning("%s (%s)", KEY_CHANGED_MESSAGE, origin)


def ahead_name(card):
    return f"light-reservations-w{card + AHEAD_WORKERS}.json"


class LightReservations:
    """A Light Miner's own tickets, kept on its disk (issuer-free chain, no local node).

    The miner signs its reservation itself, so the hour E = issue + 1 h is written in a piece only it can
    make. The piece is kept here until E: after a restart, or with another full node, the miner goes on
    with the same piece and the same hour. Nothing here is secret: a piece is public once relayed.
    Also kept: the ranges already computed (never asked for again) and the range of the last Gold this
    miner saw accepted (its proven work, which a full node checks on the chain).
    """
    SCHEMA = "PGN_LIGHT_RESERVATIONS_V1"
    NAME = "light-reservations.json"

    def __init__(self, folder, genesis, owner, worker=0, card_root=None, card=None):
        # Voie B: one file per worker, so that two cards never share a ticket (worker 0 keeps the old name).
        # card: whose folder this is, when the card holds its next ticket under a second number (AHEAD_WORKERS).
        name = self.NAME if not worker else f"light-reservations-w{worker}.json"
        self.path = None if folder is None else folder / name
        self.genesis, self.owner, self.worker = genesis, owner, worker
        self.card = worker if card is None else card
        # The identity's state folder: worker 0 there, worker N in worker-N below it (desktop_light_worker).
        self.card_root = None if card_root is None else Path(card_root)
        self.anchor = self.piece = self.gold = None
        self.pending = False
        self.done = []       # range numbers as text, oldest first
        self.done_until = {}  # signed E, never the saving or restart time
        self.left = []       # among done: given up to another miner, no report will ever exist
        self.requests = {}   # request id -> range, for the last few tickets
        self._lock = Lock()
        if self.path is not None and self.path.is_file():
            self._load()

    def _load(self):
        try:
            with self.path.open("rb") as source:
                saved = json.loads(source.read(16385))
            if (type(saved) is not dict or saved.get("schema") != self.SCHEMA or saved.get("genesis") != self.genesis
                    or saved.get("owner") != self.owner):
                return  # another chain or another key: its tickets are not this miner's
            done, requests, gold = saved.get("done"), saved.get("requests"), saved.get("gold")
            piece = saved.get("piece")
            if piece is not None:
                piece = SelfReservation.from_wire(piece)
                if (piece.genesis != self.genesis or piece.owner != self.owner
                        or not SHA256_HEX.fullmatch(str(saved.get("anchor")))):
                    raise ValueError("The saved reservation belongs to another miner")
                if piece.worker != self.worker and not four_cards(self.genesis, piece.issued):
                    # Signed before this miner had a card number (a random first byte): only this piece is left
                    # out, the computed ranges and the last Gold are kept (Fable audit of voie B, nit of finding 3).
                    piece = None
            if (type(done) is not list or any(type(item) is not str or not item.isdigit() for item in done)
                    or type(requests) is not dict
                    or any(not SHA256_HEX.fullmatch(key) or type(value) is not str or not value.isdigit()
                           for key, value in requests.items())
                    or (gold is not None and (type(gold) is not str or not gold.isdigit()))):
                raise ValueError("Malformed saved reservations")
        except (OSError, TypeError, ValueError) as error:
            # Never guess a ticket from a damaged file. A live piece the full node still holds comes back
            # with its next offer ("held"), with the hour it was signed for.
            logging.getLogger(__name__).warning("The saved Light Miner reservations are unreadable: %s", error)
            return
        self.piece, self.anchor = piece, saved.get("anchor") if piece is not None else None
        self.pending = piece is not None and saved.get("pending") is True
        self.done, self.requests, self.gold = done[-DOOR_DONE_RANGES:], requests, gold
        left = saved.get("left")
        self.left = [n for n in self.done if n in left] if type(left) is list else []
        deadlines = saved.get("done_until")
        if type(deadlines) is dict:
            self.done_until = {n: deadlines[n] for n in self.done if type(deadlines.get(n)) is int}

    def _save(self):
        if self.path is None:
            return
        document = dict(schema=self.SCHEMA, genesis=self.genesis, owner=self.owner, anchor=self.anchor,
                        piece=None if self.piece is None else self.piece.wire(), done=self.done,
                        requests=self.requests, gold=self.gold)
        if self.done_until:
            document["done_until"] = self.done_until
        if self.left:
            document["left"] = self.left
        if self.pending:
            document["pending"] = True
        self.path.parent.mkdir(parents=True, exist_ok=True)
        atomic_bytes(self.path, json.dumps(document, sort_keys=True, separators=(",", ":")).encode("ascii") + b"\n")

    def current(self, anchor, now):
        """The live ticket of this plan, or None: no piece, past its hour, already computed, or another plan."""
        with self._lock:
            piece = self.piece
            if (piece is None or self.anchor != anchor or piece.deadline <= now
                    or (not self.pending and str(piece.range) in self.done)):
                return None
            return piece

    def keep(self, piece, anchor, *, pending=False):
        """Written before the miner computes: the hour is the one in this piece, whatever happens next."""
        with self._lock:
            self.piece, self.anchor, self.pending = piece, anchor, pending
            if pending:
                self._save()
                return
            number = str(piece.range)
            if (rules_for(self.genesis).report_audits_from and number in self.done
                    and (number in self.left or self.done_until.get(number, 0) <= piece.issued)):
                self.done.remove(number)
                self.done_until.pop(number, None)
                self.left = [n for n in self.left if n != number]
            self.requests[piece.request] = str(piece.range)
            while len(self.requests) > 16:
                del self.requests[next(iter(self.requests))]
            self._save()

    def discard_pending(self, piece):
        with self._lock:
            if self.pending and self.piece == piece:
                self.piece = self.anchor = None
                self.pending = False
                if self.path is not None and not (self.done or self.requests or self.gold):
                    self.path.unlink(missing_ok=True)
                else:
                    self._save()

    def exclusions(self, now):
        """Undated legacy hints cannot overrule the audit ledger. Keep live signed hours across doors.

        Voie B: the ranges the sibling cards of this identity computed are excluded too, so that a door that has
        not received a sibling's report yet never offers its range again (Fable audit of voie B, finding 9)."""
        with self._lock:
            if not rules_for(self.genesis).report_audits_from:
                own = list(self.done)
            else:
                own = [n for n in self.done if self.done_until.get(n, 0) > now]
        siblings = [n for n in self._sibling_done(now) if n not in own]
        if not siblings:
            return own
        room = min(len(siblings), DOOR_DONE_RANGES // 2)
        return own[-(DOOR_DONE_RANGES - room):] + siblings[-room:]

    def _sibling_files(self):
        if self.card_root is None or self.path is None:
            return []
        own_base = self.card_root if not self.card else self.card_root / f"worker-{self.card}"
        try:
            relative = self.path.parent.relative_to(own_base)
        except ValueError:
            return []
        files = [self.card_root / relative / self.NAME, self.card_root / relative / ahead_name(0)]
        for folder in sorted(self.card_root.glob("worker-*")):
            number = folder.name[len("worker-"):]
            if number.isdigit() and 0 < int(number) < 64:
                files.append(folder / relative / f"light-reservations-w{int(number)}.json")
                files.append(folder / relative / ahead_name(int(number)))
        return [path for path in files if path != self.path]

    def proven_gold(self):
        found = self.proven_golds()
        return found[0] if found else None

    def proven_golds(self, limit=4):
        """The ranges of the last Golds this identity saw accepted: this card's first, then the other cards', distinct,
        at most limit. The door checks each on its own chain; each card keeps its own file, so a card that never won
        showed no proven work and its owner's second ticket was refused (bench zero-doublon41, 20 Dec 2026). An old
        Gold of this card must not hide a recent one of a sibling (Astra, 20 Dec 2026, 16:16)."""
        found = [] if self.gold is None else [self.gold]
        for path in self._sibling_files():
            try:
                with path.open("rb") as source:
                    saved = json.loads(source.read(16385))
            except (OSError, ValueError):
                continue
            if (type(saved) is dict and saved.get("schema") == self.SCHEMA and saved.get("genesis") == self.genesis
                    and saved.get("owner") == self.owner and type(saved.get("gold")) is str
                    and saved["gold"].isdigit() and saved["gold"] not in found):
                found.append(saved["gold"])
            if len(found) >= limit:
                break
        return found[:limit]

    def held_by_a_sibling(self, piece):
        """Whether another card keeps this very ticket: the number of card 32 is also the second one of card 0."""
        for path in self._sibling_files():
            try:
                with path.open("rb") as source:
                    if json.loads(source.read(16385)).get("piece") == piece.wire():
                        return True
            except (OSError, ValueError, AttributeError):
                continue
        return False

    def _sibling_done(self, now):
        """The ranges the other cards of this identity computed, still within their signed hour."""
        found = []
        for path in self._sibling_files():
            try:
                with path.open("rb") as source:
                    saved = json.loads(source.read(16385))
            except (OSError, ValueError):
                continue
            if (type(saved) is not dict or saved.get("schema") != self.SCHEMA or saved.get("genesis") != self.genesis
                    or saved.get("owner") != self.owner or type(saved.get("done")) is not list):
                continue
            deadlines = saved.get("done_until") if type(saved.get("done_until")) is dict else {}
            dated = rules_for(self.genesis).report_audits_from
            found += [n for n in saved["done"][-DOOR_DONE_RANGES:] if type(n) is str and n.isdigit()
                      and (not dated or (type(deadlines.get(n)) is int and deadlines[n] > now))]
        return list(dict.fromkeys(found))

    def _spend(self, number):
        if number not in self.done:
            self.done = (self.done + [number])[-DOOR_DONE_RANGES:]
        self.left = [n for n in self.left if n != number and n in self.done]
        if self.piece is not None and str(self.piece.range) == number:
            if rules_for(self.genesis).report_audits_from:
                self.done_until[number] = self.piece.deadline
                self.done_until = {n: self.done_until[n] for n in self.done if n in self.done_until}
            self.piece = self.anchor = None
            self.pending = False

    def spend(self, number):
        """This range is finished for this miner: its report is staged, or its range was closed by a Gold."""
        with self._lock:
            self._spend(str(number))
            self._save()

    def leave(self, number):
        """Another miner holds this range: never asked for again, but no report of ours will come either."""
        with self._lock:
            self._spend(str(number))
            self.left.append(str(number))
            self._save()

    def reported(self, request, proof=None):
        """The report of this ticket is staged at a full node: the miner takes its next ticket (rule 6)."""
        with self._lock:
            number = self.requests.get(request)
            if (proof and self.piece and self.piece.request == request and rules_for(self.genesis).report_audits_from
                    and proof != self.piece.lease_wire()):
                return  # late acknowledgement from a previous generation
            if number is not None and number not in self.done:
                self._spend(number)
                self._save()

    def accepted_gold(self, request):
        with self._lock:
            number = self.requests.get(request)
            if number is not None and number != self.gold:
                self.gold = number
                self._save()


class CardPlaces:
    """The place of one card among the four of its identity, and the tickets it signed (FOUR_CARDS_FROM).

    A card keeps its folder and its number on this computer (worker-N); the place it signs is another thing. No server
    gives the places out: a place is free when no other computer of the identity has a live ticket on it. The full
    nodes know the tickets, only this file knows which of them this computer signed. It is written before a signed
    ticket leaves, so a restart finds its own again. One file per card, read by its siblings; the place itself is held
    by an operating system lock while the card runs, so two cards of this computer never mine on one place."""
    SCHEMA = "PGN_CARD_PLACE_V1"

    def __init__(self, root, card, genesis, owner):
        self.folder = None if root is None else Path(root) / "card-places"
        self.card, self.genesis, self.owner = card, genesis, owner
        self.place, self.signed = None, {}  # generation -> [number, request, deadline, finished]
        self._lock, self._claim = Lock(), None
        saved = self._read(self._path(card)) if self.folder is not None else None
        if saved is not None:
            self.place, self.signed = saved

    def _path(self, card):
        return self.folder / f"card-{card}.json"

    def _read(self, path):
        try:
            with path.open("rb") as source:
                saved = json.loads(source.read(16385))
            if (type(saved) is not dict or saved.get("schema") != self.SCHEMA or saved.get("genesis") != self.genesis
                    or saved.get("owner") != self.owner):
                return None
            place, signed = saved.get("place"), saved.get("signed")
            if ((place is not None and (type(place) is not int or not 0 <= place < CARD_PLACES)) or type(signed) is not dict
                    or any(type(row) is not list or list(map(type, row)) != [int, str, int, bool]
                           for row in signed.values())):
                return None
            return place, signed
        except (OSError, ValueError):
            return None

    def _save(self, now):
        self.signed = {key: row for key, row in self.signed.items() if row[2] > now}
        if self.folder is None:
            return
        self.folder.mkdir(parents=True, exist_ok=True)
        document = dict(schema=self.SCHEMA, genesis=self.genesis, owner=self.owner, place=self.place, signed=self.signed)
        atomic_bytes(self._path(self.card), json.dumps(document, sort_keys=True, separators=(",", ":")).encode() + b"\n")

    def _siblings(self):
        found = {}
        for path in sorted(self.folder.glob("card-*.json")) if self.folder is not None else ():
            number = path.stem[len("card-"):]
            if number.isdigit() and int(number) != self.card:
                saved = self._read(path)
                if saved is not None:
                    found[int(number)] = saved
        return found

    def mine(self, piece):
        with self._lock:
            return piece.generation in self.signed

    def of_a_sibling(self, piece):
        """Signed by another card of this computer. Before the rule the number says which one."""
        if self.mine(piece):
            return False
        return (any(piece.generation in signed for _, signed in self._siblings().values())
                or (not four_cards(self.genesis, piece.issued)
                    and piece.worker % AHEAD_WORKERS != self.card % AHEAD_WORKERS))

    def signs(self, piece, now):
        """This card has or had this ticket: written before it leaves this computer."""
        with self._lock:
            row = [piece.worker, piece.request, piece.deadline, False]
            if self.signed.get(piece.generation) == row:
                return
            for other in self.signed.values():
                if other[0] == piece.worker:
                    other[3] = True  # one live ticket per number: the one before is over
            self.signed[piece.generation] = row
            self._save(now)

    def forgets(self, piece, now):
        """The full node did not keep it: nobody has this ticket."""
        with self._lock:
            if self.signed.pop(piece.generation, None) is not None:
                self._save(now)

    def finished(self, request, now):
        """No calculation of this ticket is left here: its report is staged, or it was given up."""
        with self._lock:
            rows = [row for row in self.signed.values() if row[1] == request and not row[3]]
            for row in rows:
                row[3] = True
            if rows:
                self._save(now)

    def free(self, now):
        """The places this card may try, in order: its own, its number's, the others. Never one where a sibling has a
        ticket, and last those of siblings that are switched off."""
        siblings = self._siblings().values()
        busy = {row[0] % AHEAD_WORKERS for _, signed in siblings for row in signed.values()
                if row[2] > now and not row[3]}
        theirs = {place for place, _ in siblings}
        order = [place for place in (self.place, self.card) if place is not None and place < CARD_PLACES]
        order += [place for place in range(CARD_PLACES) if place not in order]
        order.sort(key=lambda place: place != self.place and place in theirs)
        return [place for place in order if place not in busy]

    def take(self, place, now):
        """Make this place the card's own on this computer. False: a sibling that runs has it."""
        with self._lock:
            if self._claim is not None and self.place == place:
                return True
            claim = None
            if self.folder is not None:
                self.folder.mkdir(parents=True, exist_ok=True)
                try:
                    claim = open(self.folder / f"place-{place}.lock", "a+b")
                    if os.name == "nt":
                        import msvcrt
                        claim.seek(0)
                        msvcrt.locking(claim.fileno(), msvcrt.LK_NBLCK, 1)
                    else:
                        import fcntl
                        fcntl.flock(claim.fileno(), fcntl.LOCK_EX | fcntl.LOCK_NB)
                except OSError:
                    if claim is not None:
                        claim.close()
                    return False
            self.release()
            self._claim = claim
            if self.place != place:
                self.place = place
                for row in self.signed.values():  # a card moves without a ticket in hand: those left behind are over
                    row[3] = row[3] or row[0] % AHEAD_WORKERS != place
                self._save(now)
            return True

    def release(self):
        """The lock ends with its file, also when the card's process dies."""
        if self._claim is not None:
            self._claim.close()
            self._claim = None


class LightWorkClient:
    @staticmethod
    def configured_fallbacks(profile=()):
        configured = json.loads(os.environ.get("PGN_HORIZON_LIGHT_FALLBACKS", "[]"))
        if type(configured) is not list or not isinstance(profile, (tuple, list)):
            raise ValueError("Invalid pinned gateway fallback profile")
        entries = [*configured, *profile]
        if len(entries) > 3 or any(
            type(item) is not dict or set(item) != {"origin", "pin"}
            or any(type(item[key]) is not str for key in ("origin", "pin"))
            for item in entries
        ):
            raise ValueError("Invalid pinned gateway fallback profile")
        return [(item["origin"], item["pin"]) for item in entries]

    @staticmethod
    def _endpoint(origin, pin):
        endpoint = urlsplit(origin)
        if (endpoint.scheme != "https" or not endpoint.hostname or endpoint.username is not None
                or endpoint.password is not None or endpoint.path not in ("", "/")
                or endpoint.query or endpoint.fragment):
            raise ValueError("Expected an HTTPS work-service origin")
        if not SHA256_HEX.fullmatch(pin):
            raise ValueError("Expected a canonical TLS public-key SHA-256 pin")
        return endpoint.hostname, endpoint.port or 443, pin

    @classmethod
    def verified_peer_endpoint(cls, packet, certificate, genesis, head, anchor, actors, verify):
        from gold_work_identity import verified_identity

        # The packet is a stranger's /v1/status reply: anything but a JSON object is a refusal, not an AttributeError.
        if type(packet) is not dict:
            return None
        try:
            endpoint = verified_identity(packet.get("work_identity"), genesis, head, anchor,
                                         actors, certificate_key_pin(certificate), verify)
            if endpoint is not None:
                cls._endpoint(*endpoint)
            return endpoint
        except (TypeError, ValueError, WorkConnectionError):
            return None

    def __init__(self, origin, genesis, public_key_pin, *, timeout=5, fallbacks=(), owned_work=False,
                 ca_file=None, verified_bootstrap=None, observe_work_retry=None, observe_exchange=None):
        if not SHA256_HEX.fullmatch(genesis):
            raise ValueError("Expected a canonical genesis")
        primary = self._endpoint(origin, public_key_pin)
        if owned_work and primary[0] != "127.0.0.1":
            raise ValueError("An owned Work bootstrap must stay on local Core")
        self._owned_work = primary if owned_work else None
        self._peer_tls = {}
        self._verified_bootstrap = ()
        self._others_asked = False  # see longest_wait
        if verified_bootstrap is not None:
            required = {"origin", "pin", "ca", "fallbacks"}
            if not owned_work or type(verified_bootstrap) is not dict or set(verified_bootstrap) != required:
                raise ValueError("Invalid signed Work bootstrap")
            primary_boot = self._endpoint(verified_bootstrap["origin"], verified_bootstrap["pin"])
            alternatives = (self._endpoint(*item) for item in self.configured_fallbacks(verified_bootstrap["fallbacks"]))
            self._verified_bootstrap = tuple(item for item in dict.fromkeys((primary_boot, *alternatives)) if item != primary)
            trust = ssl.create_default_context(cafile=verified_bootstrap["ca"] or None)
            self._peer_tls.update(dict.fromkeys(self._verified_bootstrap, trust))
        self._gateways = tuple(dict.fromkeys([primary, *(self._endpoint(*endpoint) for endpoint in fallbacks)]))
        # Configured gateway entries at a public DNS name may prove a renewed key through a public authority.
        # Discovered peers and local gateways keep their pin as their only proof.
        self._public_gateways = frozenset(endpoint for endpoint in (*self._gateways, *self._verified_bootstrap)
                                          if endpoint != self._owned_work and public_dns_name(endpoint[0]))
        self._public_tls = None
        self._key_changed = set()
        self._preferred = primary
        self.host, self.port, _ = primary
        self.genesis, self.public_key_pin = genesis, public_key_pin
        self.timeout = timeout
        self._observe_work_retry = observe_work_retry
        # Told of every exchange with a gateway: (host, port, seconds, refused).
        self._observe_exchange = observe_exchange
        # The trust file is read once into memory; _reload_trust() picks up a renewed copy (same key, see
        # gold_gateway_server.renew_owned_certificate) when a verification fails.
        self._ca_bytes = _read_trust(ca_file) if ca_file else None
        self._tls_context = ssl.create_default_context(cadata=self._ca_bytes.decode("ascii")) if ca_file else None
        self._tls_lock = Lock()
        self._kept_connections = {}  # endpoint -> [(when, context, connection)], the newest last
        self._pushed = {}  # endpoint -> [status, when] kept current by a status-next watcher; None: not served
        self._moves, self._moved = 0, Condition(Lock())  # new heads pushed by a node: a waiting miner wakes at once
        self._work_route_lock = Lock()
        self._ca_file = ca_file
        self._door_lock = Lock()
        self._door_tickets = None  # the reservations last used, among those of this card's two numbers
        self._door_stores = {}
        # Voie B: the card this client mines for (0..63). Each worker keeps its own ticket under the same identity.
        self.worker = 0
        self._door_signer = None  # the ticket signer of the door dialogue: it also signs the end of each lease
        self._audit_worker_leases = {}
        self._audit_paired_batches = {}
        self._local_audit_progress = {}
        self._gold_followup_heads = {}
        self.settled_tickets = {}  # request: (head, the owner and roots of its audit) of a ticket settled without a Gold
        # Told of each new head the status calls see (about 40 a minute already): the audit worker looks for its
        # audited reports at once, their rosettes leave before the next Gold (banc zero-doublon21, 20 Dec 2026:
        # posted 32 to 90 s after the block, two Golds had passed). No call is added for it.
        self.head_watchers = []
        self._seen_head = None
        self.gold_target_q16 = None  # the Gold target of the next block, last told by the node (compute_planned)
        self.ticket_targets = None  # the targets of the last blocks: the one of its start judges a ticket

    def _reload_trust(self, used):
        """A fresh trust context when the trust file changed since it was read, else None.

        Only the context built from ca_file is reloaded, and only when its bytes changed: the local
        gateway renews its loopback certificate at start (same key), and OpenSSL trusts a self-signed
        certificate only as the exact copy it holds. The key pin is still checked after the handshake.
        """
        if self._ca_file is None:
            return None
        try:
            data = _read_trust(self._ca_file)
        except (OSError, ValueError):
            return None
        with self._tls_lock:
            if used is not self._tls_context or data == self._ca_bytes:
                return None
            try:
                fresh = ssl.create_default_context(cadata=data.decode("ascii"))
            except (ssl.SSLError, ValueError, UnicodeDecodeError):
                return None
            self._ca_bytes, self._tls_context = data, fresh
            return fresh

    @property
    def preferred_gateway(self):
        return self._preferred

    @property
    def door_dialogue(self):
        """True for a Light Miner alone on an issuer-free chain: no local node signs or relays for it, so it
        signs its own reservations and deposits them at a full node that serves Light Miners (a door)."""
        return self._owned_work is None and rules_for(self.genesis).self_reservation

    @property
    def signs_own_reservations(self):
        """True on an issuer-free chain: whatever node it uses, a Light Miner signs its own reservations with
        its protected work key."""
        return rules_for(self.genesis).self_reservation

    @property
    def gold_followup_head(self):
        return self._gold_followup_heads.get(self._preferred)

    def _gold_followup_gateway(self, head_hash):
        gateway = self._preferred
        if self._gold_followup_heads.get(gateway) != head_hash:
            raise WorkServiceUnavailable("The selected gateway has not verified Gold follow-ups at this head")
        return gateway

    def _exchange(self, method, route, schema, payload=None):
        response, _ = self._exchange_with_gateway(method, route, schema, payload)
        return response

    def _gateway_order(self, first=None):
        active = self._gateways
        if first is None:
            first = self._preferred if self._preferred in active else active[0]
        return (first, *(gateway for gateway in active if gateway != first))

    def _exchange_with_gateway(self, method, route, schema, payload=None, *, skip=None):
        gateways = tuple(gateway for gateway in self._gateway_order() if gateway != skip)
        if not gateways:
            raise WorkServiceUnavailable("No other work gateway is configured")
        preferred = gateways[0]
        held = None
        refresh_gateway = None
        for endpoint in gateways:
            try:
                response = self._exchange_at(endpoint, method, route, schema, payload)
            except WorkServiceUnavailable as error:
                # Another relay can allocate independently once this request has gone out.
                if route in ("/v1/open-audit-work", "/v1/compact-audit-take") and not (
                        isinstance(error, _WorkTransportUnavailable) and not error.request_started):
                    raise
                last_error = error
                if isinstance(error, (_RetryableWorkResponse, WorkHeadChanged)):
                    refresh_gateway = endpoint
            except WorkConnectionError as error:
                # One broken gateway must not hide the next one.
                if route != "/v1/status":
                    raise
                last_error = WorkServiceUnavailable(str(error), http_status=(error.observation or {}).get("http_status"))
                last_error.observation = error.observation
            else:
                if route == "/v1/status" and not response["ready"]:
                    held = response if held is None else held
                    continue
                self._preferred = endpoint
                return response, endpoint
        if held is not None:
            return held, None
        if refresh_gateway is not None and self._preferred == preferred:
            self._preferred = refresh_gateway
        raise last_error

    def _exchange_at(self, endpoint, method, route, schema, payload):
        pushed = route == "/v1/status" and method == "GET" and payload is None
        if pushed:
            status = self._pushed_status(endpoint)
            if status is not None:
                return status
        others = endpoint != self._owned_work  # a gateway of this computer passes the question on to a node
        try:
            try:
                response = self._exchange_once(endpoint, method, route, schema, payload, True)
            except _StaleConnection:
                response = self._exchange_once(endpoint, method, route, schema, payload, False)
        except _WorkTransportUnavailable as error:
            others = others and (error.request_started or endpoint[0] != "127.0.0.1")
            raise
        finally:
            self._others_asked = self._others_asked or others
        if pushed and response.get("status_next") is True:
            self._watch_head(endpoint, response)
        return response

    def _pushed_status(self, endpoint):
        with self._tls_lock:
            entry = self.__dict__.get("_pushed", {}).get(endpoint)
            if entry is None or entry[0] is None or perf_counter() - entry[1] > PUSHED_FRESH_SECONDS:
                return None
            return dict(entry[0])

    def _watch_head(self, endpoint, status):
        """Keep a status-next question open with this node, at most PUSH_WATCHERS nodes."""
        with self._tls_lock:
            pushed = self.__dict__.setdefault("_pushed", {})
            if endpoint in pushed or len(pushed) >= PUSH_WATCHERS:
                return
            pushed[endpoint] = [dict(status), perf_counter()]
        Thread(target=self._head_watcher, args=(endpoint,), name="light-head-push", daemon=True).start()

    def _head_watcher(self, endpoint):
        failures = 0
        while True:
            with self._tls_lock:
                entry = self._pushed[endpoint]
                after = None if entry[0] is None else entry[0]["head_hash"]
            if after is None:
                try:
                    status = self._exchange_once(endpoint, "GET", "/v1/status", "PGN_LIGHT_STATUS_V1", None, False)
                except (WorkConnectionError, _StaleConnection):
                    sleep(min(5.0, 0.5 * 2 ** failures))
                    failures += 1
                    continue
            else:
                try:
                    try:
                        status = self._exchange_once(endpoint, "POST", "/v1/status-next", "PGN_LIGHT_STATUS_V1",
                                                     {"after": after}, True)
                    except _StaleConnection:
                        status = self._exchange_once(endpoint, "POST", "/v1/status-next", "PGN_LIGHT_STATUS_V1",
                                                     {"after": after}, False)
                except WorkConnectionError as error:
                    if (getattr(error, "observation", None) or {}).get("http_status") in (400, 404):
                        with self._tls_lock:
                            entry[0] = None
                            entry[1] = float("-inf")
                        return  # an older node: /v1/status as before, never asked again
                    with self._tls_lock:
                        entry[0] = None
                    failures += 1
                    sleep(min(5.0, 0.5 * 2 ** failures))
                    continue
            failures = 0
            with self._tls_lock:
                before = None if entry[0] is None else entry[0].get("head_hash")
                entry[0], entry[1] = dict(status), perf_counter()
            if before is not None and status.get("head_hash") != before:
                with self._moved:
                    self._moves += 1
                    self._moved.notify_all()
                # The pushed block reaches the head watchers too, not only the next status call. Bench zero-doublon57
                # (WIZZ, 21 Dec 2026): the audit lookup of a miner computing its ticket slept up to 60 s past the block
                # that opened its own report; its audits began 81 s late and the report passed 4 blocks unaudited.
                self._head_seen(status)

    def head_moves(self):
        """How many new heads the nodes pushed so far (0 when none pushes: older nodes)."""
        with self._moved:
            return self._moves

    def wait_head_move(self, seen, seconds):
        """Wait up to seconds for a new head after the count seen. True when one came (bench 53, 21 Dec 2026: a
        miner without work slept 1, 2, 4, 8 then 15 s blind, and lost up to 30 s after the block that gave it some)."""
        with self._moved:
            return self._moved.wait_for(lambda: self._moves != seen, max(0.0, seconds))

    def _kept_connection(self, endpoint, context):
        """The newest connection kept for this node with this TLS context, if it is fresh enough."""
        now = perf_counter()
        with self._tls_lock:
            kept = self._kept_connections.get(endpoint, [])
            while kept:
                when, used, connection = kept.pop()
                if used is context and now - when < CONNECTION_IDLE_SECONDS and connection.sock is not None:
                    return connection
                connection.close()
        return None

    def _keep_connection(self, endpoint, context, connection):
        with self._tls_lock:
            kept = self._kept_connections.setdefault(endpoint, [])
            kept.append((perf_counter(), context, connection))
            while len(kept) > CONNECTIONS_KEPT:
                kept.pop(0)[2].close()

    def _exchange_once(self, endpoint, method, route, schema, payload, reuse):
        body = None if payload is None else json.dumps(payload, separators=(",", ":")).encode("utf-8")
        headers = {"Accept": "application/json"}
        if body is not None:
            headers["Content-Type"] = "application/json"
        host, port, pin = endpoint
        with self._tls_lock:
            if self._tls_context is None:
                self._tls_context = ssl.create_default_context()
            context = self._peer_tls.get(endpoint, self._tls_context)
            key_changed = endpoint in self._key_changed
        if key_changed:
            # Its key already changed: go straight to the public authority's check.
            context = self._public_authority_tls()
        connection = self._kept_connection(endpoint, context) if reuse and not key_changed else None
        reused = connection is not None
        if not reused:
            connection = HTTPSConnection(host, port, timeout=self.timeout, context=context)
        http_status = None
        request_started = False
        started = perf_counter()
        cut = False
        verdict = False
        keep = stale = False

        def annotate(error):
            error.at(endpoint, route, http_status)
            if (self._observe_work_retry is not None and route in ("/v1/planned-work", "/v1/owned-work-reserve")
                    and http_status != 409 and isinstance(error, (WorkNotAssigned, WorkServiceUnavailable))):
                self._observe_work_retry(error)
            return error

        try:
            if not reused:  # a kept connection was checked when it was opened
                try:
                    connection.connect()
                except ssl.SSLCertVerificationError:
                    renewed = self._reload_trust(context)
                    if renewed is None:
                        with self._tls_lock:
                            self._key_changed.discard(endpoint)  # The next exchange tries the pinned path again.
                        raise
                    # The gateway renewed its own certificate since this miner started: same key, new file.
                    connection.close()
                    context = renewed
                    connection = HTTPSConnection(host, port, timeout=self.timeout, context=context)
                    try:
                        connection.connect()
                    except ssl.SSLError:
                        with self._tls_lock:
                            self._key_changed.discard(endpoint)
                        raise
                except ssl.SSLError:
                    with self._tls_lock:
                        self._key_changed.discard(endpoint)  # The next exchange tries the pinned path again.
                    raise
                certificate = connection.sock.getpeercert(binary_form=True)
                if not certificate or not compare_digest(certificate_key_pin(certificate), pin):
                    if endpoint not in self._public_gateways:
                        raise WorkServiceUnavailable("Work-service public-key pin differs")
                    public = self._public_authority_tls()
                    if context is not public:
                        # The pinned path may trust a private authority: verify again with public authorities only.
                        connection.close()
                        connection = HTTPSConnection(host, port, timeout=self.timeout, context=public)
                        try:
                            connection.connect()
                        except ssl.SSLError as error:
                            raise WorkServiceUnavailable("Work-service public-key pin differs") from error
                        if not connection.sock.getpeercert(binary_form=True):
                            raise WorkServiceUnavailable("Work-service public-key pin differs")
                    with self._tls_lock:
                        self._key_changed.add(endpoint)
                    _note_key_change(host, port)
            settimeout = getattr(connection.sock, "settimeout", None)
            if callable(settimeout):
                settimeout(max(self.timeout, READ_TIMEOUT_SECONDS))
            request_started = True
            connection.request(method, route, body=body, headers=headers)
            with connection.getresponse() as reply:
                http_status = reply.status
                if reply.status == 409:
                    # A replayed round, or a report whose range the node already sees closed (its Gold in a
                    # block): nothing is left to send for it.
                    named = None
                    if route == "/v1/planned-report" or (route == "/v1/planned-work" and payload
                                                         and "ticket_authorization" in payload):
                        fields = _planned_work_error_fields(reply) or {}
                        named = fields.get("error") if fields.get("schema") == "PGN_LIGHT_ERROR_V1" and len(
                            fields) == 2 else None
                    if named == "identity_place_held":
                        raise _PlaceHeld()
                    if named == "identity_place_shared":
                        raise WorkPlaceShared("Another computer of this identity mines on this place too")
                    if named == "round_already_audited":
                        raise WorkRoundAlreadyAudited("The report for this issued Gold round has already been audited")
                    raise WorkHeadChanged("The requested Gold head changed")
                if reply.status == 410 and route == "/v1/planned-work" and payload and "ticket_authorization" in payload:
                    fields = _planned_work_error_fields(reply) or {}
                    scope = {field: payload.get(field) for field in ("head_hash", "work_epoch", "actor_script", "round")}
                    issuer = fields.get("issuer")
                    if isinstance(issuer, str) and fields == {"schema": "PGN_LIGHT_ERROR_V1", "error": "work_route_retired",
                                                              "issuer": issuer, **scope}:
                        result = WorkServiceUnavailable("The issuer retired an unissued Work route")
                        result.retired_work_route = dict(scope, issuer=issuer)
                        raise result
                if reply.status in (429, 502, 503, 504):
                    if (reply.status == 503 and route in ("/v1/planned-work", "/v1/planned-report")
                            and _planned_work_error_fields(reply) == {
                                "schema": "PGN_LIGHT_ERROR_V1", "error": "self_reservation_not_admitted"}):
                        verdict = True  # The node answered: Core's verdict, retried as before, not a refusal.
                    raise _RetryableWorkResponse(f"Work service returned HTTP {reply.status}", http_status=reply.status)
                if reply.status == 400 and route == "/v1/planned-work":
                    code = _planned_work_bad_request_code(reply)
                    message = "Work service returned HTTP 400"
                    if code is not None:
                        message += f" ({code})"
                    refusal = WorkConnectionError(message)
                    refusal.planned_refusal = code  # only the known, bounded public error names
                    raise refusal
                scope_denied = reply.status == 403 and route in (
                    "/v1/planned-work", "/v1/planned-report", "/v1/owned-work-reserve")
                receipt_rejected = reply.status == 400 and route == "/v1/compact-receipts-stage"
                answer_refused = (reply.status == 400 and route == "/v1/compact-audit-reply"
                                  and "local" not in (payload or {}))
                offer_refused = reply.status == 400 and route == "/v1/compact-audit-offer"
                open_offer = (payload or {}).get("job", {}).get("open") is True
                if (reply.status == 400 and route == "/v1/compact-audit-take" and "limit" in (payload or {})
                        and "worker" not in payload):
                    raise WorkAuditPoolUnavailable("Gateway declined the signed compact audit pool request")
                if reply.status != 200 and not (scope_denied or receipt_rejected or answer_refused or offer_refused):
                    raise WorkConnectionError(f"Work service returned HTTP {reply.status}")
                if (reply.getheader("Content-Type") or "").split(";")[0].strip().lower() != "application/json":
                    if offer_refused and open_offer:
                        raise WorkAuditPoolUnavailable("Gateway declined the signed compact audit pool request")
                    raise WorkConnectionError("Unexpected work-service response type")
                response_limit = MAX_BODY
                if route == "/v1/compact-receipts-collect":
                    response_limit += 2 * payload["max_bytes"]
                if route == "/v1/compact-audit-take" and type((payload or {}).get("limit")) is int:
                    response_limit *= min(AUDIT_SLOTS_PER_TICKET,max(1,payload["limit"]))
                length = reply.length
                if length is not None and length > response_limit:
                    raise WorkConnectionError("Work-service response exceeded its limit")
                data = reply.read(response_limit + 1)
                if length is not None and len(data) < length:
                    cut = True
                    raise _WorkTransportUnavailable("Work-service connection ended during the response",
                                                    request_started=request_started)
                if len(data) > response_limit:
                    raise WorkConnectionError("Work-service response exceeded its limit")
                response = json.loads(data)
                keep = getattr(reply, "will_close", True) is False  # read to its end, and the node keeps it open
                if receipt_rejected:
                    if response == {"schema": "PGN_LIGHT_ERROR_V1", "error": "invalid_scope"}:
                        raise WorkReceiptRejected("The gateway declined the compact receipt at this head")
                    raise WorkConnectionError("Work service returned HTTP 400")
                if offer_refused:
                    if response == {"schema": "PGN_LIGHT_ERROR_V1", "error": "invalid_scope"}:
                        raise WorkAuditOfferRejected("The issuer declined this exact audit offer")
                    if open_offer:
                        raise WorkAuditPoolUnavailable("Gateway declined the signed compact audit pool request")
                    raise WorkConnectionError("Work service returned HTTP 400")
                if answer_refused:
                    if response == {"schema": "PGN_LIGHT_ERROR_V1", "error": "invalid_scope"}:
                        raise WorkAuditAnswerRefused("The relay no longer takes this audit answer")
                    raise WorkConnectionError("Work service returned HTTP 400")
                if scope_denied:
                    if response == {"schema": "PGN_LIGHT_ERROR_V1", "error": "actor_or_round_not_assigned"}:
                        raise WorkNotAssigned("The Gold plan has no assignment for this wallet and round")
                    if response == {"schema": "PGN_LIGHT_ERROR_V1", "error": "ticket_plan_inactive"}:
                        raise WorkPlanInactive("The ticket plan is unavailable at the requested head")
                    raise WorkConnectionError("Work service returned HTTP 403")
        except (OSError, IncompleteRead) as error:
            if reused and http_status is None and not isinstance(error, TimeoutError):
                stale = True  # closed by the node while it was idle: asked again on a new connection
                raise _StaleConnection() from error
            cut = True
            raise annotate(_WorkTransportUnavailable("Work-service connection failed",
                                                     request_started=request_started)) from error
        except ValueError as error:
            raise annotate(WorkConnectionError("Malformed work-service response")) from error
        except WorkConnectionError as error:
            annotate(error)
            raise
        finally:
            if keep:
                self._keep_connection(endpoint, context, connection)
            else:
                connection.close()
            if cut or (http_status in (502, 503, 504) and not verdict):
                with self._tls_lock:
                    cached = self.__dict__.get("_pushed", {}).get(endpoint)
                    if cached is not None:
                        cached[0] = None
            if not stale:
                self._report_exchange(host, port, perf_counter() - started, http_status, cut, route, verdict=verdict)
        if (not isinstance(response, dict) or response.get("schema") != schema
                or response.get("genesis") != self.genesis
                or not SHA256_HEX.fullmatch(str(response.get("head_hash", "")))
                or type(response.get("head_height")) is not int or response["head_height"] < 0
                or type(response.get("ready")) is not bool):
            raise annotate(WorkConnectionError("Unexpected work-service observation"))
        return response

    def _public_authority_tls(self):
        with self._tls_lock:
            if self._public_tls is None:
                self._public_tls = public_authority_context()
            return self._public_tls

    def _report_exchange(self, host, port, seconds, http_status, cut, route=None, *, verdict=False):
        """Time one exchange where the miner waited for it.

        Without an HTTP answer, cut off, or answered "busy, try later", it counts as refused; a "try later" that
        names Core's verdict on a self reservation (verdict) is an answer, not a refusal.
        """
        if self._observe_exchange is None:
            return
        refused = cut or http_status is None or (http_status in (429, 502, 503, 504) and not verdict)
        try:
            self._observe_exchange(host, port, max(0.0, seconds), refused, route=route)
        except Exception:  # A measure never stops an exchange.
            pass

    def _owned_work_status(self, *, prefer_native_work=True):
        owned = self._owned_work
        try:
            status = self._exchange_at(owned, "GET", "/v1/status", "PGN_LIGHT_STATUS_V1", None)
        except WorkConnectionError:
            recovered = self._bootstrap_status()
            if recovered is None:
                self._gateways = (owned,)
                raise
            return recovered
        if not status["ready"]:
            return self._bootstrap_status() or self._hold_owned_work(status)
        local_issuer = status.get("work_issuer_ready") is True
        if local_issuer and prefer_native_work and status.get("native_owned_work") is True:
            self._preferred = owned
            self._gateways = tuple(dict.fromkeys((owned, *self._gateways)))
            return status, owned
        if local_issuer and "work_epoch" not in status:
            self._preferred = owned
            self._gateways = (owned,)
            return status, owned
        try:
            directory = self._exchange_at(owned, "GET", "/v1/work-peers", "PGN_GOLD_WORK_PEERS_V1", None)
        except WorkConnectionError:
            recovered = self._bootstrap_status()
            if recovered is None:
                self._gateways = (owned,)
                raise
            return recovered
        if directory["head_hash"] != status["head_hash"]:
            self._gateways = (owned,)
            raise WorkHeadChanged("The native Work peer directory changed head")
        discovered = []
        peers = directory.get("peers")
        for item in peers[:3] if type(peers) is list else ():
            if type(item) is not dict or set(item) != {"origin", "pin", "certificate"}:
                continue
            try:
                endpoint = self._endpoint(item["origin"], item["pin"])
                if endpoint == owned or type(item["certificate"]) is not str or len(item["certificate"]) > 8192:
                    continue
                if certificate_key_pin(ssl.PEM_cert_to_DER_cert(item["certificate"])) != endpoint[2]:
                    continue
                with self._tls_lock:
                    if endpoint not in self._peer_tls:
                        if len(self._peer_tls) >= 16:
                            continue
                        self._peer_tls[endpoint] = ssl.create_default_context(cadata=item["certificate"])
                discovered.append(endpoint)
            except (TypeError, ValueError, OSError, WorkConnectionError):
                continue
        for peer in sorted(dict.fromkeys(discovered), key=lambda candidate: candidate != self._preferred):
            try:
                remote = self._exchange_at(peer, "GET", "/v1/status", "PGN_LIGHT_STATUS_V1", None)
            except WorkConnectionError:
                continue
            if remote["ready"] and remote["head_hash"] == status["head_hash"] and remote.get("work_issuer_ready") is True:
                self._preferred = peer
                self._gateways = tuple(dict.fromkeys([*discovered, *([owned] if local_issuer else [])]))
                return remote, peer
        if local_issuer:
            self._gateways = (owned,)
            self._preferred = owned
            return status, owned
        held = {key: status[key] for key in ("schema", "genesis", "head_hash", "head_height")} | {"ready":False}
        return self._bootstrap_status() or self._hold_owned_work(held)

    def _hold_owned_work(self, status):
        self._preferred = self._owned_work
        self._gateways = (self._owned_work,)
        return status, None

    def _bootstrap_status(self):
        for endpoint in self._verified_bootstrap:
            try:
                status = self._exchange_at(endpoint, "GET", "/v1/status", "PGN_LIGHT_STATUS_V1", None)
            except WorkConnectionError:
                continue
            if status["ready"] and status.get("work_issuer_ready", True) is True:
                self._preferred = endpoint
                self._gateways = self._verified_bootstrap
                return status, endpoint
        return None

    def longest_wait(self):
        """Seconds between two questions while the network is not ready. Ever longer waits spare the nodes of others.
        When the last question reached none of them (this computer's own node, or its gateway that does not listen
        yet), it cost nobody anything: the card starts as soon as they are there (WIZZ, 26 Dec 2026: up to 16 s lost
        at each start)."""
        others, self._others_asked = self._others_asked, False
        return 30.0 if others else 1.0

    def status(self, *, gateway=None, prefer_native_work=True):
        status, _ = self._status_observation(gateway=gateway, prefer_native_work=prefer_native_work)
        return status

    def _status_observation(self, *, gateway=None, prefer_native_work=True):
        if gateway is None and self._owned_work is not None:
            status, gateway = self._owned_work_status(prefer_native_work=prefer_native_work)
        elif gateway is None:
            status, gateway = self._exchange_with_gateway("GET", "/v1/status", "PGN_LIGHT_STATUS_V1")
        else:
            self._require_gateway(gateway)
            status = self._exchange_at(gateway, "GET", "/v1/status", "PGN_LIGHT_STATUS_V1", None)
        if gateway != self._owned_work and "native_owned_work" in status:
            status = dict(status)
            del status["native_owned_work"]
        if "ticket_plan_rounds" in status:
            rounds = status["ticket_plan_rounds"]
            if "ticket_plan" not in status or type(rounds) is not int or not 0 < rounds < 2**32:
                raise WorkConnectionError("Unexpected Gold ticket plan round limit")
        if "ticket_work_rounds" in status:
            limit = status["ticket_work_rounds"]
            rounds = status.get("ticket_plan_rounds")
            if rounds is None or type(limit) is not int or not rounds <= limit < 2**32:
                raise WorkConnectionError("Unexpected Gold ticket reserve limit")
        if "ticket_plan" in status:
            plan = status["ticket_plan"]
            if (status.get("archive_free_gold") is not True or not status["ready"] or type(plan) is not dict
                    or type(plan.get("anchor")) is not str or not SHA256_HEX.fullmatch(plan["anchor"])
                    or plan["anchor"] == "0" * 64 or type(plan.get("anchor_height")) is not int
                    or not 0 <= plan["anchor_height"] <= status["head_height"]
                    or (plan["anchor_height"] == 0) != (plan["anchor"] == self.genesis)):
                raise WorkConnectionError("Unexpected active Gold ticket plan")
        if "gold_followups" in status and (
            type(status["gold_followups"]) is not bool or "ticket_plan" not in status
        ):
            raise WorkConnectionError("Unexpected audited Gold follow-up capability")
        if "work_epoch" in status:
            epoch = status["work_epoch"]
            if (not status["ready"] or type(epoch) is not dict or set(epoch) != {"identity", "width", "issuers"}
                    or not isinstance(epoch["identity"], str) or not SHA256_HEX.fullmatch(epoch["identity"])
                    or type(epoch["width"]) is not int or not 1 <= epoch["width"] < 2**32
                    or type(epoch["issuers"]) is not list or not epoch["issuers"]
                    or any(not isinstance(issuer, str) or not AUDIT_SCRIPT.fullmatch(issuer) for issuer in epoch["issuers"])
                    or epoch["issuers"] != sorted(set(epoch["issuers"]))
                    or (status.get("work_issuer_ready") is True and status.get("work_issuer") not in epoch["issuers"])):
                raise WorkConnectionError("Unexpected authenticated Work epoch")
        if gateway is not None:
            self._audit_worker_leases[gateway] = status.get("compact_audit_worker_leases") is True
            self._audit_paired_batches[gateway] = status.get("compact_audit_paired_batches") is True
            self._local_audit_progress[gateway] = status.get("compact_local_audit_progress") is True
            self._gold_followup_heads[gateway] = status["head_hash"] if status.get("gold_followups") is True else None
        self._head_seen(status)
        return status, gateway

    def _head_seen(self, status):
        head = status.get("head_hash") if status.get("ready") is True else None
        if head is not None and type(status.get("gold_target_q16")) is int and status["gold_target_q16"] > 0:
            self.gold_target_q16 = status["gold_target_q16"]
        if head is not None:
            self.ticket_targets = read_ticket_targets(status.get("ticket_targets"))
        if head is None or head == self._seen_head:
            return
        self._seen_head = head
        for watch in list(self.head_watchers):
            try:
                watch(head)
            except Exception:
                pass  # a watcher never fails a status call

    def confirm_work_head(self, head):
        """Recheck an already validated work plan without rebuilding the status view."""
        _id(head)
        endpoint = self.preferred_gateway
        try:
            status = self._exchange_at(endpoint, "POST", "/v1/work-view", "PGN_LIGHT_WORK_VIEW_V1",
                                       {"kind": "head", "head_hash": head})
        except WorkConnectionError:
            return False
        return status["ready"] and status["head_hash"] == head and status.get("kind") == "head"

    def planned_audit_ticket(self, auditor, head_hash, after=None, *, pending_only=False, batch_recheck=False):
        _script(auditor)
        _id(head_hash)
        if after is not None and (type(after) is not int or not 0 <= after < 2**64):
            raise ValueError("Expected an exact Gold range cursor")
        if type(batch_recheck) is not bool:
            raise ValueError("Expected a boolean batch recheck capability")
        payload = dict(auditor=auditor, head_hash=head_hash, after=after, pending_only=pending_only)
        if batch_recheck:
            payload["batch_recheck"] = True
        receipt = self._exchange("POST", "/v1/planned-audit-ticket", "PGN_LIGHT_PLANNED_AUDIT_TICKET_V1", payload)
        if not receipt["ready"] or receipt["head_hash"] != head_hash:
            raise WorkServiceUnavailable("The Gold audit queue moved")
        job = receipt["work"]
        if job is None:
            return None
        if (type(job) is not dict or any(not isinstance(job.get(key), str) or not SHA256_HEX.fullmatch(job[key])
                         for key in ("request_id", "ticket_id", "report_root"))
                or type(job.get("slot")) is not int or job["slot"] not in (0, 1)
                or type(job.get("round")) is not int or not 0 <= job["round"] < 2**32
                or not isinstance(job.get("report_signature"), str)
                or not isinstance(job.get("range"), str) or not DECIMAL.fullmatch(job["range"])
                or not (after if after is not None else -1) < int(job["range"]) < 2**64
                or (job.get("nonce") is not None and (not isinstance(job["nonce"], str)
                    or not SHA256_HEX.fullmatch(job["nonce"])))):
            raise WorkConnectionError("Invalid Genesis audit assignment")
        _script(job["owner"])
        if audit_batch_anchor(job, auditor) is not None and not batch_recheck:
            raise WorkConnectionError("The batch recheck capability was not requested")
        request = _tagged_hash("PGN/TICKET-LANE-REQUEST/1",
                               _id(self.genesis) * 2 + struct.pack("<Q", int(job["range"])))
        if job["request_id"] != request or job["ticket_id"] != _tagged_hash("PGN/TICKET-LANE-TICKET/1", _id(request)):
            raise WorkConnectionError("Audit assignment differs from its derived range")
        if job.get("quotes") is not None:
            genesis_audit_seed(self.genesis, request, job["report_root"], job["quotes"])
            if job.get("nonce") is None:
                raise WorkConnectionError("Audit assignment is missing its local slot")
        return job

    def submit_planned_audit_nonce(self, head_hash, request_id, slot, nonce, signature):
        for value in (head_hash, request_id, nonce):
            _id(value)
        if type(slot) is not int or slot not in (0, 1) or type(signature) is not str:
            raise ValueError("Expected a signed Genesis audit nonce")
        fields = dict(request_id=request_id, slot=slot, nonce=nonce)
        result = self._exchange("POST", "/v1/planned-audit-nonce", "PGN_LIGHT_PLANNED_AUDIT_NONCE_V1",
                                dict(head_hash=head_hash, signature=signature, **fields))
        if (not result["ready"] or result["head_hash"] != head_hash
                or any(result.get(field) != value for field, value in fields.items())):
            raise WorkConnectionError("Gateway did not acknowledge the exact audit nonce")
        return result

    def planned_audit_state(self, head_hash, request_id):
        _id(head_hash)
        _id(request_id)
        result = self._exchange("POST", "/v1/planned-audit-state", "PGN_LIGHT_PLANNED_AUDIT_STATE_V1",
                                dict(head_hash=head_hash, request_id=request_id))
        audit = result.get("audit")
        states = ([], [0], [1], [0, 1])
        if (not result["ready"] or result["head_hash"] != head_hash or result.get("request_id") != request_id
                or type(audit) is not dict or audit.get("committed") not in states
                or audit.get("revealed") not in states or type(audit.get("released")) is not bool
                or (audit["committed"] == [0, 1]) != isinstance(audit.get("release_id"), str)
                or isinstance(audit.get("release_id"), str) and not SHA256_HEX.fullmatch(audit["release_id"])
                or audit["released"] and audit["committed"] != [0, 1]
                or audit["revealed"] and not audit["released"]):
            raise WorkConnectionError("Invalid Gold audit dialogue state")
        if "batch_anchor" in audit:
            try:
                _id(audit["batch_anchor"])
            except ValueError as error:
                raise WorkConnectionError("Invalid Gold audit batch anchor") from error
        return audit

    def planned_owner_opening(self, owner, head_hash):
        _script(owner)
        _id(head_hash)
        result = self._exchange("POST", "/v1/planned-owner-opening", "PGN_LIGHT_PLANNED_OWNER_OPENING_V1",
                                dict(head_hash=head_hash, owner=owner))
        if not result["ready"] or result["head_hash"] != head_hash:
            raise WorkServiceUnavailable("The Gold report opening queue moved")
        work = result.get("work")
        fields = {"request_id", "ticket", "report_root"}
        if work is not None and (type(work) is not dict or not fields <= work.keys() <= fields | {"round"}
                or any(not isinstance(work[key], str) or not SHA256_HEX.fullmatch(work[key]) for key in fields)
                or ("round" in work and (type(work["round"]) is not int or not 0 <= work["round"] < 2**32))):
            raise WorkConnectionError("Invalid Gold report opening assignment")
        return work

    def planned_owner_gold(self, owner, head_hash, after, queue):
        _script(owner)
        _id(head_hash)
        if type(after) is not int or not 0 <= after < 2**63:
            raise ValueError("Expected an exact Gold publication cursor")
        if queue is not None:
            _id(queue)
        result = self._exchange("POST", "/v1/planned-owner-gold", "PGN_LIGHT_PLANNED_OWNER_GOLD_V1",
                                dict(head_hash=head_hash, owner=owner, after=after, queue=queue))
        if not result["ready"] or result["head_hash"] != head_hash:
            raise WorkServiceUnavailable("The Gold publication queue moved")
        reported_queue = result.get("queue")
        if not isinstance(reported_queue, str) or not SHA256_HEX.fullmatch(reported_queue):
            raise WorkConnectionError("Invalid Gold publication queue identity")
        work = result.get("work")
        fields = {"request_id", "ticket", "report_root"}
        if (work is not None and (type(work) is not dict or work.keys() != fields | {"cursor"}
                or any(not isinstance(work[key], str) or not SHA256_HEX.fullmatch(work[key]) for key in fields)
                or type(work["cursor"]) is not int
                or not (after if queue == reported_queue else 0) < work["cursor"] < 2**63)):
            raise WorkConnectionError("Invalid Gold publication assignment")
        return reported_queue, work

    def planned_gold_work(self, head_hash, request_id, *, claim=None, scientific_root=None, commitment=None,
                          gold_candidate=None, report=None):
        _id(head_hash)
        _id(request_id)
        payload = dict(head_hash=head_hash, request_id=request_id)
        if gold_candidate is not None:
            validate_gold_candidate(gold_candidate)
            _id(scientific_root)
            if claim is None and commitment != scientific_root:
                raise ValueError("A follow-up Gold must reuse its audited report commitment")
            payload.update(gold_candidate=gold_candidate, scientific_root=scientific_root, commitment=commitment)
        if claim is not None:
            _id(scientific_root)
            _id(commitment)
            if type(claim) is not str or not 0 < len(claim) <= MAX_GOLD_CLAIM_HEX:
                raise ValueError("Expected a bounded compact Gold claim")
            payload.update(claim=claim, scientific_root=scientific_root, commitment=commitment)
        elif gold_candidate is None and (scientific_root is not None or commitment is not None):
            raise ValueError("Compact Gold work requires a signed report claim")
        gateway = self._assigned_work_gateway(head_hash, report) if report is not None else None
        if gateway is None and gold_candidate is not None:
            gateway = self._gold_followup_gateway(head_hash)
        params = ("POST", "/v1/planned-gold-work", "PGN_LIGHT_GOLD_WORK_V1", payload)
        result = self._exchange(*params) if gateway is None else self._exchange_at(gateway, *params)
        work = result.get("work")
        settlements = result.get("settlement_count")
        compact = claim is not None or gold_candidate is not None
        if (not result["ready"] or result["head_hash"] != head_hash or type(work) is not dict
                or work.get("genesis") != self.genesis or work.get("parent") != head_hash
                or work.get("request_id") != request_id or work.get("height") != result["head_height"] + 1
                or work.get("accepted") is not False or not isinstance(result.get("commitment"), str)
                or not SHA256_HEX.fullmatch(result["commitment"])
                or type(settlements) is not int
                or work.get("gold_candidate") != gold_candidate
                or ("claimed_gold_block" in work and (gold_candidate is None
                    or not isinstance(work["claimed_gold_block"], str)
                    or not SHA256_HEX.fullmatch(work["claimed_gold_block"])))
                or (not compact and not 1 <= settlements <= 32)
                or (compact and (settlements != 0 or result["commitment"] != commitment
                                  or work.get("report_root") != scientific_root))):
            raise WorkConnectionError("Invalid planned Gold work response")
        if gateway is not None:
            return dict(result, publication_gateway=gateway)
        return result

    def stage_compact_report(self, anchor, head_hash, report, signature, *, early_ack=None, deposit=None,
                             rosettes=None):
        """Hand over a finished report, with the proofs of its near misses. A node of an older version refuses the
        field it does not know: the report alone goes then, and its near misses by their own route as before. After any
        other failure under the larger message, the next try carries the report alone as well."""
        alone = self.__dict__.setdefault("_reports_alone", set())
        if rosettes and len(rosettes) <= 2 * MAX_GOLD_SCRIPT_BYTES and report.request not in alone:
            try:
                return self._stage_compact_report(anchor, head_hash, report, signature, early_ack, deposit, rosettes)
            except WorkConnectionError as error:
                status = (error.observation or {}).get("http_status") or getattr(error, "http_status", None)
                if status not in (400, 413):
                    if status != 409:  # not a head that moved: the larger message may be what did not get through
                        alone.add(report.request)
                    raise
        return self._stage_compact_report(anchor, head_hash, report, signature, early_ack, deposit)

    def _stage_compact_report(self, anchor, head_hash, report, signature, early_ack, deposit, rosettes=None):
        _id(anchor)
        _id(head_hash)
        if report.chain != self.genesis:
            raise ValueError("Compact report belongs to another network")
        payload = dict(anchor=anchor, head_hash=head_hash, actor_script=report.owner, round=report.round_index,
                       count_root=report.count_root, scientific_root=report.scientific_root, signature=signature)
        if report.assigned_ticket is not None:
            payload["assigned_ticket"] = report.assigned_ticket
        if early_ack is not None:
            payload["early_ack"] = early_ack
        if deposit is not None:
            from autonomous_deposit import _MAX_SCRIPT
            if early_ack is not None or type(deposit) is not str or not 0 < len(deposit) <= 2 * _MAX_SCRIPT:
                raise ValueError("Expected one bounded autonomous deposit")
            payload["deposit"] = deposit
        if rosettes:
            payload["rosettes"] = rosettes
        gateway = self._assigned_work_gateway(head_hash, report)
        params = ("POST", "/v1/planned-report", "PGN_LIGHT_PLANNED_WORK_V1", payload)
        try:
            if gateway is None:
                result, gateway = self._exchange_with_gateway(*params)  # the door that holds the report gets its end
            else:
                result = self._exchange_at(gateway, *params)
        except WorkConnectionError as error:
            if rosettes and (error.observation or {}).get("http_status") in (400, 413):
                raise  # an older node: the report alone follows at once, and the end with it
            # The answer may be lost while the door kept the report (bench 53, 21 Dec 2026, E02 ticket 22: the reply
            # was cut, door A had staged it, no end ever left, nodes B and D held the card's next ticket 64 s). The
            # end goes now all the same: a door without the report answers "no-report" and it is tried again.
            if self._door_tickets is not None:
                self._door_end(report, head_hash, gateway)
            raise
        assignment = result.get("work")
        if (not result["ready"] or result["head_hash"] != head_hash or result.get("report_staged") is not True
                or type(assignment) is not dict or assignment.get("anchor") != anchor
                or assignment.get("request_id") != report.request or assignment.get("range") != str(report.range_number)
                or result.get("count_root") != report.count_root or result.get("scientific_root") != report.scientific_root
                or (deposit is not None and result.get("deposit_report") != report.identity[::-1].hex())):
            raise WorkConnectionError("Compact report confirmation differs from the signed commitment")
        if self._door_tickets is not None:
            for tickets in list(self._door_stores.values()):
                tickets.reported(report.request, report.assigned_ticket)
            self._door_end(report, head_hash, gateway)
        self._ticket_finished(report.request)
        if early_ack is not None:
            opening = result.get("early_audit")
            if (type(opening) is not dict or opening.keys() != {"anchor", "challenger", "nonce", "report"}
                    or opening["report"] != report.identity[::-1].hex()
                    or any(type(opening[key]) is not str or not SHA256_HEX.fullmatch(opening[key])
                           for key in ("anchor", "nonce"))):
                raise WorkConnectionError("The early audit opening differs from the committed report")
            try:
                _script(opening["challenger"])
            except (TypeError, ValueError) as error:
                raise WorkConnectionError("The early audit challenger is invalid") from error
        return result

    def stage_early_audit(self, head_hash, report, acknowledgement, opening, answers, *, include_gateway=False):
        _id(head_hash)
        if report.chain != self.genesis or len(opening) != 161:
            raise ValueError("Expected a compact early Gold audit on this network")
        proof = dict(request_id=report.request, report_id=report.identity[::-1].hex(),
                     claim=report.claim(acknowledgement), opening=opening.hex(), answers=answers)
        args = ("POST", "/v1/compact-receipts-stage", "PGN_LIGHT_COMPACT_RECEIPTS_V1",
                {"head_hash": head_hash, "early_audit": proof})
        gateway = self._assigned_work_gateway(head_hash, report)
        if gateway is not None:
            result = self._exchange_at(gateway, *args)
        else:
            result, gateway = self._exchange_with_gateway(*args) if include_gateway else (self._exchange(*args), None)
        if not result["ready"] or result["head_hash"] != head_hash or result.get("staged") != [report.request]:
            raise WorkConnectionError("Early audit receipt has a different report or verified head")
        return (result, gateway) if include_gateway else result

    def planned_gold_batch(self, head_hash, report):
        _id(head_hash)
        if report.chain != self.genesis:
            raise ValueError("Compact Gold report belongs to a different chain")
        gateway = self._assigned_work_gateway(head_hash, report)
        params = ("POST", "/v1/planned-gold-batch", "PGN_LIGHT_COMPACT_BATCH_V1",
                  dict(head_hash=head_hash, request_id=report.request))
        result = self._exchange(*params) if gateway is None else self._exchange_at(gateway, *params)
        if not result["ready"] or result["head_hash"] != head_hash or result.get("request_id") != report.request:
            raise WorkConnectionError("Gold report batch moved during publication")
        self._verify_compact_report_path(report,result)
        return result

    def _require_gateway(self, gateway):
        if self._owned_work is not None and gateway == self._owned_work:
            return
        if gateway not in self._gateways and gateway not in self._peer_tls:
            raise WorkConnectionError("The issuing audit gateway is not configured")

    def compact_audit_take_target(self, gateway=None):
        """The relay an audit take goes to (the given one, else the preferred one) and its paired support."""
        endpoint = gateway or self._preferred
        return endpoint, self._audit_paired_batches.get(endpoint) is True

    def compact_audit_retry_head(self, head, gateway=None):
        """The head to sign a take for: another relay's take is signed at that relay's own head."""
        if gateway is None or gateway == self._preferred:
            return head
        status = self.status(gateway=gateway)
        if not status["ready"]:
            raise WorkAuditPoolUnavailable("The audit relay is reconnecting")
        return status["head_hash"]

    def exchange_compact_audit(self, head_hash, action, payload, *, gateway=None, include_gateway=False):
        _id(head_hash)
        if action not in ("offer","take","reply"):
            raise ValueError("Unknown compact audit operation")
        route = f"/v1/compact-audit-{action}"
        body = dict(payload, head_hash=head_hash)
        if gateway is not None and action != "take":
            if action != "reply" or "local" in payload:
                raise ValueError("An issuing gateway is required only for a remote reply")
            self._require_gateway(gateway)
            endpoint = gateway
            result = self._exchange_at(endpoint, "POST", route, "PGN_LIGHT_COMPACT_AUDIT_V1", body)
        elif action == "reply" and "local" in payload:
            endpoint = self._preferred
            if self._local_audit_progress.get(endpoint) is not True:
                return None
            result = self._exchange_at(endpoint, "POST", route, "PGN_LIGHT_COMPACT_AUDIT_V1", body)
        elif action == "take" and "worker" in payload:
            # The caller chose the relay (compact_audit_take_target) and passes it here:
            # the choice travels with the request, never through state shared by threads.
            endpoint = gateway or self._preferred
            if (payload.get("paired") is True and self._audit_paired_batches.get(endpoint) is not True):
                raise WorkAuditPoolUnavailable("Gateway does not advertise paired compact audit assignments")
            if self._audit_worker_leases.get(endpoint) is not True:
                raise WorkAuditPoolUnavailable("Gateway does not advertise worker-scoped compact audit assignments")
            # An allocation is a mutation. Send it to this relay only, never on to a
            # second relay with an independently maintained lease database.
            result = self._exchange_at(endpoint, "POST", route, "PGN_LIGHT_COMPACT_AUDIT_V1", body)
            if (not result["ready"] or result["head_hash"] != head_hash
                    or result.get("worker") != payload["worker"]):
                raise WorkConnectionError("Compact audit reply differs from the reserved worker and head")
        else:
            result, endpoint = self._exchange_with_gateway("POST", route, "PGN_LIGHT_COMPACT_AUDIT_V1", body)
        if not result["ready"] or result["head_hash"] != head_hash:
            raise WorkConnectionError("Compact audit reply differs from its requested head")
        return (result, endpoint) if include_gateway else result

    def exchange_open_audit(self, head_hash, action, payload):
        """POST /v1/open-audit-<action> (work, open, answer) to the full node of this miner, issuer-free chains."""
        _id(head_hash)
        if action not in ("work", "open", "answer"):
            raise ValueError("Unknown open audit operation")
        endpoint = self._owned_work or self._preferred
        exchange = ("POST", f"/v1/open-audit-{action}", "PGN_LIGHT_OPEN_AUDIT_V1", dict(payload, head_hash=head_hash))
        try:
            result = self._exchange_at(endpoint, *exchange)
        except _WorkTransportUnavailable as error:
            if action != "work" or self._owned_work is not None or error.request_started:
                raise
            result, _ = self._exchange_with_gateway(*exchange, skip=endpoint)
        if not result["ready"] or result["head_hash"] != head_hash:
            raise WorkConnectionError("Open audit reply differs from its requested head")
        return result

    def mirror_early_audit(self, scope, nonce, pledge=None, *, report=None, owner_signature=None, attestation=None,
                           ticket=None, deadline=None):
        payload = dict(chain=scope.chain, anchor=scope.head, request=scope.request,
                       owner=scope.owner, challenger=scope.challenger, nonce=nonce)
        if deadline is not None:
            payload["deadline"] = deadline  # the ticket's single hour, fixed by its issuer
        if report is None:
            payload.update(pledge=pledge)
            if ticket is not None:
                payload["ticket"] = ticket
        else:
            payload.update(report=report, owner_signature=owner_signature, attestation=attestation)
        reply = self._exchange("POST", "/v1/early-audit-replica", "PGN_EARLY_AUDIT_REPLICA_V1", payload)
        if reply.get("request_id") != scope.request or reply.get("retained") is not True:
            raise WorkConnectionError("Replica acknowledgement differs from the active audit")

    def mirror_early_receipt(self, head_hash, proof):
        reply = self._exchange("POST", "/v1/early-audit-replica", "PGN_EARLY_AUDIT_REPLICA_V1",
                               {"head_hash": head_hash, "early_audit": proof})
        if (reply.get("request_id") != proof["request_id"] or reply.get("retained") is not True
                or reply["head_hash"] != head_hash or not reply["ready"]):
            raise WorkConnectionError("Replica acknowledgement differs from the verified receipt")

    def stage_compact_receipts(self, head_hash, receipt, *, include_gateway=False):
        _id(head_hash)
        result, gateway = self._exchange_with_gateway("POST","/v1/compact-receipts-stage","PGN_LIGHT_COMPACT_RECEIPTS_V1",
                                                      dict(head_hash=head_hash,receipt=receipt))
        staged = result.get("staged")
        if (not result["ready"] or result["head_hash"] != head_hash or type(staged) is not list
                or not staged or any(type(req) is not str or not SHA256_HEX.fullmatch(req) for req in staged)):
            raise WorkConnectionError("Compact receipt staging differs from its Gold head")
        return (staged, gateway) if include_gateway else staged

    def gold_plan_for_approval(self, head_hash):
        _id(head_hash)
        result = self._exchange("POST", "/v1/gold-plan-approval-scope", "PGN_LIGHT_GOLD_PLAN_SCOPE_V1",
                                {"head_hash": head_hash})
        if (not result["ready"] or result["head_hash"] != head_hash
                or type(result.get("anchor")) is not str or not SHA256_HEX.fullmatch(result["anchor"])
                or type(result.get("anchor_height")) is not int
                or not 0 <= result["anchor_height"] <= result["head_height"]
                or type(result.get("plan")) is not str):
            raise WorkConnectionError("Gold plan scope differs from its requested head")
        return result

    def stage_gold_plan_approval(self, head_hash, actor, signature, *, next_plan=None):
        _id(head_hash)
        _script(actor)
        payload = dict(head_hash=head_hash, actor_script=actor, signature=signature)
        if next_plan is not None:
            payload["next_plan"] = next_plan.encode().hex()
        accepted = 0
        for endpoint in self._gateways:
            try:
                reply = self._exchange_at(endpoint, "POST", "/v1/gold-plan-approval",
                                          "PGN_LIGHT_GOLD_PLAN_APPROVAL_V1", payload)
            except WorkConnectionError:
                continue
            if reply["ready"] and reply["head_hash"] == head_hash and reply.get("accepted") is True:
                accepted += 1
        return accepted

    def collect_compact_receipts(self, head_hash, winner, max_bytes, *, include_gateway=False):
        _id(head_hash)
        _id(winner)
        if type(max_bytes) is not int or not 0 < max_bytes <= MAX_GOLD_SCRIPT_BYTES:
            raise ValueError("Expected a native Gold receipt byte budget")
        args = ("POST", "/v1/compact-receipts-collect", "PGN_LIGHT_COMPACT_RECEIPTS_V1",
                dict(head_hash=head_hash,winner=winner,max_bytes=max_bytes))
        result, gateway = self._exchange_with_gateway(*args) if include_gateway else (self._exchange(*args), None)
        receipt = result.get("receipt")
        if (not result["ready"] or result["head_hash"] != head_hash
                or (receipt is not None and (type(receipt) is not str or not 0 < len(receipt) <= 2*max_bytes))):
            raise WorkConnectionError("Shared compact receipt response differs from its Gold head or budget")
        return (receipt, gateway) if include_gateway else receipt

    def stage_rosette_claims(self, head_hash, script):
        _id(head_hash)
        if type(script) is not str or not 0 < len(script) <= 2 * MAX_GOLD_SCRIPT_BYTES:
            raise ValueError("Expected a bounded Gold rosette claim")
        from compact_gold_rosettes import rosettes_in
        from gold_audit_proof import ROSETTE_TAG
        from gold_publication import pushed_payload

        body = pushed_payload(canonical_hex(script), ROSETTE_TAG)
        combined = body.startswith(b"PGN/GOLD-ROSETTE-CLAIMS/2\0")
        result = self._exchange("POST", "/v1/rosette-claims", "PGN_LIGHT_ROSETTE_CLAIMS_V1",
                                dict(head_hash=head_hash, claims=script))
        # "early": claims the node keeps until a block carries their audit (compact_gold_rosettes._too_early).
        # The node answers for those it kept, which can be a part of the batch: False then.
        early = result.get("early", 0)
        if (not result["ready"] or result["head_hash"] != head_hash
                or type(result.get("verified")) is not int or type(early) is not int
                or result["verified"] < 0 or early < 0 or result["verified"] + early <= 0):
            raise WorkConnectionError("Gold rosette acknowledgement differs from the claim tip")
        if combined and result.get("combined_rosettes_retained") is not True:
            raise WorkServiceUnavailable("This Work relay cannot safely retain combined rosette proofs")
        return result["verified"] + early >= rosettes_in(script)

    def planned_gold_inclusion(self, head_hash, report):
        return self.observe_compact_report(head_hash, report).get("inclusion")

    def ordinary_ticket_only(self, head, request, owner, confirmed, error):
        """An ordinary receipt alone cannot exclude a separate Gold for the same ticket."""
        try:
            gateway = self._gold_followup_gateway(head)
            if error.observation != dict(host=gateway[0], port=gateway[1],
                                         route="/v1/planned-gold-work", http_status=503):
                return False
            subject = _tagged_hash("PGN/GOLD/TICKET-AUDIT/1", _id(request) + _script(owner))
            key = _tagged_hash("PGN/GOLD/CERTIFIED-BATCH-REPORT/1", _id(self.genesis) + _id(subject))
            if key == request or not confirmed.get("challenge_anchor"):
                return False
            # Core selects watched keys before it truncates the activity page.
            # Only explicit absence of the direct key is evidence on this head.
            payload = dict(head_hash=head, after=confirmed["height"], after_hash=confirmed["block"],
                           watched=[request, key])
            response = self._exchange_at(gateway, "POST", "/v1/audit-activity", "PGN_LIGHT_AUDIT_ACTIVITY_V1", payload)
            view, height = response["view"], response["head_height"]
            state, rows = view["state"], view["audits"]
            if (response["ready"] is not True or response["head_hash"] != head
                    or view.get("schema") != "PGN_AUDIT_ACTIVITY_V1" or view.get("rebase") is not False
                    or view.get("after_height") != confirmed["height"] or state.get("height") != height
                    or state.get("genesis") != self.genesis or state.get("bestblockhash") != head
                    or type(height) is not int or type(state.get("height")) is not int
                    or type(view.get("after_height")) is not int
                    or view.get("absent_watched_requests") != [request] or type(rows) is not list
                    or len(rows) > 64):
                return False
            # The activity RPC returns at most 64 public rows, including
            # watched keys. A malformed or contradictory page proves nothing.
            found = {}
            for row in rows:
                if type(row) is not dict or type(row.get("audited")) is not bool:
                    return False
                identity = row["request_id"]
                _id(identity)
                if identity == request or identity in found:
                    return False
                found[identity] = row
            self._verify_confirmed_report(confirmed, height, owner, early_anchor=confirmed["challenge_anchor"])
            audit = found[key]
            return (audit.get("report_kind") == "ticket" and audit.get("ticket_request") == request
                    and audit.get("audited") is True and audit.get("certified_owner") == owner
                    and audit.get("certified_report") == confirmed["report_root"]
                    and audit.get("details_root") == confirmed["details_root"]
                    and audit.get("settlement_block") == confirmed["block"]
                    and audit.get("challenge_anchor") == confirmed["challenge_anchor"])
        except (WorkConnectionError, AttributeError, KeyError, TypeError, ValueError):
            return False

    def settled_compact_report(self, head_hash, request, owner):
        _id(head_hash)
        _id(request)
        _script(owner)
        result = self._exchange("POST", "/v1/planned-gold-inclusion", "PGN_LIGHT_COMPACT_INCLUSION_V1",
                                dict(head_hash=head_hash, request_id=request))
        if not result["ready"] or result["head_hash"] != head_hash or result.get("request_id") != request:
            raise WorkConnectionError("Gold settlement is outside the requested head")
        confirmed = result.get("confirmed_report")
        if confirmed is not None:
            if type(confirmed) is not dict:
                raise WorkConfirmedReportMismatch("Invalid confirmed Gold report")
            self._verify_confirmed_report(confirmed, result["head_height"], owner,
                                          early_anchor=confirmed.get("challenge_anchor"))
        elif type(result.get("unbound_ticket")) is dict and result.get("one_payment_per_gap") is True:
            self.settled_tickets[request] = head_hash, result["unbound_ticket"]  # see _offer_raised_gold
            while len(self.settled_tickets) > 256:
                self.settled_tickets.pop(next(iter(self.settled_tickets)), None)
        return confirmed

    def observe_compact_report(self, head_hash, report, *, retained=None, early_anchor=None,
                               include_gateway=False):
        _id(head_hash)
        if report.chain != self.genesis:
            raise ValueError("Compact Gold report belongs to a different chain")
        payload = dict(head_hash=head_hash,request_id=report.request)
        if retained is not None:
            try:
                self._verify_compact_report_path(report,retained)
                _id(retained["block"])
                if type(retained["height"]) is not int or not 0 < retained["height"] < 1<<31:
                    raise ValueError("Invalid Gold report carrier height")
                claim = report.claim(retained["signature"],retained["position"],retained["path"])
                if len(claim)>MAX_GOLD_CLAIM_HEX:
                    raise ValueError("Retained Gold report claim exceeds its publication budget")
            except (KeyError,TypeError,ValueError) as error:
                raise WorkConnectionError("Invalid retained Gold report claim") from error
            payload["retained"] = dict(block=retained["block"],height=retained["height"],claim=claim)
        args = ("POST", "/v1/planned-gold-inclusion", "PGN_LIGHT_COMPACT_INCLUSION_V1", payload)
        result, gateway = self._exchange_with_gateway(*args) if include_gateway else (self._exchange(*args), None)
        if not result["ready"] or result["head_hash"] != head_hash or result.get("request_id") != report.request:
            raise WorkConnectionError("Gold report inclusion is outside the requested head")
        if any(key in result and type(result[key]) is not bool for key in ("staged_here","audit_anchor_recovery","audited")):
            raise WorkConnectionError("Invalid Gold report gateway observation")
        early_receipt = result.get("early_receipt")
        if early_receipt is not None and (type(early_receipt) is not dict
                or early_receipt.keys() != {"anchor", "report"}
                or any(type(value) is not str or not SHA256_HEX.fullmatch(value) for value in early_receipt.values())):
            raise WorkConnectionError("Invalid stored early audit receipt observation")
        inclusion = result.get("inclusion")
        confirmed = result.get("confirmed_report")
        if confirmed is not None:
            self._verify_confirmed_report(confirmed, result["head_height"], report.owner,
                                          report_root=report.identity[::-1].hex(),
                                          details_root=report.scientific_root, early_anchor=early_anchor)
        if inclusion is None:
            return (result, gateway) if include_gateway else result
        if (type(inclusion) is not dict or inclusion.get("range") != str(report.range_number)
                or type(inclusion.get("round")) is not int or inclusion["round"] != report.round_index
                or type(inclusion.get("height")) is not int or not 0 < inclusion["height"] <= result["head_height"]
                or type(inclusion.get("signature")) is not str):
            raise WorkConnectionError("Gold report inclusion differs from the signed report")
        try:
            for label in ("anchor","parent","block"):
                _id(inclusion[label])
            if "seed" in inclusion:
                seed=inclusion["seed"]
                if set(seed) != {"block","material"} or result["head_height"] <= inclusion["height"]:
                    raise ValueError("Unexpected shape of confirmed Gold audit seed")
                _id(seed["block"])
                _id(seed["material"])
            if "settlement" in inclusion:
                settlement = inclusion["settlement"]
                if (set(settlement) != {"block", "height"} or type(settlement["height"]) is not int
                        or not inclusion["height"] + 2 <= settlement["height"] <= result["head_height"]):
                    raise ValueError("Invalid confirmed Gold audit settlement")
                _id(settlement["block"])
        except (KeyError,TypeError,ValueError):
            raise WorkConnectionError("Invalid Gold report inclusion anchors") from None
        if (inclusion.get("owner") != report.owner or inclusion.get("count_root") != report.count_root
                or inclusion.get("scientific_root") != report.scientific_root):
            # A request names the same range across reissues. Distinguish another
            # owned leaf from a corrupt response, without accepting it as ours.
            rules = rules_for(report.chain)
            if (confirmed is not None or not rules.self_reservation or not rules.reports_audited(inclusion["height"])
                    or lane_request(report.chain, inclusion["anchor"], report.range_number) != report.request):
                raise WorkConnectionError("Gold report inclusion differs from the signed report")
            try:
                _signature(inclusion["signature"])
                other = GoldReport(report.chain, report.request, report.range_number, report.round_index,
                                   inclusion["owner"], inclusion["count_root"], inclusion["scientific_root"])
            except (KeyError, TypeError, ValueError):
                raise WorkConnectionError("Invalid competing Gold report") from None
            self._verify_compact_report_path(other, inclusion)
            raise WorkOtherReportIncluded("Another report for this range is included at this head")
        self._verify_compact_report_path(report,inclusion)
        return (result, gateway) if include_gateway else result

    @staticmethod
    def _verify_confirmed_report(confirmed, head_height, owner, *,
                                 report_root=None, details_root=None, early_anchor=None):
        holder = confirmed.get("miner_script") if type(confirmed) is dict else None
        if type(holder) is str and holder != owner:
            # Checked by its own anchors, like the miner's own report: only a well-formed
            # confirmation proves that the ticket was settled for its next holder.
            try:
                _script(holder)
            except (TypeError, ValueError):
                raise WorkConfirmedReportMismatch("Confirmed Gold report has an invalid owner") from None
            LightWorkClient._verify_confirmed_report(confirmed, head_height, holder,
                                                     early_anchor=confirmed.get("challenge_anchor"))
            raise WorkConfirmedForAnotherMiner("The Gold ticket was settled for another miner",
                                               confirmed=dict(confirmed), head_height=head_height)
        if (type(confirmed) is dict and holder == owner
                and (report_root is not None and confirmed.get("report_root") != report_root
                     or details_root is not None and confirmed.get("details_root") != details_root)):
            # Another report of this miner, checked by its own anchors: a malformed one stays a mismatch.
            LightWorkClient._verify_confirmed_report(confirmed, head_height, owner,
                                                     early_anchor=confirmed.get("challenge_anchor"))
            raise WorkConfirmedOtherReport("The Gold ticket was settled with another report of this miner",
                                           confirmed=dict(confirmed), head_height=head_height)
        try:
            if (confirmed["miner_script"] != owner
                    or report_root is not None and confirmed["report_root"] != report_root
                    or details_root is not None and confirmed["details_root"] != details_root
                    or type(confirmed["commitment_height"]) is not int
                    or type(confirmed["height"]) is not int
                    or not 0 < confirmed["commitment_height"] <= confirmed["height"] <= head_height):
                raise ValueError("Different confirmed Gold report")
            _id(confirmed["report_root"])
            _id(confirmed["details_root"])
            _id(confirmed["block"])
            _id(confirmed["commitment_block"])
            if early_anchor is not None:
                _id(early_anchor)
                if (confirmed.get("challenge_anchor") != early_anchor
                        or confirmed["block"] != confirmed["commitment_block"]
                        or confirmed["height"] != confirmed["commitment_height"]):
                    raise ValueError("Different early challenge or Gold carrier")
            elif confirmed["commitment_height"] > confirmed["height"] - 2:
                raise ValueError("Different confirmed Gold report chronology")
        except (KeyError,TypeError,ValueError):
            raise WorkConfirmedReportMismatch("Confirmed Gold report does not match the signed commitment") from None

    @staticmethod
    def _verify_compact_report_path(report, result):
        try:
            path = result["path"]
            # The block carrying the batch: its height, or the child of the batch's parent (a prepared batch).
            height = result.get("height")
            if type(height) is not int:
                parent = result.get("head_height")
                height = parent + 1 if type(parent) is int else None
            owned = rules_for(report.chain).reports_audited(height)  # each leaf names its owner
            if type(path) is not list or report.batch_root(result["position"],path,owned) != result["commitment"]:
                raise ValueError("Unknown compact report root")
        except (KeyError,TypeError,ValueError):
            raise WorkConnectionError("Gold report path does not match the committed batch") from None

    def submit_planned_gold(self, head_hash, request_id, commitment, proof, height, *, claim=None,
                            audit_receipts=None, header_time=None, legacy_followup=False, gateway=None):
        for identity in (head_hash, request_id, commitment):
            _id(identity)
        if type(proof) is not str or not 0 < len(proof) <= MAX_PROOF_HEX:
            raise ValueError("Expected a bounded signed Gold proof")
        payload = dict(head_hash=head_hash, request_id=request_id, commitment=commitment, proof=proof)
        if claim is not None:
            if type(claim) is not str or not 0 < len(claim) <= MAX_GOLD_CLAIM_HEX:
                raise ValueError("Expected a bounded compact Gold claim")
            if audit_receipts is not None and (type(audit_receipts) is not str
                                               or not 0 < len(audit_receipts) <= 2 * MAX_GOLD_SCRIPT_BYTES):
                raise ValueError("Expected bounded compact Gold audit receipts")
            payload.update(claim=claim, audit_receipts=audit_receipts)
        elif audit_receipts is not None:
            raise ValueError("Embedded audit receipts require a compact Gold claim")
        followup = False
        if legacy_followup or (claim is None and (header_time is not None or gateway is not None)):
            kind = SCIENCE_BLOCK if legacy_followup else AUDITED_GOLD_BLOCK
            scope = kind + _id(request_id) + canonical_hex(commitment, 32)
            followup = claim is None and pushed_payload(canonical_hex(proof), b"PGNPROOF-UNAPPROVED-1").startswith(scope)
        if legacy_followup:
            if not followup:
                raise ValueError("Legacy Gold proof differs from its audited commitment")
            payload["legacy_followup"] = True
        if header_time is not None:
            if (claim is None and not followup) or type(header_time) is not int or not 0 < header_time < 1 << 63:
                raise ValueError("Expected the candidate time of a compact Gold claim")
            payload["header_time"] = header_time
        if gateway is not None:
            if claim is None and not followup:
                raise ValueError("Pinned Gold retry differs from its audited commitment")
            self._require_gateway(gateway)
            # The relay can already have committed this signed submission.
            # A later local head must not prevent retrieving that exact receipt.
            result = self._exchange_at(gateway, "POST", "/v1/planned-gold-submit", "PGN_LIGHT_GOLD_SUBMIT_V1", payload)
        else:
            result = self._exchange("POST", "/v1/planned-gold-submit", "PGN_LIGHT_GOLD_SUBMIT_V1", payload)
        if (result.get("accepted") is not True or result.get("parent") != head_hash
                or result.get("request_id") != request_id or result.get("height") != height
                or result["head_height"] < height or not isinstance(result.get("block"), str)
                or not SHA256_HEX.fullmatch(result["block"])):
            raise WorkConnectionError("Gold admission receipt differs from the signed request")
        if self._door_tickets is not None:
            for tickets in list(self._door_stores.values()):
                tickets.accepted_gold(request_id)
        return result

    def submit_planned_audit_message(self, head_hash, request_id, phase, slot, message, *, batch_anchor=None):
        _id(head_hash)
        _id(request_id)
        if phase not in ("commit", "release", "reveal") or type(slot) is not int or slot not in (0, 1):
            raise ValueError("Expected a known Gold audit phase")
        identity = dict(request_id=request_id, phase=phase, slot=slot)
        if batch_anchor is not None:
            _id(batch_anchor)
            identity["batch_anchor"] = batch_anchor
        result = self._exchange("POST", "/v1/planned-audit-message", "PGN_LIGHT_PLANNED_AUDIT_MESSAGE_V1",
                                dict(head_hash=head_hash, message=message, **identity))
        if (not result["ready"] or result["head_hash"] != head_hash
                or any(result.get(field) != value for field, value in identity.items())):
            raise WorkConnectionError("Gold audit dialogue acknowledgement differs")

    def _work_issuers_at(self, head_hash, epoch_id, observed=None):
        for endpoint in sorted(self._gateways, key=lambda item: item != self._preferred):
            if observed is not None and endpoint == observed[1]:
                status = observed[0]
            else:
                try:
                    status = self.status(gateway=endpoint)
                except WorkConnectionError:
                    continue
            if (status["ready"] and status["head_hash"] == head_hash
                    and status.get("work_epoch", {}).get("identity") == epoch_id
                    and status.get("work_issuer_ready") is True):
                yield status.get("work_issuer"), endpoint

    def _work_issuer_gateway(self, head_hash, epoch_id, issuer, observed=None):
        for reachable, endpoint in self._work_issuers_at(head_hash, epoch_id, observed):
            if reachable == issuer:
                return endpoint
        raise WorkServiceUnavailable("The selected Work issuer is unavailable at the current chain tip")

    def _route_work_request(self, root, head_hash, epoch, actor, logical_round, *, reissuing, observed=None):
        epoch_id = epoch["identity"]
        _id(epoch_id)
        _script(actor)
        if type(logical_round) is not int or logical_round < 0:
            raise ValueError("Invalid local Work ticket number")
        first = ROUTED_WORK_ROUND_START + logical_round * WORK_REQUEST_ROUNDS_PER_TICKET
        end = first + WORK_REQUEST_ROUNDS_PER_TICKET
        if end > 1 << 32:
            raise ValueError("The local Work ticket number exceeds the routed request range")
        route = root / epoch_id / f"{logical_round}.json"
        scope = dict(genesis=self.genesis, epoch=epoch_id, owner=actor, logical_round=logical_round)

        def designated(number):
            return issuer_for_request(epoch, self.genesis, epoch_id, actor, number, exclude=actor)

        with self._work_route_lock:
            if route.is_file():
                with route.open("rb") as source:
                    saved = json.loads(source.read(4097))
                number = saved.get("wire_round")
                if (type(number) is not int or not first <= number < end
                        or saved != {**scope, "wire_round": number, "issuer": designated(number)}):
                    raise ValueError("The saved Work route differs from its signed request scope")
                issuer = saved["issuer"]
                return number, issuer, self._work_issuer_gateway(head_hash, epoch_id, issuer, observed)
            if reissuing:
                issuer = designated(logical_round)
                return logical_round, issuer, self._work_issuer_gateway(head_hash, epoch_id, issuer, observed)

            reachable = {}
            preferred = designated(first)
            excluded_issuer = observed[2] if observed is not None and len(observed) == 3 else None
            for issuer, endpoint in self._work_issuers_at(head_hash, epoch_id, observed):
                if issuer == excluded_issuer:
                    continue
                reachable.setdefault(issuer, endpoint)
                if issuer == preferred:
                    break
            if reachable:
                for number in range(first, end):
                    issuer = designated(number)
                    retired = route.with_name(f"{logical_round}.{number}.retired")
                    if issuer in reachable and not retired.is_file():
                        route.parent.mkdir(parents=True, exist_ok=True)
                        assigned = {**scope, "wire_round": number, "issuer": issuer}
                        atomic_bytes(route, json.dumps(assigned, separators=(",", ":")).encode("ascii") + b"\n")
                        return number, issuer, reachable[issuer]
        raise WorkServiceUnavailable("No independent Work issuer could be reached for a new ticket")

    def _assigned_work_gateway(self, head_hash, report):
        reference = epoch_lease_reference(report.assigned_ticket)
        if reference is None:
            return None
        issuer, epoch = reference
        if self._owned_work is not None and issuer == report.owner:
            return self._owned_work
        if issuer == report.owner and self.door_dialogue:
            # A Light Miner's own reservation: there is no issuer to find. Any full node that serves
            # Light Miners takes its report and its Gold (the usual gateway order applies).
            return None
        return self._work_issuer_gateway(head_hash, epoch, issuer)

    # ------------------------------------------------------------------ the door dialogue (Light Miner alone)
    def ticket_worker(self, round_index):
        """The worker number of this round's ticket. The rounds alternate between the card's two numbers, so the next
        ticket is reserved while the present one is computed. One number only before the rule of the tickets per card,
        and while a card of this miner uses the second one as its own. Under the rule of the four GPUs: the two
        numbers of this card's place."""
        if four_cards(self.genesis, int(time())):
            places = self.__dict__.get("_places")
            place = self.worker if places is None or places.place is None else places.place
            return (place if place < CARD_PLACES else 0) + AHEAD_WORKERS * self._lane(round_index)
        ahead, root = self.worker + AHEAD_WORKERS, getattr(self, "card_root", None)
        if (type(round_index) is not int or not round_index & 1 or ahead >= WORKERS
                or not workers_active(self.genesis, int(time()))
                or (root is not None and (Path(root) / f"worker-{ahead}").is_dir())):
            return self.worker
        return ahead

    @staticmethod
    def _lane(round_index):
        return round_index & 1 if type(round_index) is int else 0

    def _card_places(self, owner):
        """This card's place among the four of its identity (CardPlaces), kept from the delivery of the rule on, so that
        the tickets signed before its hour are known. None on a chain without the rule."""
        if not FOUR_CARDS_FROM.get(self.genesis, 0):
            return None
        places = self.__dict__.get("_places")
        if places is None or places.owner != owner:
            if places is not None:
                places.release()
            places = self._places = CardPlaces(getattr(self, "card_root", None), self.worker, self.genesis, owner)
        return places

    def _ticket_finished(self, request):
        places = self.__dict__.get("_places")
        if places is not None:
            places.finished(request, int(time()))

    def _on_a_place(self, places, lane, ask, stay):
        """ask(number) on this card's place, or on the first one that no other card of the identity mines.
        stay: this card has a ticket on its place, which it never leaves before that one is finished."""
        now = int(time())
        for place in [places.place] if stay else places.free(now):
            if not places.take(place, now):
                continue
            try:
                return ask(place + AHEAD_WORKERS * lane)
            except _PlaceHeld:
                if stay:
                    raise WorkPlaceShared("Another computer of this identity mines on this place too") from None
        raise WorkIdentityFull()

    def _door_state(self, folder, owner, worker=None):
        worker = self.worker if worker is None else worker
        tickets = self._door_stores.get(worker)
        if tickets is None or tickets.owner != owner:
            tickets = self._door_stores[worker] = LightReservations(folder, self.genesis, owner, worker,
                                                                    getattr(self, "card_root", None), self.worker)
        self._door_tickets = tickets
        return tickets

    def _door_exchange(self, gateway, route, payload, head_hash, key):
        exchange = ("POST", route, DOOR_SCHEMA, payload)
        if gateway is None:
            reply, gateway = self._exchange_with_gateway(*exchange)
        else:
            reply = self._exchange_at(gateway, *exchange)
        result = reply.get(key)
        if not reply["ready"] or reply["head_hash"] != head_hash or type(result) is not dict:
            raise WorkConnectionError("The full node answered the reservation at another head").at(gateway, route, 200)
        return result, gateway

    @staticmethod
    def _door_clock(result, now):
        """Compare this computer's clock with the full node's. A piece issued more than SKEW seconds away
        from a node's clock is refused everywhere, so nothing is signed with a clock that far off."""
        theirs = result.get("time")
        if type(theirs) is not int or abs(theirs - now) > SKEW:
            difference = "an unknown time" if type(theirs) is not int else f"{abs(theirs - now)} seconds"
            raise WorkClockDiffers(f"This computer's clock differs from the network by {difference}. "
                                   "Set the date and time of this computer to mine.")

    def _of_others(self, offer, places, owner, number, now):
        """Whether another card or computer of this identity mines on the place of this number, as the full node knows
        it: with a ticket under this very number, or with the first ticket of the place."""
        shown = offer.get("place", [])
        if type(shown) is not list or len(shown) > 16:
            raise ValueError("Malformed list of tickets")
        pieces = [SelfReservation.from_wire(item) for item in [*shown, *([offer["held"]] if "held" in offer else [])]]
        pieces = [p for p in pieces if p.genesis == self.genesis and p.owner == owner and p.deadline > now
                  and p.worker % AHEAD_WORKERS == number % AHEAD_WORKERS]
        kept = [tickets.piece for tickets in self._door_stores.values() if tickets.owner == owner and tickets.piece]
        others = [p for p in pieces if not places.mine(p) and p not in kept]
        mine = [p for p in kept if p.deadline > now and p.worker % AHEAD_WORKERS == number % AHEAD_WORKERS]
        return bool(others) and (not mine or any(p.worker == number for p in others)
                                 or min(p.rank() for p in others) < min(p.rank() for p in mine))

    def _door_offer(self, tickets, head_hash, anchor, owner, sign, now, *, existing=None, gateway=None, places=None,
                    number=None):
        """Ask a full node for a free range, sign the reservation, deposit it. Returns (piece, gateway).
        places, number: under the rule of the four GPUs, the worker number of this card's place (_on_a_place)."""
        worker = tickets.worker if number is None else number
        fence = self.__dict__.get("_end_fences", {}).get(worker or 0)
        if fence is not None and not fence.is_set():
            fence.wait(self.END_FENCE_SECONDS)  # the end of this card's previous lease leaves first
        done = tickets.exclusions(now)
        payload = dict(owner=owner, head_hash=head_hash, done=done)
        if worker:
            payload["worker"] = worker  # worker 0 sends nothing: an older door still answers it
        if tickets.proven_gold() is not None:
            payload["proven_range"] = tickets.proven_gold()
        offer, gateway = self._door_exchange(gateway, "/v1/self-reservation-offer", payload, head_hash, "offer")

        def refuse(message):
            return WorkConnectionError(message).at(gateway, "/v1/self-reservation-offer", 200)

        number = offer.get("range")
        if (offer.get("anchor") != anchor or type(number) is not str or not number.isdigit() or len(number) > 20
                or int(number) >= 1 << 64):
            raise refuse("The full node offered a reservation of another plan")
        # The request id is recomputed here: the miner signs what it derived, never what it was told.
        request = lane_request(self.genesis, anchor, int(number))
        if offer.get("request") != request:
            raise refuse("The full node named a different request for the offered range")
        self._door_clock(offer, now)
        if places is not None:
            try:
                others = self._of_others(offer, places, owner, worker, now)
            except (TypeError, ValueError) as error:
                raise refuse("The full node returned a malformed list of this miner's tickets") from error
            if others:
                if existing is not None:
                    return existing, gateway  # signed and kept elsewhere: its calculation goes on
                raise _PlaceHeld()
        if "held" in offer:
            # The full node still holds a live ticket of this miner. Its hour cannot be moved: go on with it.
            try:
                piece = SelfReservation.from_wire(offer["held"])
                piece.lease_wire()
            except (TypeError, ValueError) as error:
                raise refuse("The full node returned a malformed held reservation") from error
            if (piece.genesis != self.genesis or piece.owner != owner or piece.range != int(number)
                    or piece.worker != worker
                    or piece.request != request or not (now < piece.deadline and piece.issued <= now + SKEW)):
                raise refuse("The full node returned a held reservation that is not this miner's ticket")
            if tickets.held_by_a_sibling(piece):
                raise WorkServiceUnavailable("Another card of this miner computes that ticket")
            # A node can still hold our previous ticket after we filed it elsewhere.
            # That receipt cannot change the hour or block a different signed request.
            if existing is not None and piece.request != existing.request:
                return existing, gateway
            # A ticket given up to another miner, at a node that does not know that miner yet: it is still
            # ours there, with its hour. Go on with it rather than wait for a report that will never come.
            if number in done and number not in tickets.left:
                raise WorkServiceUnavailable("The full node has not received this miner's last report yet")
            if existing is not None and piece.rank() >= existing.rank():
                return existing, gateway
            return piece, gateway
        if existing is not None:
            return existing, gateway  # No longer held here. Never sign a new hour for a retry.
        if number in done:
            raise refuse("The full node offered a range this miner already computed")
        generation, deadline = worker_generation(worker), now + reserved_seconds(self.genesis, now)
        signature = sign(reservation_challenge(self.genesis, request, int(number), owner, generation, deadline))
        try:
            piece = SelfReservation(self.genesis, owner, int(number), request, deadline, generation, signature)
            piece.lease_wire()
        except (TypeError, ValueError) as error:
            raise ValueError("The local key provider returned an invalid reservation signature") from error
        signed = self._card_places(owner)
        if signed is not None:
            signed.signs(piece, now)
        tickets.keep(piece, anchor, pending=True)
        try:
            self._door_deposit(tickets, piece, gateway, head_hash, now, fresh=True)
        except _ReservationRefused as error:
            tickets.discard_pending(piece)
            if signed is not None:
                if error.uncertain:
                    signed.finished(piece.request, now)
                else:
                    signed.forgets(piece, now)
            raise
        return piece, self._ticket_doors[piece.digest()]

    UNCONFIRMED_SECONDS = 20  # a deposit whose receipt was lost: how long a node without room is asked again

    def _door_deposit(self, tickets, piece, gateway, head_hash, now, *, fresh):
        """Return the signed reservation to use, or None to leave this range."""
        payload = dict(head_hash=head_hash, reservation=piece.wire())
        proofs = tickets.proven_golds()
        if proofs:
            payload["proven_range"] = proofs[0]
        route = "/v1/self-reservation"
        ambiguous = gateway is None
        last_error = refused = None
        candidates = self._gateway_order(gateway) if fresh else (gateway,)
        for endpoint in candidates:
            try:
                result, gateway = self._door_exchange(endpoint, route, payload, head_hash, "reservation")
                for proof in proofs[1:]:
                    if result.get("kept") is True or result.get("refusal") not in ("full", "held"):
                        break
                    result, gateway = self._door_exchange(gateway, route, dict(payload, proven_range=proof),
                                                          head_hash, "reservation")
            except WorkConnectionError as error:
                can_retry = ambiguous or isinstance(error, (_RetryableWorkResponse, _WorkTransportUnavailable))
                if not fresh or not can_retry:
                    raise
                ambiguous, last_error = True, error
                continue
            kept, refusal = result.get("kept"), result.get("refusal")
            if not (fresh and ambiguous and kept is False and type(refusal) is str):
                break
            refused = refusal
        else:
            if refused is not None and (refused not in ("full", "held")
                                        or now - piece.issued >= self.UNCONFIRMED_SECONDS):
                # Nothing was computed under this piece. Past SKEW every node that never saw it answers "backdated":
                # waiting for its hour E would stop the card for two hours.
                lost = _ReservationRefused(f"No full node kept the reservation ({refused})")
                lost.uncertain = True
                raise lost
            raise WorkServiceUnavailable("The original reservation deposit is still unconfirmed") from last_error
        if kept is True and result.get("range") == str(piece.range) and result.get("deadline") == piece.deadline:
            # The node that holds this ticket is the one that can say it was lost: one door per ticket, a later
            # deposit elsewhere never moves the watch of this one (Fable audit of ac5c291e, D3).
            doors = self.__dict__.setdefault("_ticket_doors", {})
            doors[piece.digest()] = gateway
            while len(doors) > 32:
                doors.pop(next(iter(doors)))
            if fresh and gateway in self._gateways:
                self._preferred = gateway
            return piece
        if kept is not False or type(refusal) is not str:
            raise WorkConnectionError("Unexpected reservation receipt").at(gateway, "/v1/self-reservation", 200)
        if refusal in ("backdated", "ahead"):
            self._door_clock(result, now)
        if not fresh:
            # A node that has no room or learned about the signature late can still serve it.
            # Never start a second calculation after learning of a competing holder. Work that already
            # exists goes on: a sealed report still has to reach publication before E, and a calculation
            # resumed after a restart is finished ("taken" does not say who came first). A ticket the miner
            # itself gave up (leave_ticket) never comes here again.
            if refusal in ("taken", "held") and rules_for(self.genesis).report_audits_from:
                folder = None if tickets.path is None else tickets.path.parent / "tickets" / piece.ticket_hex()
                if folder is not None and (folder / "network-report.json").is_file():
                    return piece
                if refusal == "taken":
                    return piece if folder is not None and folder.is_dir() else None
                # Another generation of the same ticket may have reached this node first.
                # Prefer the earlier signed hour. A held reply alone cannot mint a new one.
                places = self._card_places(piece.owner) if four_cards(self.genesis, now) else None
                return self._door_offer(tickets, head_hash, tickets.anchor, piece.owner, None, now, existing=piece,
                                        gateway=gateway, places=places, number=piece.worker)[0]
            return None if refusal in ("closed", "expired") else piece
        raise _ReservationRefused(f"The full node did not keep the reservation ({refusal})")

    # Attempts to deliver one lease end, seconds after the report (Astra: a signature may wait 15 then 60 s, a door may
    # be busy); never past the lease's hour E, when the end means nothing any more.
    END_RETRIES = (0, 0.5, 1, 2, 4, 8, 16, 32, 64)
    END_MAX = 16  # lease ends in flight at once (one per ticket of each card)
    END_FENCE_SECONDS = 8.0  # a card's next reservation waits this long at most for the end of its previous lease
    END_AGAIN = ("unknown", "no-report")  # refusals that change with time: the lease or its report is on its way

    def _door_end(self, report, head_hash, gateway):
        """Tell the network this lease is over, its report staged (self_reservations.LeaseEnd): the neighbours free
        this miner's worker without waiting for the report's block, so its next ticket travels in seconds (bench
        zero-doublon10, 20 Dec 2026). In the background, once per lease: never blocks the miner. An older door, a
        refusal or an outage only leaves things as before (the report's block frees the worker). Returns the thread."""
        sign = self._door_signer
        if not self.door_dialogue or sign is None or not report.assigned_ticket:
            return None
        try:
            lease = SelfReservation.from_lease(self.genesis, report.request, report.range_number, report.owner,
                                               report.assigned_ticket)
        except ValueError:
            return None
        identity = report.identity[::-1].hex()
        lock = self.__dict__.setdefault("_door_ends_lock", Lock())
        with lock:
            ends = self.__dict__.setdefault("_door_ends", set())
            busy = self.__dict__.setdefault("_door_end_busy", set())
            digest = lease.digest()
            targets = self.__dict__.setdefault("_door_end_targets", {})
            if digest in ends:
                if gateway is not None:
                    targets[digest] = gateway
                return None
            if len(ends) >= self.END_MAX:
                return None
            ends.add(digest)
            targets[digest] = gateway
            # Release before acquire (the client order of Chubby or etcd sessions): this card's next reservation
            # waits for this end, so every node frees the card before its next ticket reaches it.
            fence = self.__dict__.setdefault("_end_fences", {})[lease.worker] = Event()

        def run():
            try:
                payload = None
                for delay in self.END_RETRIES:
                    if delay:
                        sleep(delay)
                    if lease.deadline <= time():
                        return
                    try:
                        if payload is None:  # signed once, tried again only while the signer is not ready
                            payload = dict(end=LeaseEnd(lease, identity, sign(lease_end_challenge(lease, identity))).wire())
                    except Exception as error:  # The signer may be busy.
                        logging.getLogger(__name__).info("The lease end was not delivered: %s", error)
                        continue
                    with lock:
                        first = targets[digest]
                    for endpoint in self._gateway_order(first):
                        if lease.deadline <= time():
                            return
                        with lock:
                            if endpoint in busy:
                                continue
                            busy.add(endpoint)
                        try:
                            reply = self._exchange_at(endpoint, "POST", "/v1/self-reservation-end", DOOR_SCHEMA, payload)
                        except WorkConnectionError as error:
                            logging.getLogger(__name__).info("The lease end was not delivered: %s", error)
                            continue
                        finally:
                            with lock:
                                busy.remove(endpoint)
                        result = reply.get("end")
                        if type(result) is not dict:
                            continue
                        if result.get("kept") is True:
                            if endpoint in self._gateways:
                                self._preferred = endpoint
                            return
                        if (result.get("kept") is False and type(result.get("refusal")) is str
                                and result["refusal"] not in self.END_AGAIN):
                            logging.getLogger(__name__).info("The lease end was refused: %s", result["refusal"])
                            return
            finally:
                fence.set()
                with lock:
                    ends.discard(digest)
                    targets.pop(digest, None)
        worker = Thread(target=run, name="pgn-lease-end", daemon=True)
        try:
            worker.start()
        except RuntimeError:
            with lock:
                ends.discard(digest)
                targets.pop(digest, None)
            return None
        return worker

    def _door_planned_work(self, head, anchor, owner, sign, folder, options, round_index=0):
        """The planned work of a Light Miner alone: its own signed reservation, kept by a full node, then the
        range Core resolves for it. The hour is the one this miner signed."""
        self._door_signer = sign
        head_hash = head["head_hash"]
        with self._door_lock:
            now = int(time())
            places = self._card_places(owner) if four_cards(self.genesis, now) else None
            # The files keep the card's own two numbers; the place is in the signed piece.
            tickets = self._door_state(folder, owner, self.ticket_worker(round_index) if places is None else
                                       self.worker + AHEAD_WORKERS * self._lane(round_index))
            gateway = None
            piece = tickets.current(anchor, now)
            if piece is not None:
                saved = piece
                try:
                    piece = self._door_deposit(tickets, saved, None, head_hash, now, fresh=tickets.pending)
                except _ReservationRefused:
                    tickets.discard_pending(saved)  # never computed: this card signs another one now
                    signed = self._card_places(owner)
                    if signed is not None:
                        # Over, never forgotten: the first node may come back and show it on this card's place.
                        signed.finished(saved.request, now)
                    piece = saved = None
                if saved is None:
                    pass
                elif piece is None:
                    started = tickets.path is not None and (
                        tickets.path.parent / "tickets" / saved.ticket_hex()).is_dir()
                    (tickets.spend if started else tickets.leave)(saved.range)
                    self._ticket_finished(saved.request)
                elif tickets.pending or piece != saved:
                    gateway = self.__dict__.get("_ticket_doors", {}).get(piece.digest())
                    tickets.keep(piece, anchor)
            if piece is None and places is None:
                piece, gateway = self._door_offer(tickets, head_hash, anchor, owner, sign, now)
                tickets.keep(piece, anchor)
            elif piece is None:
                other = self._door_state(folder, owner, self.worker + AHEAD_WORKERS * (1 - self._lane(round_index)))
                self._door_tickets = tickets
                in_hand = other.current(anchor, now)
                piece, gateway = self._on_a_place(
                    places, self._lane(round_index), lambda number: self._door_offer(
                        tickets, head_hash, anchor, owner, sign, now, places=places, number=number),
                    stay=in_hand is not None and in_hand.worker % AHEAD_WORKERS == places.place)
                places.signs(piece, now)  # also a ticket the full node gave back
                tickets.keep(piece, anchor)
        lease = piece.lease_wire()
        quote = self.planned_work(anchor, owner, 0, head_hash, assigned_ticket=lease, gateway=gateway, **options)
        if (quote.get("request_id") != piece.request or quote.get("range") != str(piece.range)
                or quote.get("assigned_ticket") != lease or quote.get("issued_round") != 0):
            raise WorkConnectionError("The full node returned a ticket other than the one this miner signed")
        # The hour E written and signed in the piece; no full node can shorten or move it.
        return dict(quote, ticket_hour_left=max(0, piece.deadline - int(time())))

    def _own_node_work(self, head, anchor, owner, sign, round_index, options):
        """The planned work of this full node's own card, on a place no other computer of the identity mines. The node
        says which tickets it signed itself; this card's file says which of those are its siblings'."""
        places, now = self._card_places(owner), int(time())
        if places is None:
            raise ValueError("The rule of the four GPUs needs its places")

        def ask(number):
            challenge = worker_ticket_challenge(self.genesis, anchor, head["head_hash"], owner, number)
            quote = self.planned_work(anchor, owner, 0, head["head_hash"], ticket_authorization=sign(challenge),
                                      worker=number, **options)
            try:
                piece = SelfReservation.from_lease(self.genesis, quote["request_id"], int(quote["range"]), owner,
                                                   quote["assigned_ticket"])
            except (KeyError, TypeError, ValueError) as error:
                raise WorkConnectionError("The full node returned no reservation of this miner") from error
            if places.of_a_sibling(piece):
                raise _PlaceHeld()
            places.signs(piece, now)
            return quote

        # The node itself keeps a card on its place while it has a ticket there (identity_place_shared).
        return self._on_a_place(places, self._lane(round_index), ask, stay=False)

    def ticket_taken(self, piece):
        """Who reserved this ticket first, when it is another miner: True from this miner's own full node (its
        store checked the signatures), the rival's owner from a Light Miner's door, else False. Every doubt
        (unreachable node, older node, moved head) raises or is False: a door must show the earlier reservation,
        "taken" alone can come from one that only arrived there first."""
        if self._owned_work is not None:
            reply = self._exchange_at(self._owned_work, "POST", "/v1/owned-ticket-state",
                                      "PGN_LIGHT_TICKET_STATE_V1", {"reservation": piece.wire()})
            return reply.get("taken") is True
        door = self.__dict__.get("_ticket_doors", {}).get(piece.digest())
        if not self.door_dialogue or door is None or door not in self._gateways:
            return False
        head = self._exchange_at(door, "GET", "/v1/status", "PGN_LIGHT_STATUS_V1", None)
        if not head["ready"]:
            return False
        # The same deposit as a retry: the door that kept it answers at once, and shows the earlier holder it
        # verified (Core signature check) when another miner reserved the range first.
        result, _ = self._door_exchange(door, "/v1/self-reservation",
                                        dict(head_hash=head["head_hash"], reservation=piece.wire()),
                                        head["head_hash"], "reservation")
        if result.get("kept") is not False or "holder" not in result:
            return False
        holder, now = SelfReservation.from_wire(result["holder"]), int(time())
        # A holder whose hour is over, or signed too far ahead, is no rival: a replayed old piece never stops anyone.
        # Under the rule of the four GPUs the rival can be another computer of this identity.
        places = self._card_places(piece.owner) if four_cards(self.genesis, piece.issued) else None
        if not (holder.genesis == piece.genesis and holder.range == piece.range and holder.request == piece.request
                and (holder.owner != piece.owner or (places is not None and not places.mine(holder)))
                and holder.rank() < piece.rank()
                and now < holder.deadline and holder.issued <= now + SKEW):
            return False
        return holder.owner

    def leave_ticket(self, piece):
        """A Light Miner that stopped on a ticket another miner reserved first never takes it up again."""
        with self._door_lock:
            tickets = next((kept for kept in self._door_stores.values() if kept.piece == piece),
                           self._door_stores.get(piece.worker))
            if tickets is not None and tickets.owner == piece.owner:
                tickets.leave(piece.range)
        self._ticket_finished(piece.request)

    def _wire_round(self, round_index):
        """The round sent to the node. On an issuer-free chain a node keeps one live reservation per owner and
        serves it as round 0 only (planned_work_gateway, Core pgnpreviewticketlane); the miner's own counter stays
        local. Without this the miner got HTTP 400 for every ticket after its first (bench 8, 8 Dec 2026)."""
        return 0 if type(round_index) is int and rules_for(self.genesis).self_reservation else round_index

    def observe_planned_work(self, anchor, actor_script, round_index, *, include_head=False,
                             require_active_gold_plan=False, ticket_signer=None, route_root=None,
                             routed_epoch_scope=None, initial_status=None, check_head=None, **options):
        historical = self._owned_work is not None and "previous_audit_lease" in options
        # A miner that follows the Gold plan waits out every refusal of a new ticket.
        patient = require_active_gold_plan and ticket_signer is not None
        routed = {}

        def leave_stuck_route(error):
            """Name the issuer to avoid once it has refused or ignored this ticket for some minutes."""
            from time import monotonic
            journal = routed.get("journal")
            if (journal is None or not journal.is_file() or "previous_audit_lease" in options
                    or "assigned_ticket" in options):
                return None
            failures = vars(self).setdefault("_stuck_work_routes", {})
            now = monotonic()
            first, last, count = failures.get(journal, (now, now, 0))
            if now - last > 180.0:
                first, count = now, 0
            failures[journal] = first, now, count + 1
            patience = 600.0 if error.http_status is None else 180.0
            if count < 2 or now - first < patience:
                return None
            head, identity = routed["head"], routed["identity"]
            with journal.open("rb") as source:
                saved = json.loads(source.read(4097))
            if all(issuer == saved["issuer"] for issuer, _ in self._work_issuers_at(head["head_hash"], identity)):
                return None
            with self._work_route_lock:
                retired = list(journal.parent.glob(f"{round_index}.*.retired"))
                if len(retired) >= WORK_REQUEST_ROUNDS_PER_TICKET - 1:
                    for marker in retired:
                        marker.unlink(missing_ok=True)
                journal.replace(journal.with_name(f"{round_index}.{saved['wire_round']}.retired"))
            del failures[journal]
            return saved["issuer"]

        def read(head=None, retired_issuer=None):
            observed = None
            if historical or head is None:
                observed = self._status_observation(prefer_native_work=not historical)
                head = observed[0]
            if not head["ready"]:
                raise WorkServiceUnavailable("The pinned gateways are synchronizing")
            if require_active_gold_plan:
                plan = head.get("ticket_plan")
                if plan is None:
                    raise WorkServiceUnavailable("The active Gold ticket plan is unavailable")
                if plan["anchor"] != anchor:
                    raise WorkPlanChanged("The active Gold ticket plan changed")
            # Also check a retried head before a reservation can be spent or signed.
            if check_head is not None:
                check_head(head)
            if (ticket_signer is not None and self.door_dialogue and "assigned_ticket" not in options
                    and "previous_audit_lease" not in options):
                if head.get("light_door") is not True:
                    raise WorkServiceUnavailable("No full node that serves Light Miners is reachable")
                quote = self._door_planned_work(head, anchor, actor_script, ticket_signer,
                                                None if route_root is None else route_root.parent, options, round_index)
                return (head["head_hash"], quote) if include_head else quote
            journal = None
            issuer = None
            authorization = {}
            gateway = None
            wire_round = self._wire_round(round_index)
            # A new ticket of this node's own card under the rule of the four GPUs: its place comes first.
            on_a_place = (ticket_signer is not None and head.get("early_gold_audits") is True
                          and head.get("work_epoch") is None and rules_for(self.genesis).self_reservation
                          and "assigned_ticket" not in options and "previous_audit_lease" not in options
                          and four_cards(self.genesis, int(time())))
            if ticket_signer is not None and head.get("early_gold_audits") is True and not on_a_place:
                epoch = head.get("work_epoch")
                worker = self.ticket_worker(round_index) if epoch is None and wire_round == 0 else 0
                if worker:
                    # Voie B: the card's number is signed with the request for its own ticket (S2).
                    challenge = worker_ticket_challenge(self.genesis, anchor, head["head_hash"], actor_script,
                                                        worker)
                    authorization["worker"] = worker
                elif epoch is None:
                    challenge = early_ticket_challenge(self.genesis, anchor, wire_round, head["head_hash"], actor_script)
                else:
                    identity = epoch["identity"]
                    if (not historical and self._owned_work is not None and head.get("native_owned_work") is True
                            and head.get("work_issuer_ready") is True and head.get("work_issuer") == actor_script):
                        issuer, gateway = actor_script, self._owned_work
                        authorization["owned_reservation"] = True
                    else:
                        # The accepted epoch must reserve the high request rounds
                        # from its first lease. An old cursor can have live low rounds.
                        scope = self.genesis, anchor, identity
                        journal = (route_root / identity / f"{round_index}.json") if route_root is not None else None
                        use_native_journal = self.genesis == PRIVATE_FRESH_GOLD_GENESIS
                        if journal is None or (not use_native_journal and scope != routed_epoch_scope
                                               and not journal.is_file()):
                            issuer = issuer_for_request(epoch, self.genesis, identity, actor_script, round_index,
                                                        exclude=actor_script)
                            gateway = self._work_issuer_gateway(head["head_hash"], identity, issuer, observed)
                        else:
                            routed.update(journal=journal, head=head, identity=identity)
                            wire_round, issuer, gateway = self._route_work_request(
                                route_root, head["head_hash"], epoch, actor_script, round_index,
                                reissuing="previous_audit_lease" in options,
                                observed=observed if retired_issuer is None else (head, None, retired_issuer))
                    authorization["work_epoch"] = identity
                    challenge = early_ticket_challenge(
                        self.genesis, identity, wire_round, head["head_hash"], actor_script, issuer)
                authorization["ticket_authorization"] = ticket_signer(challenge)
            try:
                quote = (self._own_node_work(head, anchor, actor_script, ticket_signer, round_index, options)
                         if on_a_place else self.planned_work(anchor, actor_script, wire_round, head["head_hash"],
                                                              gateway=gateway, **authorization, **options))
            except WorkConnectionError as rejection:
                # A 400 is deliberately still a WorkConnectionError. Only the signed
                # mining loop retries it. Report its own route without the payload.
                observer = getattr(self, "_observe_work_retry", None)
                if (patient and observer is not None and hasattr(rejection, "planned_refusal")
                        and rejection.observation is not None):
                    rejection.observation.update(logical_round=round_index, wire_round=wire_round,
                                                 head_hash=head["head_hash"])
                    if "work_epoch" in authorization:
                        rejection.observation["work_epoch"] = authorization["work_epoch"]
                    if rejection.planned_refusal is not None:
                        rejection.observation["error"] = rejection.planned_refusal
                    observer(rejection)
                scope = getattr(rejection, "retired_work_route", None)
                if (journal is None or issuer is None or "previous_audit_lease" in options
                        or scope != dict(head_hash=head["head_hash"], work_epoch=identity,
                                         actor_script=actor_script, round=wire_round, issuer=issuer)
                        or authorization.get("owned_reservation") or "assigned_ticket" in options):
                    raise
                with self._work_route_lock:
                    with journal.open("rb") as source:
                        saved = json.loads(source.read(4097))
                    if saved != dict(genesis=self.genesis, epoch=identity, owner=actor_script,
                                     logical_round=round_index, wire_round=wire_round, issuer=issuer):
                        raise ValueError("The Work route changed during issuer recovery") from rejection
                    journal.replace(journal.with_name(f"{round_index}.{wire_round}.retired"))
                if retired_issuer is not None:
                    raise
                return read(head, retired_issuer=issuer)
            if "journal" in routed:
                vars(self).get("_stuck_work_routes", {}).pop(routed["journal"], None)
            return (head["head_hash"], quote) if include_head else quote

        try:
            return read(initial_status)
        except (WorkPlanChanged, WorkIdentityFull, WorkPlaceShared):
            raise  # the same answer now: the ticket loop waits before it asks again
        except WorkServiceUnavailable:
            pass
        except WorkConnectionError as error:
            if not patient or type(error) not in (WorkConnectionError, WorkPlanInactive):
                raise
        try:
            return read()
        except (WorkPlanChanged, WorkHeadChanged):
            raise
        except WorkConnectionError as error:
            if not patient:
                raise
            unavailable = error
            if type(error) in (WorkConnectionError, WorkPlanInactive):
                # An unexpected answer delays this ticket. It must not end the miner.
                unavailable = WorkServiceUnavailable(str(error), http_status=(error.observation or {}).get("http_status"))
                unavailable.observation = error.observation
            elif not isinstance(error, WorkServiceUnavailable):
                raise
            avoided = leave_stuck_route(unavailable)
            if avoided is None:
                if unavailable is error:
                    raise
                raise unavailable from error
        return read(routed["head"], retired_issuer=avoided)

    def planned_work(self, anchor, actor_script, round_index, head_hash, *, report_root=None, signature=None,
                     stage_report=False, batch_anchor=None, engine_contract=False, genesis_audit_quotes=None,
                     ticket_authorization=None, assigned_ticket=None, work_epoch=None, gateway=None,
                     previous_audit_lease=None, owned_reservation=False, worker=0):
        round_index = self._wire_round(round_index)
        payload = {"anchor": anchor, "actor_script": actor_script, "round": round_index, "head_hash": head_hash}
        scope = _id(self.genesis) + _id(anchor)
        _script(actor_script)
        if (not isinstance(head_hash, str) or not SHA256_HEX.fullmatch(head_hash)
                or type(round_index) is not int or not 0 <= round_index < 2**32):
            raise ValueError("Expected an exact head and round")
        commitment = None
        if report_root is not None:
            commitment = _id(report_root)
            payload["report_root"] = report_root
        if signature is not None:
            if report_root is None:
                raise ValueError("Expected the report commitment before signing")
            payload["signature"] = signature
        if stage_report and signature is None:
            raise ValueError("Only a locally signed report can be staged")
        if genesis_audit_quotes is not None:
            if anchor != self.genesis or signature is None or stage_report or batch_anchor is not None:
                raise ValueError("Initial audit quotes require a signed genesis-lane report")
            payload["genesis_audit_quotes"] = genesis_audit_quotes
        if engine_contract:
            if commitment is not None and genesis_audit_quotes is None:
                raise ValueError("An engine contract requires a ticket or audit lookup")
            payload["engine_contract"] = True
        if ticket_authorization is not None:
            if not engine_contract or stage_report or batch_anchor is not None or commitment is not None:
                raise ValueError("Ticket authorization requires a new engine assignment")
            payload["ticket_authorization"] = ticket_authorization
            if worker:
                payload["worker"] = worker  # voie B; worker 0 sends nothing, as every older miner
        if previous_audit_lease is not None:
            _id(previous_audit_lease)
            if ticket_authorization is None:
                raise ValueError("Lease recovery requires a signed engine assignment")
            payload["previous_audit_lease"] = previous_audit_lease
        if work_epoch is not None:
            _id(work_epoch)
            payload["work_epoch"] = work_epoch
        if assigned_ticket is not None:
            if type(assigned_ticket) is not str or not 0 < len(assigned_ticket) <= MAX_GOLD_CLAIM_HEX:
                raise ValueError("Expected a bounded signed ticket assignment")
            canonical_hex(assigned_ticket)
            payload["assigned_ticket"] = assigned_ticket
        if batch_anchor is not None:
            _id(batch_anchor)
            if commitment is not None:
                raise ValueError("Audit layout and report signing are distinct requests")
            payload["batch_anchor"] = batch_anchor
        route = "/v1/planned-report" if stage_report else "/v1/planned-work"
        if owned_reservation:
            if (self._owned_work is None or gateway != self._owned_work or work_epoch is None
                    or ticket_authorization is None or assigned_ticket is not None or previous_audit_lease is not None):
                raise ValueError("An owned Work reservation requires a new signed ticket on local Core")
            route = "/v1/owned-work-reserve"
        exchange = ("POST", route, "PGN_LIGHT_PLANNED_WORK_V1", payload)
        if gateway is not None:
            self._require_gateway(gateway)
            response = self._exchange_at(gateway, *exchange)
        else:
            response, gateway = self._exchange_with_gateway(*exchange)

        def invalid_quote(message):
            return WorkConnectionError(message).at(gateway, route, 200)

        quote = response.get("work")
        if (not response["ready"] or response["head_hash"] != head_hash or type(quote) is not dict
                or quote.get("genesis") != self.genesis or quote.get("anchor") != anchor
                or (stage_report and response.get("report_staged") is not True)
                or any(not isinstance(quote.get(key), str) or not DECIMAL.fullmatch(quote[key])
                       for key in ("range", "start", "end"))
                or not 0 <= int(quote["range"]) < 2**64 or int(quote["start"]) >= int(quote["end"])):
            raise invalid_quote("Unexpected Gold plan observation")
        range_bytes = struct.pack("<Q", int(quote["range"]))
        request = _tagged_hash("PGN/TICKET-LANE-REQUEST/1", scope + range_bytes)
        ticket = _tagged_hash("PGN/TICKET-LANE-TICKET/1", _id(request))
        if quote.get("request_id") != request or quote.get("ticket_id") != ticket or quote.get("ticket") != _id(ticket).hex():
            raise invalid_quote("Gold plan returned different work identities")
        if engine_contract and any(not isinstance(quote.get(key), str) or not DECIMAL.fullmatch(quote[key])
                                   or int(quote[key]) < 1 for key in ("target_numerator", "target_denominator")):
            raise invalid_quote("Gold plan returned an invalid native target")
        if owned_reservation:
            try:
                reference = epoch_lease_reference(quote.get("assigned_ticket"))
            except (TypeError, ValueError) as error:
                raise invalid_quote("Local Core returned a malformed owned Work lease") from error
            if reference != (actor_script, work_epoch):
                raise invalid_quote("Local Core returned a different owned Work lease")
            if "early_audit" in quote:
                pledge = quote["early_audit"]
                challenger = pledge.get("challenger") if type(pledge) is dict else None
                if (not isinstance(challenger, str) or not AUDIT_SCRIPT.fullmatch(challenger)
                        or challenger == actor_script):
                    raise invalid_quote("The owned Work audit requires an independent challenger")
        if "publication_quote" in quote:
            if not engine_contract or commitment is not None or batch_anchor is not None or stage_report:
                raise invalid_quote("Gold publication quote did not accompany new engine work")
            try:
                validate_gold_publication_quote(quote["publication_quote"])
            except ValueError as error:
                raise invalid_quote("Malformed native Gold publication quote") from error
        if commitment is not None:
            intent = planned_report_intent(self.genesis, anchor, int(quote["range"]), report_root, actor_script)
            if quote.get("report_id") != intent.report_id:
                raise invalid_quote("Gold plan returned a different report identity")
            if (quote.get("challenge") != intent.challenge or
                    (signature is not None and quote.get("signature_verified") is not True)):
                raise invalid_quote("Gold plan returned a different signed report challenge")
        if batch_anchor is not None:
            self._check_planned_audit_layout(quote)
        if genesis_audit_quotes is not None:
            expected = genesis_audit_seed(self.genesis, request, report_root, genesis_audit_quotes)
            if quote.get("audit_seed") != expected:
                raise invalid_quote("Gateway returned a different initial audit seed")
            self._check_planned_audit_layout(quote, report_root)
            quote = dict(quote, committed_report_root=report_root)
        return quote

    @staticmethod
    def _check_planned_audit_layout(quote, signed_report_root=None):
        from report_commitment import audit_partitions

        root, seed, slots = (quote.get(key) for key in ("committed_report_root", "audit_seed", "audit_slots"))
        if signed_report_root is None:
            if (quote.get("batch_anchor_verified") is not True or not isinstance(root, str)
                    or not SHA256_HEX.fullmatch(root)):
                raise WorkConnectionError("The planned report has no authenticated batch")
            if seed is None and slots is None:
                return
        else:
            root = signed_report_root
        if not isinstance(seed, str) or not SHA256_HEX.fullmatch(seed) or type(slots) is not list or len(slots) != 2:
            raise WorkConnectionError("Invalid planned audit seed")
        start, count = int(quote["start"]), int(quote["end"]) - int(quote["start"])
        for slot, indices in zip(slots, audit_partitions(root, seed)):
            expected = [{"index": part, "start": str(start + count * part // 100),
                         "end": str(start + count * (part + 1) // 100)} for part in indices]
            if slot != expected:
                raise WorkConnectionError("Core returned different planned audit ranges")

    def reconcile(self, actor, request_ids, head_hash):
        if not SHA256_HEX.fullmatch(head_hash):
            raise ValueError("Expected the exact head from status")
        if not isinstance(actor, str) or not actor.isascii() or not 1 <= len(actor) <= 128:
            raise ValueError("Expected the local mining address")
        if (not isinstance(request_ids, list) or len(request_ids) > 8
                or any(not isinstance(item, str) or not SHA256_HEX.fullmatch(item) for item in request_ids)
                or len(set(request_ids)) != len(request_ids)):
            raise ValueError("Expected at most eight distinct request IDs")
        response = self._exchange("POST", "/v1/reconcile", "PGN_LIGHT_RECONCILE_V1",
                                  {"actor": actor, "request_ids": request_ids, "head_hash": head_hash})
        if response["head_hash"] != head_hash or not response["ready"]:
            raise WorkConnectionError("Work service moved before reconciliation")
        items = response.get("items")
        if not isinstance(items, list) or any(not isinstance(item, dict) for item in items):
            raise WorkConnectionError("Invalid work-service reconciliation")
        if [item.get("request_id") for item in items] != request_ids:
            raise WorkConnectionError("Work service returned a different request list")
        return response

    def prepare_ticket(self, *, actor, reward, head_hash, head_height, miner_script, reward_script, timed_lease):
        if not SHA256_HEX.fullmatch(head_hash):
            raise ValueError("Expected the exact head from status")
        for address in (actor, reward):
            if not isinstance(address, str) or not address.isascii() or not 1 <= len(address) <= 128:
                raise ValueError("Expected local mining and payout addresses")
        response = self._exchange("POST", "/v1/prepare", "PGN_LIGHT_PREPARE_V1",
                                  {"kind": "ticket", "actor": actor, "reward": reward, "head_hash": head_hash})
        if (response.get("kind") != "ticket" or response["head_hash"] != head_hash
                or response["head_height"] != head_height or not response["ready"]):
            raise WorkConnectionError("Work service moved before ticket preparation")
        return validate_ticket_challenge(response.get("proposal"), genesis=self.genesis,
                                         anchor=head_hash, anchor_height=head_height, miner_script=miner_script,
                                         reward_script=reward_script, timed_lease=timed_lease)

    def submit_ticket(self, *, actor, reward, head_hash, head_height, intent, signature):
        payload = dict(actor=actor, reward=reward, head_hash=head_hash,
                       request_id=intent.request_id, signature=signature)
        reply = self._exchange("POST", "/v1/submit-ticket", "PGN_LIGHT_TICKET_INCLUSION_V1", payload)
        if (not reply["ready"] or reply.get("request_id") != intent.request_id or reply.get("anchor") != head_hash
                or type(reply.get("inclusion_height")) is not int or reply["inclusion_height"] != head_height + 1
                or reply["head_height"] < reply["inclusion_height"]
                or not isinstance(reply.get("block"), str) or not SHA256_HEX.fullmatch(reply["block"])
                or reply["block"] == "0" * 64):
            raise WorkConnectionError("Work service returned a different ticket receipt")
        return reply

    def ticket_work(self, *, actor, actor_script, request_id, head_hash):
        if (not isinstance(actor, str) or re.fullmatch(r"[A-Za-z0-9]{1,128}", actor) is None
                or not isinstance(actor_script, str) or AUDIT_SCRIPT.fullmatch(actor_script) is None
                or any(not isinstance(value, str) or SHA256_HEX.fullmatch(value) is None or value == "0" * 64
                       for value in (request_id, head_hash))):
            raise ValueError("Expected the local ticket identity and current head")
        response = self._exchange("POST", "/v1/ticket-work", "PGN_LIGHT_TICKET_WORK_V1",
                                  dict(actor=actor, request_id=request_id, head_hash=head_hash))
        work = response.get("assignment")
        if (response["head_hash"] != head_hash or not response["ready"] or type(work) is not dict
                or work.get("state") != "assigned" or work.get("request_id") != request_id
                or work.get("actor") != actor_script
                or any(not isinstance(work.get(key), str) or SHA256_HEX.fullmatch(work[key]) is None
                       or work[key] == "0" * 64 for key in ("ticket", "work_id"))
                or any(not isinstance(work.get(key), str) or DECIMAL.fullmatch(work[key]) is None
                       for key in ("start", "end", "target_numerator", "target_denominator"))
                or int(work["start"]) >= int(work["end"])
                or int(work["target_numerator"]) <= 0 or int(work["target_denominator"]) <= 0):
            raise WorkConnectionError("Work service returned a different assigned ticket")
        return work

    def prepare_report(self, *, head_hash, request_id, ticket, report_root, miner_script):
        if not all(isinstance(value, str) and SHA256_HEX.fullmatch(value) and value != "0" * 64
                   for value in (head_hash, request_id, ticket, report_root)):
            raise ValueError("Expected the exact local ticket, report commitment and chain head")
        response = self._exchange("POST", "/v1/prepare", "PGN_LIGHT_PREPARE_V1",
                                  {"kind": "report_commit", "head_hash": head_hash,
                                   "request_id": request_id, "report_root": report_root})
        if response.get("kind") != "report_commit" or response["head_hash"] != head_hash or not response["ready"]:
            raise WorkConnectionError("Work service moved before report preparation")
        return validate_report_challenge(response.get("proposal"), genesis=self.genesis, parent=head_hash,
                                         request_id=request_id, ticket=ticket, report_root=report_root,
                                         miner_script=miner_script)

    def submit_report(self, *, head_hash, request_id, report_root, intent, signature):
        payload = dict(head_hash=head_hash, request_id=request_id, report_root=report_root,
                       report_id=intent.report_id, signature=signature)
        inclusion = self._exchange("POST", "/v1/submit-report", "PGN_LIGHT_REPORT_INCLUSION_V1", payload)
        if (not inclusion["ready"]
                or any(inclusion.get(key) != payload[key] for key in ("request_id", "report_root", "report_id"))
                or not isinstance(block := inclusion.get("block"), str)
                or not SHA256_HEX.fullmatch(block) or block == "0" * 64):
            raise WorkConnectionError("Work service returned a different or incomplete report receipt")
        return inclusion

    def audit_work(self, *, actor, actor_script, request_id, slot, attempt, head_hash):
        scope = _audit_scope(actor, request_id, slot, attempt, head_hash)
        if not isinstance(actor_script, str) or AUDIT_SCRIPT.fullmatch(actor_script) is None:
            raise ValueError("Expected the local audit actor's script")
        response = self._exchange("POST", "/v1/audit-work", "PGN_LIGHT_AUDIT_WORK_V1", scope)
        work = response.get("assignment")
        if response["head_hash"] != head_hash or not response["ready"] or type(work) is not dict:
            raise WorkConnectionError("Anchor changed or audit assignment is unavailable")
        if (work.get("actor") != actor_script or work.get("request_id") != request_id
                or type(work.get("slot")) is not int or work["slot"] != slot
                or type(work.get("attempt")) is not int or work["attempt"] != attempt
                or any(not isinstance(work.get(key), str) or SHA256_HEX.fullmatch(work[key]) is None
                       or work[key] == "0" * 64 for key in ("ticket", "report_root"))):
            raise WorkConnectionError("Work service returned a different audit identity")
        for key in ("target_numerator", "target_denominator"):
            value = work.get(key)
            if not isinstance(value, str) or DECIMAL.fullmatch(value) is None or value == "0":
                raise WorkConnectionError("Invalid scientific target")
        parts = work.get("ranges")
        if type(parts) is not list or len(parts) != 5:
            raise WorkConnectionError("Expected five audit partitions")
        indices = set()
        for part in parts:
            if (type(part) is not dict or part.keys() != {"index", "start", "end"}
                    or type(part["index"]) is not int or not 0 <= part["index"] < 100
                    or part["index"] in indices
                    or any(not isinstance(part[key], str) or DECIMAL.fullmatch(part[key]) is None
                           for key in ("start", "end"))
                    or int(part["start"]) >= int(part["end"])):
                raise WorkConnectionError("Invalid audit partition")
            indices.add(part["index"])
        return work

    def prepare_audit_commit(self, *, actor, actor_script, request_id, slot, attempt, head_hash, commitment):
        scope = _audit_scope(actor, request_id, slot, attempt, head_hash)
        if (not isinstance(actor_script, str) or AUDIT_SCRIPT.fullmatch(actor_script) is None
                or not isinstance(commitment, str) or SHA256_HEX.fullmatch(commitment) is None
                or commitment == "0" * 64):
            raise ValueError("Expected the local audit script and computed commitment")
        response = self._exchange("POST", "/v1/prepare", "PGN_LIGHT_PREPARE_V1",
                                  dict(scope, kind="audit_commit", commitment=commitment))
        proposal = response.get("proposal")
        if (response.get("kind") != "audit_commit" or response["head_hash"] != head_hash
                or not response["ready"] or type(proposal) is not dict
                or proposal.get("accepted") is not False or proposal.get("available") is not True
                or proposal.get("genesis") != self.genesis or proposal.get("parent") != head_hash
                or proposal.get("actor") != actor_script or proposal.get("request_id") != request_id
                or type(proposal.get("slot")) is not int or proposal["slot"] != slot
                or type(proposal.get("attempt")) is not int or proposal["attempt"] != attempt
                or "envelope" in proposal):
            raise WorkConnectionError("Work service returned a different audit commitment proposal")
        challenge = proposal.get("challenge")
        if not isinstance(challenge, str) or not 0 < len(challenge) <= 4096 or not challenge.isascii():
            raise WorkConnectionError("Invalid unsigned audit challenge")
        # The native signer independently reconstructs the challenge from local work.
        return challenge

    def submit_audit_commit(self, *, actor, request_id, slot, attempt, head_hash, commitment, signature):
        scope = _audit_scope(actor, request_id, slot, attempt, head_hash)
        if (not isinstance(commitment, str) or SHA256_HEX.fullmatch(commitment) is None
                or commitment == "0" * 64 or not isinstance(signature, str) or not 0 < len(signature) <= 2048):
            raise ValueError("Expected the computed audit commitment and local signature")
        receipt = self._exchange("POST", "/v1/submit-audit-commit", "PGN_LIGHT_AUDIT_COMMIT_STAGED_V1",
                                 dict(scope, commitment=commitment, signature=signature))
        if (not receipt["ready"] or receipt["head_hash"] != head_hash or receipt.get("request_id") != request_id
                or type(receipt.get("slot")) is not int or receipt["slot"] != slot
                or type(receipt.get("attempt")) is not int or receipt["attempt"] != attempt
                or receipt.get("commitment") != commitment):
            raise WorkConnectionError("Work service staged a different audit commitment")
        return receipt

    def sign_opening(self, *, actor, actor_script, request_id, slot, attempt, head_hash,
                     action, report_root, commitment, body, sign):
        """Sign a retained answer. Save the returned payload before staging it."""
        scope = _audit_scope(actor, request_id, slot, attempt, head_hash)
        if (type(body) is not bytes or not 0 < len(body) <= 65536
                or sha256(body).hexdigest() != commitment
                or (action == "reveal_report" and commitment != report_root)
                or action not in ("reveal", "reveal_report")):
            raise ValueError("Opening differs from the retained commitment")
        payload = dict(scope, action=action, body=body.hex())
        wanted = audit_challenge(genesis=self.genesis, parent=head_hash, request_id=request_id,
                                 report_root=report_root, actor_script=actor_script,
                                 action=action, slot=slot, attempt=attempt, body_hex=payload["body"])
        expected = dict(head_hash=head_hash, request_id=request_id, actor=actor_script,
                        action=action, slot=slot, attempt=attempt, ready=True)
        proposed = self._exchange("POST", "/v1/prepare-opening", "PGN_LIGHT_OPENING_PREPARE_V1", payload)
        if proposed.get("challenge") != wanted or any(type(proposed.get(key)) is not type(value)
                or proposed[key] != value for key, value in expected.items()):
            raise WorkConnectionError("Opening proposal differs from the retained local answer")
        return dict(payload, signature=sign(wanted))

    def stage_opening(self, payload, *, actor_script):
        """Stage or retry already signed bytes under their exact original head."""
        expected = {key: payload[key] for key in ("head_hash", "request_id", "action", "slot", "attempt")}
        expected.update(actor=actor_script, ready=True)
        receipt = self._exchange("POST", "/v1/submit-opening", "PGN_LIGHT_OPENING_STAGED_V1", payload)
        if any(type(receipt.get(key)) is not type(value) or receipt[key] != value
               for key, value in expected.items()):
            raise WorkConnectionError("Work service staged a different opening")
        return receipt
