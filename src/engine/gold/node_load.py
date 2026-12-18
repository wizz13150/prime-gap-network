"""node_load: each full node announces how busy it is, signed, to the whole network; each one adds them up.

Network index, Beta 136 (etat-de-l-art/indice-reseau.md, steps 3 and 4). One new kind of piece on the neighbour relay
(neighbour_relay.add_kind), once a minute per node, under 1 KB. No new exchange and no probe: the piece travels in the
inv/get exchanges the relay already makes. An older node does not carry the kind: its relay answers STALE, never a
strike (neighbour_relay.NeighbourRelay.verify), so nobody is banned for it.

The piece (canonical JSON, ASCII):
  genesis, height     the chain it was made on; another genesis is STALE (a chain reset never mixes two networks)
  owner, node         the node's Work identity (the script it mines and signs with) and a random name drawn at each
                      start: two nodes sharing one key (ALEX watching with WIZZ's wallet) stay two announcements
  time                Unix seconds; out of [now - 5 min, now + 2 min] is STALE (no strike: clocks drift)
  places              {"light": [used, max], "work": [used, max], "pool": [used, max]}, bounded by the protocol
  refused             saturation / temporary / quota refusals over 10 minutes (service_load.CAUSES)
  served_last_minute, served_last_hour, peak_minute_24h, saturated_since
  signature           signmessage of the owner over "PGN node load " + sha256 of the piece without its signature
verify: malformed, out of bounds or a bad signature is False (a strike); one (owner, node) announces at most once a
minute, a newer piece replaces the older one, and pieces() offers only this node's own latest piece, so an expired
announcement never circulates again.

NodeLoadService.index() is what /v1/network-index answers: network_index.compute over the fresh announcements, with
"proven" read from the chain (ProvenScripts: getpgnleaderboard, last activity within 24 hours).
"""

import base64
import binascii
from hashlib import sha256
import json
import re
from secrets import token_hex
from threading import Lock
from time import monotonic, time

import network_index
from light_gateway import SCRIPT
from work_relay import STALE

NODE_LOAD = "node_load"
PIECE_SCHEMA = "PGN_NODE_LOAD_V1"
ROUTE_SCHEMA = "PGN_LIGHT_NETWORK_INDEX_V1"
EVERY = 60.0                 # seconds between two announcements of one node
FRESH = network_index.FRESH_SECONDS
FUTURE = 120                 # seconds an announcement may be ahead of this node's clock
MAX_BYTES = 1024
# Protocol limits (light_frames.MAX_LIGHT_PEERS; Core work_transport.h MAX_INBOUND_PEERS; --workers 1..64 x 2).
PLACE_LIMITS = {"light": 12, "work": 24, "pool": 128}
WORK_INBOUND_PLACES = 24
MAX_COUNT = 10_000_000
MAX_NODES_PER_OWNER = 4      # one key can run a few nodes; it cannot flood the index with names
MAX_HELD = 256
PROVEN_SECONDS = 86400
PROVEN_REFRESH = 600.0
_NODE = re.compile(r"[0-9a-f]{16}\Z")
_FIELDS = frozenset({"schema", "genesis", "height", "owner", "node", "time", "places", "refused", "served_last_minute",
                     "served_last_hour", "peak_minute_24h", "saturated_since", "signature"})


def _canonical(value):
    return json.dumps(value, sort_keys=True, separators=(",", ":"), ensure_ascii=True).encode("ascii")


def challenge(fields):
    """The message the owner signs: the piece without its signature."""
    unsigned = {key: value for key, value in fields.items() if key != "signature"}
    return "PGN node load " + sha256(_canonical(unsigned)).hexdigest()


def _count(value):
    return type(value) is int and 0 <= value <= MAX_COUNT


