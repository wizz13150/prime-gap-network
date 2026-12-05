"""Choose an issuer with odds proportional to its slots in the active pool."""

from hashlib import sha256
from itertools import count

from ticket_intent import _id, _script


def issuer_for_request(window, genesis, anchor, wallet, client_round, *, exclude=None):
    issuers, width = window["issuers"], window["width"]
    if type(width) is not int or not 1 <= width < 2**32 or not issuers or sorted(set(issuers)) != issuers:
        raise ValueError("Invalid shared-window plan")
    for issuer in issuers:
        _script(issuer)
    if not any(issuer != exclude for issuer in issuers[:width]):
        raise ValueError("This ticket needs an issuer other than its owner")
    seed = (b"PGN/GOLD/WINDOW-ISSUER/1\0" + _id(genesis) + _id(anchor) + _script(wallet)
            + client_round.to_bytes(4, "big"))
    scale = 1 << 64
    limit = scale - scale % width
    # Keep the draw across a lost response or restart of the same request.
    for counter in count():
        value = int.from_bytes(sha256(seed + counter.to_bytes(8, "big")).digest()[:8], "big")
        if value < limit:
            issuer = issuers[(value % width) % len(issuers)]
            if issuer != exclude:
                return issuer
