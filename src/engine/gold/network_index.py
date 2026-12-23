"""The network index: the load of every full node this node hears from, added up. One pure function.

Network index, Beta 136 (etat-de-l-art/indice-reseau.md, step 4; thresholds validated by Alex on 18 Dec 2026, Q2).
Input: the announcements (node_load) this node holds, its own, the set of signing scripts active in the chain over the
last 24 hours, and the time. Output: the plain numbers Horizon shows, and one word for the whole network:

  unknown    fewer than 2 proven nodes announced within the last 5 minutes.
  saturated  places taken at 90 % or more (Light Miner places or inbound Work places, over the proven nodes), or more
             than half of the proven nodes are saturated (a saturation refusal in at least 3 of their last 10 minutes).
  busy       places taken at 70 % or more, or the oldest audit waiting for 30 minutes or more (half of a ticket's hour).
  fluid      none of these.

Only proven nodes count: a node whose signing script appears in the chain over 24 hours (report, audit or Gold), or
this node itself (joined directly). The others are listed apart, as declared only. Temporary refusals never count as
congestion (service_load.CAUSES). The percentage is places taken over the places the protocol gives each node
(light_frames.MAX_LIGHT_PEERS, Core MAX_INBOUND_PEERS): never a request rate over a guessed capacity.

StateHold adds the hysteresis: a word changes only after the new one held for 2 minutes, and busy/saturated are left
only 10 points under their threshold, so the label does not blink around 70 %. "unknown" is shown at once.
"""

from statistics import median

SCHEMA = "PGN_NETWORK_INDEX_V1"
FLUID, BUSY, SATURATED, UNKNOWN = "fluid", "busy", "saturated", "unknown"
BUSY_AT, SATURATED_AT, LEAVE_BY = 0.70, 0.90, 0.10
MIN_PROVEN = 2
FRESH_SECONDS = 300         # an announcement older than this is out of the index
AUDIT_WAIT_BUSY = 1800      # seconds: what the screen says, whatever a ticket's end
HOLD_SECONDS = 120
MAX_LISTED = 32


def _ratio(used, places):
    return None if places <= 0 else used / places


def node_ratio(node):
    """The fullest of a node's two kinds of places, 0..1, or None when it announced none."""
    ratios = [_ratio(*node["places"][kind]) for kind in ("light", "work") if kind in node["places"]]
    ratios = [value for value in ratios if value is not None]
    return max(ratios) if ratios else None


def compute(nodes, now, *, oldest_audit_seconds=None):
    """The index of these nodes. nodes: dicts with owner, node, time, places {kind: [used, max]}, refused
    {saturation, temporary, quota}, served_last_minute, served_last_hour, peak_minute_24h, saturated_since,
    proven (bool), own (bool). Announcements older than FRESH_SECONDS are left out here."""
    fresh = [node for node in nodes if now - node["time"] <= FRESH_SECONDS]
    proven = [node for node in fresh if node["proven"]]
    declared = [node for node in fresh if not node["proven"]]

    def total(kind, index):
        return sum(node["places"][kind][index] for node in proven if kind in node["places"])

    light_used, light_places, work_used, work_places = total("light", 0), total("light", 1), total("work", 0), total("work", 1)
    ratios = [value for value in (_ratio(light_used, light_places), _ratio(work_used, work_places)) if value is not None]
    ratio = max(ratios) if ratios else None
    per_node = [value for value in map(node_ratio, proven) if value is not None]
    saturated = [node for node in proven if node["saturated_since"] is not None]
    refused = {key: sum(node["refused"].get(key, 0) for node in proven) for key in ("saturation", "temporary", "quota")}

    if len(proven) < MIN_PROVEN or ratio is None:
        state, reason = UNKNOWN, "fewer_than_two_proven_nodes" if len(proven) < MIN_PROVEN else "no_places_announced"
    elif ratio >= SATURATED_AT:
        state, reason = SATURATED, "places_at_90"
    elif 2 * len(saturated) > len(proven):
        state, reason = SATURATED, "most_nodes_refusing"
    elif ratio >= BUSY_AT:
        state, reason = BUSY, "places_at_70"
    elif oldest_audit_seconds is not None and oldest_audit_seconds >= AUDIT_WAIT_BUSY:
        state, reason = BUSY, "audit_waiting_30_min"
    else:
        state, reason = FLUID, "room_left"

    listed = sorted(fresh, key=lambda node: (not node["own"], not node["proven"], node["owner"], node["node"]))
    return {
        "schema": SCHEMA, "state": state, "reason": reason, "time": int(now),
        "coverage": {"proven": len(proven), "declared": len(declared), "known": len(fresh)},
        "capacity": {"light_places": light_places, "light_used": light_used, "work_places": work_places,
                     "work_used": work_used,
                     # Each Light Miner keeps a place at two full nodes (light_peer_client: home and spare).
                     "light_miners_estimate": (light_used + 1) // 2,
                     "served_last_minute": sum(node["served_last_minute"] for node in proven),
                     "served_per_minute_last_hour": sum(node["served_last_hour"] for node in proven) // 60,
                     "peak_minute_24h": sum(node["peak_minute_24h"] for node in proven)},
        "load": {"ratio": ratio, "light_ratio": _ratio(light_used, light_places), "work_ratio": _ratio(work_used, work_places),
                 "median_node_ratio": median(per_node) if per_node else None},
        "congestion": {"saturated_nodes": len(saturated), "refused_10_min": refused,
                       "saturated_since": min((node["saturated_since"] for node in saturated), default=None),
                       "oldest_audit_seconds": oldest_audit_seconds},
        "availability": {"answering": len(proven), "newest_seconds": min((int(now - n["time"]) for n in fresh), default=None),
                         "oldest_seconds": max((int(now - n["time"]) for n in fresh), default=None)},
        "nodes": [{"owner": node["owner"][-8:], "node": node["node"][:8], "proven": node["proven"], "own": node["own"],
                   "places": node["places"], "served_last_minute": node["served_last_minute"],
                   "saturated": node["saturated_since"] is not None, "age_seconds": int(now - node["time"])}
                  for node in listed[:MAX_LISTED]],
    }


def _level(state):
    return {FLUID: 0, BUSY: 1, SATURATED: 2}.get(state)


class StateHold:
    """The word shown, with hysteresis (see the module text). feed(index, now) returns the index with "state" held."""

    def __init__(self):
        self.shown, self.candidate = UNKNOWN, None

    def feed(self, index, now):
        raw = index["state"]
        if raw == UNKNOWN or self.shown == UNKNOWN:
            # Nothing to hold: unknown is shown at once, and the first measured word too.
            if raw != self.shown:
                self.shown, self.candidate = raw, None
            return {**index, "state": self.shown, "measured_state": raw}
        ratio = index["load"]["ratio"]
        wanted = raw
        if _level(raw) < _level(self.shown) and index["reason"] in ("room_left", "places_at_70") and ratio is not None:
            # Leave busy or saturated only well under the threshold that brought them, one step at a time.
            if self.shown == SATURATED and ratio > SATURATED_AT - LEAVE_BY:
                wanted = SATURATED
            elif ratio > BUSY_AT - LEAVE_BY:
                wanted = BUSY
        if wanted == self.shown:
            self.candidate = None
        elif self.candidate is None or self.candidate[0] != wanted:
            self.candidate = (wanted, now)
        elif now - self.candidate[1] >= HOLD_SECONDS:
            self.shown, self.candidate = wanted, None
        return {**index, "state": self.shown, "measured_state": raw}
