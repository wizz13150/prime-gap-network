"""Assign disjoint prospective leases over the existing native Gold ordinals."""

from bisect import bisect_left
from dataclasses import dataclass, replace
from functools import cached_property
from hashlib import sha256
from struct import iter_unpack, pack, unpack_from

from gold_audit_dialogue import serialize
from gold_chain_rules import ONE_HOUR
from gold_ticket_plan import read_compact
from horizon_gold_proof import canonical_hex
from ticket_intent import _id, _script, early_ticket_challenge, scoped_audit_challenge
from ticket_window_route import issuer_for_request


EPOCH_DOMAIN = b"PGN/GOLD/LEASE-EPOCH/1\0"
PARTITION_DOMAIN = b"PGN/GOLD/LEASE-EPOCH/2\0"
FRONTIER_DOMAIN = b"PGN/GOLD/LEASE-EPOCH/3\0"
BOUNDED_FRONTIER_DOMAIN = b"PGN/GOLD/LEASE-EPOCH/4\0"
GOLD_TESTNET_GENESIS = "2a3185e952adac47d6b3859f89ebf5972bfa12ff62a5944f1d61659e2ae1d62b"
PRIVATE_FRESH_GOLD_GENESIS = "7fb1c946a860bba3202a2ff1624bc13eb957d6221a73b168dd216cd2ccdb870b"
GOLD_TESTNET_WINDOW = 10000
GOLD_COMPLETE_68_BIT_RANGES = ((1 << 68) - 150_000_000_000_000_000_000) // 200_000_000_000_000
GOLD_SHUFFLE_TAG = sha256(b"PGN/TRIAL/TICKET-WINDOW/1").digest()
# Chains with an issuer only: a ticket without a report goes back to the pool one hour after its issue, on the issuer's
# clock. The issuer-free chains read reserved_seconds (gold_chain_rules.py).
# The signed 24-hour lease stays as it is: Core does not check it and the chain must not change.
TICKET_HOUR_SECONDS = ONE_HOUR
# A ticket already in a block waits for its miner's final receipt: only that miner holds the opening of its counts.
# A miner that has not filed it a day after the hour E is treated as gone: the ticket shows Closed and its
# auditors are no longer relaunched. A late receipt is still accepted; nothing is deleted (7 December 2026).
FINAL_RECEIPT_GRACE_SECONDS = 24 * 60 * 60



def _lease_issuer_field(wire):
    size, offset = read_compact(wire, 8)
    end = offset + size
    if not size or end + 16 >= len(wire):
        raise ValueError("Invalid signed Gold lease issuer")
    return wire[offset:end].hex(), end


def signed_lease_issuer(proof):
    return _lease_issuer_field(canonical_hex(proof))[0]


def epoch_lease_reference(proof):
    """Return the issuer and exact epoch of a native extended lease."""
    if proof is None:
        return None
    wire = canonical_hex(proof)
    if len(wire) < 8 + 1 + 16 + 1 + 40:
        return None
    issuer, end = _lease_issuer_field(wire)
    signature, offset = read_compact(wire, end + 16)
    if len(wire) - offset - signature != 40:
        return None
    return issuer, wire[-40:-8][::-1].hex()


def audit_reissue_challenge(chain, request, anchor, issued_round, proof, previous, *, scoped=False):
    message = "\n".join(("PGN Gold audit expiry v1", chain, request, anchor, str(issued_round),
                         sha256(canonical_hex(proof)).hexdigest(), previous))
    scope = epoch_lease_reference(proof)
    if scope is None:
        if not scoped:
            return message
        scope = signed_lease_issuer(proof), anchor
    issuer, parent = scope
    return scoped_audit_challenge(chain, sha256(message.encode("ascii")).hexdigest(), parent, issuer)


