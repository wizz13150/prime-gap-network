"""Read Core's Gold ticket plans and derive a continuous successor."""

from dataclasses import dataclass
from hashlib import sha256
import struct

from gold_audit_dialogue import serialize
from horizon_gold_proof import canonical_hex, compact
from ticket_intent import _id, _script, _tagged_hash, scoped_audit_challenge


PLAN_HEADER = struct.Struct("<QIi")
MAX_PLAN_BYTES = 65_536
MAX_ACTOR_SCRIPT_BYTES = 512
PLAN_GRACE_BLOCKS = 3


def read_compact(raw, offset):
    if offset >= len(raw):
        raise ValueError("Truncated Gold ticket plan")
    first = raw[offset]
    if first < 253:
        return first, offset + 1
    end = offset + 1 + (2, 4, 8)[first - 253]
    value = int.from_bytes(raw[offset + 1 : end], "little")
    if raw[offset:end] != compact(value):
        raise ValueError("Noncanonical length in Gold ticket plan")
    return value, end


@dataclass(frozen=True)
class GoldTicketPlan:
    first_range: int
    rounds: int
    last_report_height: int
    actors: tuple

    @classmethod
    def from_hex(cls, text):
        if not isinstance(text, str) or not 2 * PLAN_HEADER.size < len(text) <= 2 * MAX_PLAN_BYTES:
            raise ValueError("Invalid Gold ticket plan length")
        raw = canonical_hex(text)
        first, rounds, last = PLAN_HEADER.unpack_from(raw)
        count, offset = read_compact(raw, PLAN_HEADER.size)
        if not 0 < count <= (len(raw) - offset) // 2 or not rounds or last <= 0:
            raise ValueError("Invalid Gold ticket plan limits")
        actors = []
        for _ in range(count):
            length, offset = read_compact(raw, offset)
            end = offset + length
            if not 0 < length <= MAX_ACTOR_SCRIPT_BYTES or end > len(raw):
                raise ValueError("Invalid signer in Gold ticket plan")
            actors.append(raw[offset:end].hex())
            offset = end
        if offset != len(raw) or actors != sorted(set(actors)) or first + count * rounds >= 2**64:
            raise ValueError("Invalid Gold ticket plan ordering or range")
        return cls(first, rounds, last, tuple(actors))

    def encode(self):
        header = PLAN_HEADER.pack(self.first_range, self.rounds, self.last_report_height)
        return header + compact(len(self.actors)) + b"".join(serialize(bytes.fromhex(actor)) for actor in self.actors)

    def authority_hash(self):
        # The first eight bytes are the window start, not part of the
        # locally authorized roster, window length, or reporting deadline.
        return sha256(b"PGN/GOLD/PLAN-RENEWAL-POLICY/1\0" + self.encode()[8:]).hexdigest()

    def successor(self, carrier_height, *, actors=None):
        if type(carrier_height) is not int or not 0 < carrier_height < 2**31 - 1:
            raise ValueError("Invalid Gold plan carrier height")
        first_range = self.first_range + self.rounds * len(self.actors)
        next_actors = self.actors if actors is None else tuple(actors)
        if not next_actors or tuple(sorted(set(next_actors))) != next_actors:
            raise ValueError("Gold plan successor signers must be sorted and distinct")
        if first_range + self.rounds * len(next_actors) >= 2**64:
            raise ValueError("No room for the next Gold ticket plan")
        return GoldTicketPlan(first_range, self.rounds, max(self.last_report_height, carrier_height + 1), next_actors)

    def approval(self, genesis, previous, parent, actor):
        # Core verifies this against the previous plan's incumbent quorum.
        _script(actor)
        commitment = sha256(serialize(b"PGN_TICKET_LANES_V1") + _id(genesis) + _id(parent) + self.encode()).digest()
        vote = _tagged_hash("PGN/GOLD/TICKET-PLAN-APPROVAL/1",
                            _id(genesis) + _id(previous) + _id(parent) + commitment)
        return commitment, scoped_audit_challenge(genesis, vote, parent, actor)
