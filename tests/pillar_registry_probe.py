"""Offline reconciliation of one PGN branch, independent of the alert log.
Core rows carry an audit subject. Batch subjects are not physical request IDs.
The caller supplies all canonical headers, registry rows and local inclusion evidence.
"""
from collections import defaultdict
import re


class UnknownSample(ValueError):
    """The observation is unusable, never green."""


def _digest(value):
    if not isinstance(value, str) or not re.fullmatch('[0-9a-f]{64}', value) or int(value, 16) == 0:
        raise UnknownSample('missing or invalid canonical identity')
    return value


def _height(value):
    if type(value) is not int or value < 1:
        raise UnknownSample('invalid block height')
    return value


def reconcile(rows, block_heights, observed):
    """Return duplicate settlements IN the observation period, including an older predecessor."""
    pending, missing, invalid = [], [], []
    subjects = set()
    certified = defaultdict(list)
    for row in rows:
        key = _digest(row['request_id'])
        if key in subjects:
            raise UnknownSample('registry pagination repeated a subject')
        subjects.add(key)
        requested = _digest(row.get('ticket_request', key))
        if (row.get('report_kind') == 'ticket') != (requested != key):
            raise UnknownSample('inconsistent ticket identity')
        if type(row['audited']) is not bool:
            raise UnknownSample('audit result unavailable')
        if not row['audited']:
            (invalid if row.get('settlement_block') else pending).append(key)
            continue
        if not row.get('settlement_block'):
            missing.append(key)
            continue
        height = block_heights.get(_digest(row['settlement_block']))
        if height is None:
            raise UnknownSample('receipt outside sampled branch')
        _height(height)
        jobs = row.get('jobs')
        if (not isinstance(jobs, list) or len(jobs) != 2 or
                any(type(j.get('slot')) is not int or j.get('state') != 'passed' or
                    j.get('passed_height') != height or type(j.get('passed_height')) is not int for j in jobs) or
                sorted(j['slot'] for j in jobs) != [0, 1]):
            invalid.append(key)
            continue
        root = _digest(row['certified_report'])
        owner = row['certified_owner']
        if not isinstance(owner, str) or not re.fullmatch('(?:[0-9a-f]{2})+', owner):
            raise UnknownSample('missing owner of receipt')
        certified[requested].append((height, key, root, owner))
    repeated = {}
    for request, entries in certified.items():
        entries.sort()
        if any(h in observed for h, *_ in entries[1:]):
            repeated[request] = [(h, subject) for h, subject, _, _ in entries]
    return dict(pending=pending, missing=missing, invalid=invalid, repeated=repeated, certified=dict(certified))


def check_sample(sample, start):
    """Do not derive zeroes from an incomplete sample or ignore a disappeared witness."""
    blocks = sample['blocs']
    if not blocks or not isinstance(blocks, list):
        raise UnknownSample('no canonical blocks')
    heights = {}
    previous = _digest(sample['genesis'])
    for h, block in enumerate(blocks, 1):
        block_id = _digest(block['hash'])
        if (_height(block['h']) != h or block_id in heights or block_id == sample['genesis'] or
                _digest(block['parent']) != previous or type(block['t']) is not int):
            raise UnknownSample('incoherent headers')
        previous = block_id
        heights[block_id] = h
    if sample['head_before'] != previous or sample['head_after'] != previous:
        raise UnknownSample('branch changed during collection')
    observed = {block['h'] for block in blocks if block['t'] >= start}
    if not observed:
        raise UnknownSample('no post-installation block')
    rows = sample['rapports']
    if not isinstance(rows, list) or not rows:
        raise UnknownSample('empty registry')
    status = reconcile(rows, heights, observed)
    # Keep the existing observation policy (N + 4). This never changes the signed E.
    overdue, recent = [], []
    if not isinstance(sample['inclus'], list):
        raise UnknownSample('no inclusion history')
    for line in sample['inclus']:
        parts = line.split()
        if len(parts) != 4:
            raise UnknownSample('inclusion needs full request, owner, height and report root')
        req, owner, text, root = parts
        if not text.isascii() or not text.isdecimal() or not re.fullmatch('(?:[0-9a-f]{2})+', owner):
            raise UnknownSample('invalid inclusion')
        h = _height(int(text))
        _digest(req)
        _digest(root)
        if h > len(blocks):
            raise UnknownSample('inclusion ahead of branch')
        if h not in observed:
            continue
        if not any(n >= h and r == root and who == owner for n, _, r, who in status['certified'].get(req, ())):
            (overdue if h <= len(blocks)-4 else recent).append(req)
    # Gold per block is checked separately by the existing coinbase check. Its audit must
    # refer to the winning claim, never just to an arbitrary member of the same block.
    golds = sample['gagnants_registre']
    if not isinstance(golds, list) or len(golds) != len(observed):
        raise UnknownSample('missing winning claims')
    actual = set()
    for claim in golds:
        height = _height(claim['height'])
        if height not in observed or height in actual or claim['block'] != blocks[height-1]['hash']:
            raise UnknownSample('wrong or repeated winning claim')
        actual.add(height)
        req, root = _digest(claim['request']), _digest(claim['report_root'])
        owner = claim['owner']
        if not isinstance(owner, str) or not re.fullmatch('(?:[0-9a-f]{2})+',owner):
            raise UnknownSample('missing Gold owner')
        # Multiple Golds from one validated report share its receipt.
        if not any(key == req and r == root and who == owner for _, key, r, who in status['certified'].get(req, ())):
            (overdue if height <= len(blocks)-4 else recent).append(req)
    return dict(plages_doublees=len(status['repeated']), doubles=status['repeated'],
                rapports_non_audites=len(status['pending'])+len(status['invalid']),
                recus_manquants=len(status['missing']), gold_sans_rapport=len(set(overdue)),
                orphelins=sorted(set(overdue)), en_attente_registre=sorted(set(recent)-set(overdue)))