@dataclass(frozen=True)
class LeaseEpoch:
    genesis: str
    anchor: str
    checkpoint: str
    logical_lanes: int
    rounds: int
    issuers: tuple[str, ...]
    occupied: frozenset[int]
    width: int
    reusable_lanes: tuple[int, ...] | None = None
    first_range_68: int | None = None
    end_range_68: int | None = None
    plan_first_range_68: int | None = None

    def __post_init__(self):
        for value in (self.genesis, self.anchor, self.checkpoint):
            _id(value)
        if (type(self.logical_lanes) is not int or not 1 <= self.logical_lanes < 2**32
                or type(self.rounds) is not int or not 1 <= self.rounds < 2**32
                or type(self.width) is not int or not 1 <= self.width < 2**32
                or not self.issuers or tuple(sorted(set(self.issuers))) != self.issuers
                or not isinstance(self.occupied, frozenset)
                or any(type(value) is not int or not 0 <= value < self.limit for value in self.occupied)):
            raise ValueError("Invalid Gold lease allocation epoch")
        for issuer in self.issuers:
            _script(issuer)
        if self.reusable_lanes is not None and (
                not self.reusable_lanes
                or any(type(lane) is not int or not 0 <= lane < self.logical_lanes for lane in self.reusable_lanes)
                or tuple(sorted(set(self.reusable_lanes))) != self.reusable_lanes):
            raise ValueError("Invalid lanes for the Gold lease handover")
        if self.genesis == PRIVATE_FRESH_GOLD_GENESIS:
            if (self.anchor != self.genesis or self.checkpoint != self.genesis or self.width != 100
                    or self.first_range_68 != 0 or self.end_range_68 != self.complete_68_bit_ranges
                    or self.occupied or self.logical_lanes != len(self.issuers)
                    or self.reusable_lanes != tuple(range(self.logical_lanes))):
                raise ValueError("Invalid genesis-derived private Gold epoch")
        if self.first_range_68 is not None and (
                self.genesis not in {GOLD_TESTNET_GENESIS, PRIVATE_FRESH_GOLD_GENESIS} or self.reusable_lanes is None
                or type(self.first_range_68) is not int
                or not 0 <= self.first_range_68 < self.complete_68_bit_ranges):
            raise ValueError("Invalid 68-bit Gold frontier")
        if self.end_range_68 is not None and (
                self.first_range_68 is None or type(self.end_range_68) is not int
                or not self.first_range_68 < self.end_range_68 <= self.complete_68_bit_ranges
                or self.end_range_68 - self.first_range_68 > self.limit):
            raise ValueError("Invalid exclusive Gold physical range end")
        if self.plan_first_range_68 is not None and (
                self.end_range_68 is None or type(self.plan_first_range_68) is not int
                or not 0 <= self.plan_first_range_68 <= self.first_range_68
                or self.end_range_68 - self.plan_first_range_68 > self.limit):
            raise ValueError("Gold lease physical range is outside its native plan")

    @property
    def complete_68_bit_ranges(self):
        if self.genesis == PRIVATE_FRESH_GOLD_GENESIS:
            return ((1 << 68) - 150_000_000_000_000_000_000) // 250_000_000_000_000
        return GOLD_COMPLETE_68_BIT_RANGES

    @property
    def native_first_range(self):
        return self.first_range_68 if self.plan_first_range_68 is None else self.plan_first_range_68

    @cached_property
    def first_window_ordinal(self):
        if self.first_range_68 is None:
            return 0
        return (self.first_range_68 - self.native_first_range) // GOLD_TESTNET_WINDOW * GOLD_TESTNET_WINDOW

    @property
    def limit(self):
        return self.logical_lanes * self.rounds

    @cached_property
    def frontier_window(self):
        if self.first_range_68 is None:
            return self.limit, self.limit
        end = self.end_range_68 or self.complete_68_bit_ranges
        complete = end - self.native_first_range
        if complete >= self.limit:
            return self.limit, self.limit
        boundary = complete // GOLD_TESTNET_WINDOW * GOLD_TESTNET_WINDOW
        return boundary, min(self.limit, boundary + GOLD_TESTNET_WINDOW if complete != boundary else boundary)

    @cached_property
    def excluded_frontier_ordinals(self):
        if self.first_range_68 is None:
            return frozenset()
        end = self.end_range_68 or self.complete_68_bit_ranges
        end_window, stop = self.frontier_window
        boundary_windows = set()
        if self.native_first_range + self.first_window_ordinal < self.first_range_68:
            boundary_windows.add(self.first_window_ordinal)
        if end_window < stop:
            boundary_windows.add(end_window)
        excluded = set()
        for boundary in boundary_windows:
            first = self.native_first_range + boundary
            count = min(self.limit - boundary, GOLD_TESTNET_WINDOW)
            prefix = GOLD_SHUFFLE_TAG * 2 + bytes.fromhex(self.genesis)[::-1] + bytes.fromhex(self.anchor)[::-1]
            prefix += pack("<QQ", first, count)
            order = list(range(first, first + count))
            draw = 0
            for n in range(count, 1, -1):
                threshold = (1 << 64) % n
                while True:
                    digest = sha256(sha256(prefix + pack("<Q", draw)).digest()).digest()
                    draw += 1
                    sample = int.from_bytes(digest[:8], "little")
                    if sample >= threshold:
                        break
                selected = sample % n
                order[n - 1], order[selected] = order[selected], order[n - 1]
            excluded.update(boundary + offset for offset, mapped in enumerate(order)
                            if not self.first_range_68 <= mapped < end)
        return frozenset(excluded)

    @property
    def allocation_start(self):
        if self.reusable_lanes is None:
            return self.first_window_ordinal
        rounds, tail = divmod(self.first_window_ordinal, self.logical_lanes)
        return rounds * len(self.reusable_lanes) + bisect_left(self.reusable_lanes, tail)

    @property
    def allocation_limit(self):
        _, stop = self.frontier_window
        if self.reusable_lanes is None:
            return stop
        rounds, tail = divmod(stop, self.logical_lanes)
        return rounds * len(self.reusable_lanes) + bisect_left(self.reusable_lanes, tail)

    def original_ordinal(self, index):
        if not 0 <= index < self.allocation_limit:
            raise ValueError("Allocation index is outside the Gold lease epoch")
        if self.reusable_lanes is None:
            return index
        round_index, lane = divmod(index, len(self.reusable_lanes))
        return round_index * self.logical_lanes + self.reusable_lanes[lane]

    @classmethod
    def from_core(cls, state, genesis):
        if "lease_epoch" not in state:
            return None
        record = state["lease_epoch"]
        required = {"identity", "checkpoint", "descriptor"}
        if (type(record) is not dict or not required <= record.keys()
                or record.keys() - required - {"plan_first_range_68"}
                or not isinstance(record["descriptor"], str)):
            raise ValueError("Invalid Core lease epoch record")
        try:
            epoch = cls.from_hex(record["descriptor"])
        except (ValueError, TypeError) as error:
            raise ValueError("Invalid Core lease epoch descriptor") from error
        if (epoch.identity != record["identity"] or epoch.checkpoint != record["checkpoint"]
                or epoch.genesis != genesis):
            raise ValueError("The lease epoch differs from the accepted Core scope")
        if "plan_first_range_68" in record:
            epoch = replace(epoch, plan_first_range_68=record["plan_first_range_68"])
        return epoch

    @classmethod
    def from_hex(cls, descriptor):
        wire = canonical_hex(descriptor)
        bounded = wire.startswith(BOUNDED_FRONTIER_DOMAIN)
        frontier = bounded or wire.startswith(FRONTIER_DOMAIN)
        restricted = frontier or wire.startswith(PARTITION_DOMAIN)
        domain = BOUNDED_FRONTIER_DOMAIN if bounded else (
            FRONTIER_DOMAIN if frontier else PARTITION_DOMAIN if restricted else EPOCH_DOMAIN)
        start = len(domain)
        physical = start + 3 * 32 + 3 * 4
        header_end = physical + (16 if bounded else 8 if frontier else 0)
        if not wire.startswith(domain) or len(wire) <= header_end:
            raise ValueError("Invalid Gold lease epoch encoding")
        genesis, anchor, checkpoint, lanes, rounds, width = unpack_from("<32s32s32sIII", wire, start)
        first_range_68 = unpack_from("<Q", wire, physical)[0] if frontier else None
        end_range_68 = unpack_from("<Q", wire, physical + 8)[0] if bounded else None
        issuer_bytes, offset = read_compact(wire, header_end)
        end = offset + issuer_bytes
        if end >= len(wire):
            raise ValueError("Truncated Gold lease authority set")
        issuers = []
        while offset < end:
            length, offset = read_compact(wire, offset)
            if not length or offset + length > end:
                raise ValueError("Invalid Gold lease signing script")
            issuers.append(wire[offset:offset + length].hex())
            offset += length
        size, offset = read_compact(wire, end)
        end = offset + size
        if end > len(wire) or size % 8 or (not restricted and end != len(wire)):
            raise ValueError("Invalid retained Gold ordinal encoding")
        occupied = frozenset(number for number, in iter_unpack("<Q", wire[offset:end]))
        reusable_lanes = None
        if restricted:
            size, offset = read_compact(wire, end)
            if size != len(wire) - offset or size % 4:
                raise ValueError("Invalid Gold handover lane encoding")
            reusable_lanes = tuple(lane for lane, in iter_unpack("<I", wire[offset:]))
        epoch = cls(genesis[::-1].hex(), anchor[::-1].hex(), checkpoint[::-1].hex(), lanes, rounds,
                    tuple(issuers), occupied, width, reusable_lanes, first_range_68, end_range_68)
        if epoch.encoded != wire:
            raise ValueError("Noncanonical Gold lease epoch encoding")
        return epoch

    @cached_property
    def encoded(self):
        reserved = b"".join(pack("<Q", ordinal) for ordinal in sorted(self.occupied))
        if self.first_range_68 is not None:
            if self.end_range_68 is None:
                domain = FRONTIER_DOMAIN
                frontier = pack("<Q", self.first_range_68)
            else:
                domain = BOUNDED_FRONTIER_DOMAIN
                frontier = pack("<QQ", self.first_range_68, self.end_range_68)
        else:
            domain = EPOCH_DOMAIN if self.reusable_lanes is None else PARTITION_DOMAIN
            frontier = b""
        lanes = b"" if self.reusable_lanes is None else serialize(
            b"".join(pack("<I", lane) for lane in self.reusable_lanes))
        return (domain + _id(self.genesis) + _id(self.anchor) + _id(self.checkpoint)
                + pack("<III", self.logical_lanes, self.rounds, self.width) + frontier
                + serialize(b"".join(_script(issuer) for issuer in self.issuers)) + serialize(reserved) + lanes)

    @cached_property
    def identity(self):
        return sha256(self.encoded).hexdigest()

    def share(self, issuer):
        return len(range(self.issuers.index(issuer), self.width, len(self.issuers)))

    def assignment(self, owner, client_round, head):
        window = {"width": self.width, "issuers": list(self.issuers)}
        issuer = issuer_for_request(window, self.genesis, self.identity, owner, client_round, exclude=owner)
        return issuer, early_ticket_challenge(self.genesis, self.identity, client_round, head, owner, issuer)

    def require_current(self, state, head):
        if (type(state) is not dict or state.get("head_hash") != head or state.get("anchor") != self.anchor
                or self.from_core(state, self.genesis) != self):
            raise ValueError("The local Work epoch differs from the accepted Core head")

    def owns(self, issuer, ordinal):
        if type(ordinal) is not int or not self.first_window_ordinal <= ordinal < self.frontier_window[1] or ordinal in self.occupied:
            return False
        if ordinal in self.excluded_frontier_ordinals:
            return False
        index = ordinal
        if self.reusable_lanes is not None:
            round_index, lane = divmod(ordinal, self.logical_lanes)
            if lane not in self.reusable_lanes:
                return False
            index = round_index * len(self.reusable_lanes) + self.reusable_lanes.index(lane)
        return self.issuers[index % len(self.issuers)] == issuer

    def locator(self, issuer, ordinal):
        if not self.owns(issuer, ordinal):
            raise ValueError("The Gold ordinal belongs to a different authority or an existing lease")
        round_index, lane = divmod(ordinal, self.logical_lanes)
        return lane, round_index
