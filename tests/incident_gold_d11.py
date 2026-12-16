"""Public D11 extract. H77–91 headers, H80/H90/H91 coinbases and selected registry fields.

Sources and SHA-256 are in the fixture. The generator verifies the original chain,
witness commitments, receipt paths and jobs before selection. Winners are
[ticket, lower prime, gap] decoded from the H88 and H89 coinbases. No live RPC.
"""
from hashlib import sha256
import json
from pathlib import Path

from self_reservations import lane_request


def double(data):
    return sha256(sha256(data).digest()).digest()


def extract():
    path = Path(__file__).with_suffix(".json")
    if path.stat().st_size > 80000:
        raise ValueError("Oversized D11 sample")
    data = path.read_bytes().replace(b"\r\n", b"\n")
    if sha256(data).hexdigest() != "7268e7a734d347e5b9a61b3d5ab7984c5c2a7f48637eafd6cca435d202b626bb":
        raise ValueError("D11 selection changed")
    return json.loads(data)


DATA = extract()
GENESIS = DATA["genesis"]
HEADERS = {int(h): bytes.fromhex(row) for h, row in DATA["headers"].items()}
BLOCKS = {h: double(b[:68] + b[76:80] + b[68:76] + b[80:112])[::-1].hex()
          for h, b in HEADERS.items()}
REPORTS = {int(n): row for n, row in DATA["reports"].items()}


def request(ticket):
    return lane_request(GENESIS, GENESIS, ticket-1)


def stamp(h):
    return int.from_bytes(HEADERS[h][68:76], "little")