def decode(data):
    """The fields of a well formed, bounded piece; ValueError otherwise (malformed or out of bounds)."""
    data = bytes(data)
    if not 0 < len(data) <= MAX_BYTES:
        raise ValueError("node_load piece size")
    try:
        item = json.loads(data.decode("ascii"))
    except (UnicodeError, ValueError, RecursionError) as problem:
        raise ValueError("Malformed node_load piece") from problem
    if type(item) is not dict or item.keys() != _FIELDS or _canonical(item) != data:
        raise ValueError("Malformed node_load piece")
    if (item["schema"] != PIECE_SCHEMA or type(item["genesis"]) is not str or re.fullmatch(r"[0-9a-f]{64}", item["genesis"]) is None
            or not _count(item["height"]) or type(item["owner"]) is not str or SCRIPT.fullmatch(item["owner"]) is None
            or type(item["node"]) is not str or _NODE.match(item["node"]) is None or type(item["time"]) is not int
            or type(item["signature"]) is not str or len(item["signature"]) > 200):
        raise ValueError("Malformed node_load fields")
    places = item["places"]
    if type(places) is not dict or not places.keys() <= PLACE_LIMITS.keys():
        raise ValueError("Malformed node_load places")
    for kind, value in places.items():
        if (type(value) is not list or len(value) != 2 or not all(type(n) is int for n in value)
                or not 0 <= value[0] <= value[1] or not 0 < value[1] <= PLACE_LIMITS[kind]
                or kind == "pool" and value[1] < 2):
            raise ValueError("node_load places beyond the protocol")
    refused = item["refused"]
    if type(refused) is not dict or refused.keys() != {"saturation", "temporary", "quota"} or not all(map(_count, refused.values())):
        raise ValueError("Malformed node_load refusals")
    if not all(_count(item[key]) for key in ("served_last_minute", "served_last_hour", "peak_minute_24h")):
        raise ValueError("Malformed node_load service")
    since = item["saturated_since"]
    if since is not None and (type(since) is not int or not item["time"] - 700 <= since <= item["time"] + 60):
        raise ValueError("Malformed node_load saturation")
    try:
        base64.b64decode(item["signature"], validate=True)
    except (binascii.Error, ValueError) as problem:
        raise ValueError("Malformed node_load signature") from problem
    return item


class ProvenScripts:
    """The signing scripts seen in the chain over the last 24 hours (reports, audits, Golds), from the leaderboard
    Core already serves. read(rpc_call, now) refreshes at most every 10 minutes; contains(script) answers from it."""

    def __init__(self, call, *, clock=monotonic):
        self.call, self.clock = call, clock
        self._scripts, self._operators, self._truncated = frozenset(), frozenset(), False
        self._times, self._owners = {}, {}
        self._next = 0.0
        self.available = False

    def _height_time(self, height):
        if height not in self._times:
            if len(self._times) > 4096:
                self._times.clear()
            header = self.call("getblockheader", [self.call("getblockhash", [height])])
            self._times[height] = int(header["time"])
        return self._times[height]

    def refresh(self, now):
        if self.clock() < self._next:
            return
        self._next = self.clock() + 60  # Core busy or an older Core: asked again in a minute
        scripts, operators, truncated, offset = set(), set(), False, 0
        while True:
            page = self.call("getpgnleaderboard", [offset, 100])
            rows = page.get("rows") if type(page) is dict else None
            if type(rows) is not list:
                raise ValueError("Unexpected leaderboard page")
            for row in rows:
                height = row.get("last_activity_height")
                if type(height) is not int or height < 0 or self._height_time(height) < now - PROVEN_SECONDS:
                    continue
                scripts.update(script for script in row.get("signing_scripts", ()) if type(script) is str)
                operators.add(row.get("operator_id"))
                truncated = truncated or row.get("signing_scripts_more") is True
            offset += len(rows)
            if not rows or offset >= int(page.get("total", 0)) or offset >= 1000:
                break
        self._scripts, self._operators, self._truncated = frozenset(scripts), frozenset(operators), truncated
        self._owners.clear()  # an operator admitted since the last read is looked up again
        self.available = True
        self._next = self.clock() + PROVEN_REFRESH

    def contains(self, script):
        if script in self._scripts:
            return True
        if not self._truncated:
            return False
        # A leaderboard row lists a bounded number of aliases: look the operator of this script up once.
        if script not in self._owners:
            try:
                address = self.call("decodescript", [script]).get("address")
                rows = self.call("getpgnparticipants", [0, 1, address]).get("participants") if address else []
                self._owners[script] = rows[0]["operator_id"] if rows else None
            except Exception:
                return False
        return self._owners[script] in self._operators


