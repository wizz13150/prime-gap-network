"""Bounded messages for the optional extra-corpus lane."""

import json
import re
from typing import NamedTuple

from gap_witness import MAX_GAPS


NODE_SERVICE = 1 << 28
MINER_SERVICE = 1 << 29
MAX_FRAME = 8192
PAGE = 32
PART = 100


def encode(message):
    raw = json.dumps(message, ensure_ascii=True, separators=(',', ':'), allow_nan=False)
    if len(raw) > MAX_FRAME:
        raise ValueError('Corpus frame exceeds its limit')
    return raw


def _object(pairs):
    result = dict(pairs)
    if len(result) != len(pairs):
        raise ValueError('Duplicate corpus field')
    return result


def decode(raw):
    if type(raw) is not str or len(raw) > MAX_FRAME or not raw.isascii():
        raise ValueError('Invalid corpus frame')
    result = json.loads(raw, object_pairs_hook=_object)
    if type(result) is not dict or type(result.get('t')) is not str:
        raise ValueError('Invalid corpus message')
    return result


class ReportKey(NamedTuple):
    physical_request: str
    a2: str


def report_key(identity):
    return ReportKey(identity.physical_request, identity.a2)


def encode_report(identity):
    return list(report_key(identity))


def parse_report(raw):
    if (type(raw) is not list or len(raw) != 2 or any(type(value) is not str
            or re.fullmatch(r'[0-9a-f]{64}', value) is None for value in raw)):
        raise ValueError('Invalid corpus report identity')
    return ReportKey(*raw)


def parse_indices(raw):
    if (type(raw) is not list or len(raw) > 100
            or any(type(index) is not int or not 0 <= index < 100 for index in raw)
            or len(set(raw)) != len(raw)):
        raise ValueError('Invalid corpus centile indices')
    return raw


def parse_token(raw):
    if type(raw) is not int or not 0 < raw < 1 << 63:
        raise ValueError('Invalid corpus request token')
    return raw


def mask(indices):
    return format(sum(1 << index for index in indices), '025x')


def parse_mask(raw):
    if type(raw) is not str or re.fullmatch(r'[0-9a-f]{25}', raw) is None:
        raise ValueError('Invalid corpus coverage')
    return int(raw, 16)


def parse_pairs(raw, limit=PART):
    if type(raw) is not list or len(raw) > limit:
        raise ValueError('Invalid corpus pairs')
    result = []
    for pair in raw:
        if (type(pair) is not list or len(pair) != 2 or type(pair[0]) is not str
                or re.fullmatch(r'[1-9][0-9]{0,38}', pair[0]) is None
                or type(pair[1]) is not int or not 0 < pair[1] < 1 << 63):
            raise ValueError('Invalid corpus pair')
        position = int(pair[0])
        if position >= 1 << 128:
            raise ValueError('Invalid corpus position')
        result.append((position, pair[1]))
    return tuple(result)


def _pairs(gaps):
    return [[str(position), size] for position, size in gaps]


def chunks(kind, identity, centiles, token=None):
    """Pack ordinary centiles together and split exceptional centiles at fixed offsets."""
    base = dict(t=kind, r=encode_report(identity))
    if token is not None:
        base['q'] = token
    rows = []
    size = len(encode(dict(base, v=[])))
    frame_size = size
    for index, gaps in centiles:
        if len(gaps) > MAX_GAPS:
            raise ValueError('Excess gaps in corpus centile')
        if len(gaps) > PART:
            if rows:
                yield encode(dict(base, v=rows))
                rows, frame_size = [], size
            for offset in range(0, len(gaps), PART):
                yield encode(dict(base, f=[index, offset, len(gaps), _pairs(gaps[offset:offset + PART])]))
            continue
        row = [index, _pairs(gaps)]
        row_size = len(json.dumps(row, separators=(',', ':'))) + 1
        if rows and frame_size + row_size > MAX_FRAME:
            yield encode(dict(base, v=rows))
            rows, frame_size = [], size
        rows.append(row)
        frame_size += row_size
    if rows:
        yield encode(dict(base, v=rows))


def peer_roles(rpc, names=None):
    """Which connections exchange the corpus. The address of each one goes in names, for the page."""
    roles = {}
    if names is not None:
        names.clear()
    for row in rpc.call('getpeerinfo', []):
        peer = row.get('id')
        if type(peer) is not int:
            continue
        if names is not None and type(row.get('addr')) is str:
            names[peer] = row['addr'].rsplit(':', 1)[0].strip('[]')
        if 'pgncorpus' in row:
            native_role = row['pgncorpus']
            if type(native_role) is int and native_role in (1, 2):
                roles[peer] = NODE_SERVICE if native_role == 1 else MINER_SERVICE
            continue
        if type(row.get('services')) is not str:
            continue
        try:
            services = int(row['services'], 16)
        except ValueError:
            continue
        if services & NODE_SERVICE:
            roles[peer] = NODE_SERVICE
        elif services & MINER_SERVICE:
            roles[peer] = MINER_SERVICE
    return roles