class NodeLoadService:
    """This node's announcements, the ones it heard, and the index it serves.

    sign(script, message) and verify(script, signature, message): the node's Work identity (its self signer).
    snapshot(): service_load.ServiceLoad.snapshot; places(): ServiceLoad.places. head(): {"head_height", ...}."""

    def __init__(self, genesis, owner, sign, verify, load, *, head=lambda: {}, proven=None, audit_age=lambda: None,
                 wall=time, clock=monotonic):
        self.genesis, self.owner, self.sign, self.verify_signature = genesis, owner, sign, verify
        self.load, self.head, self.proven, self.audit_age = load, head, proven, audit_age
        self.wall, self.clock = wall, clock
        self.node = token_hex(8)
        self._lock, self._sign_lock, self._index_lock = Lock(), Lock(), Lock()
        self._held = {}           # (owner, node) -> fields of the newest piece
        self._own, self._own_at = None, -EVERY
        self._index, self._index_at = None, -EVERY
        self._hold = network_index.StateHold()

    # ------------------------------------------------------------ own announcement
    def own_fields(self):
        snapshot, now = self.load.snapshot(), int(self.wall())
        try:
            height = self.head().get("head_height", 0)
        except Exception:
            height = 0
        places = {kind: value for kind, value in self.load.places().items() if kind in PLACE_LIMITS}
        refused = {key: snapshot["refused"][key] for key in ("saturation", "temporary", "quota")}
        return {"schema": PIECE_SCHEMA, "genesis": self.genesis, "height": height if type(height) is int else 0,
                "owner": self.owner, "node": self.node, "time": now, "places": places, "refused": refused,
                "served_last_minute": snapshot["served_last_minute"], "served_last_hour": snapshot["served_last_hour"],
                "peak_minute_24h": snapshot["peak_minute_24h"],
                "saturated_since": None if snapshot["saturated_for"] is None else now - min(snapshot["saturated_for"], 600)}

    def announcement(self):
        """This node's latest signed piece, made again once a minute."""
        with self._sign_lock:
            return self._announcement()

    def _announcement(self):
        if self._own is None or self.clock() - self._own_at >= EVERY:
            fields = self.own_fields()
            fields["signature"] = self.sign(self.owner, challenge(fields))
            self._own, self._own_at = _canonical(fields), self.clock()
            with self._lock:
                self._held[(self.owner, self.node)] = fields
        return self._own

    # ------------------------------------------------------------ relay kind
    def judge(self, data):
        try:
            item = decode(data)
        except ValueError:
            return False
        if item["genesis"] != self.genesis:
            return STALE
        now = self.wall()
        if not now - FRESH <= item["time"] <= now + FUTURE:
            return STALE
        with self._lock:
            held = self._held.get((item["owner"], item["node"]))
        if held == item:
            return True   # this very piece is already held (this node's own, when the relay publishes it)
        if held is not None and item["time"] < held["time"] + EVERY:
            return STALE  # the same node again within a minute, or an older piece
        if self.verify_signature(item["owner"], item["signature"], challenge(item)) is not True:
            return False
        return True

    def receive(self, data):
        item = decode(data)
        key = item["owner"], item["node"]
        with self._lock:
            held = self._held.get(key)
            if held is not None and held["time"] >= item["time"]:
                return
            self._held[key] = item
            same = sorted((k for k in self._held if k[0] == item["owner"]), key=lambda k: self._held[k]["time"])
            for old in same[:-MAX_NODES_PER_OWNER]:
                del self._held[old]
            if len(self._held) > MAX_HELD:
                del self._held[min(self._held, key=lambda k: self._held[k]["time"])]

    # ------------------------------------------------------------ index
    def index(self):
        """The network index, computed at most every 15 seconds."""
        with self._index_lock:
            if self._index is None or self.clock() - self._index_at >= 15:
                self._index = self._compute()
                self._index_at = self.clock()
            return self._index

    def _compute(self):
        try:
            self.announcement()
        except Exception:
            pass  # unsigned now (wallet locked, Core busy): the others still count
        now = self.wall()
        proven_known = False
        if self.proven is not None:
            try:
                self.proven.refresh(now)
            except Exception:
                pass
            proven_known = self.proven.available
        with self._lock:
            for key in [key for key, item in self._held.items() if item["time"] < now - FRESH]:
                del self._held[key]
            items = list(self._held.values())
        nodes = []
        for item in items:
            own = item["owner"] == self.owner and item["node"] == self.node
            proven = own or (proven_known and self.proven.contains(item["owner"]))
            nodes.append({**{key: item[key] for key in ("owner", "node", "time", "places", "refused", "served_last_minute",
                                                         "served_last_hour", "peak_minute_24h", "saturated_since")},
                          "proven": proven, "own": own})
        try:
            audit_age = self.audit_age()
        except Exception:
            audit_age = None
        computed = network_index.compute(nodes, now, oldest_audit_seconds=audit_age)
        computed = self._hold.feed(computed, self.clock())
        return {**computed, "genesis": self.genesis, "proof_source": "chain_24h" if proven_known else "unavailable"}


class NodeLoadKind:
    """The relay handler of node_load (neighbour_relay.NeighbourRelay.add_kind)."""
    name = NODE_LOAD

    def __init__(self, service):
        self.service = service

    def verify(self, data):
        return self.service.judge(data)

    def deliver(self, data):
        self.service.receive(data)

    def pieces(self):
        try:
            return [self.service.announcement()]
        except Exception:
            return []


def work_inbound(call):
    """(inbound Work peers, Core's inbound Work places), from two reads Core already answers locally."""
    work = call("getpgnworkpeers", [])
    peers = call("getpeerinfo", [])
    if type(work) is not list or type(peers) is not list:
        raise ValueError("Unexpected peer lists")
    inbound = {peer.get("id") for peer in peers if type(peer) is dict and peer.get("inbound") is True}
    return min(sum(1 for peer in work if peer in inbound), WORK_INBOUND_PLACES), WORK_INBOUND_PLACES
